#!/usr/bin/env bash
# A module that imports a colour from shared/constants.mjs gets Schwung's
# palette: the same names, at the same pad indexes, as stock. A missing name is
# a link error that fails the module's whole UI; a different index paints the
# wrong colour. Pinned at the names whose index this host once had otherwise,
# plus names modules are known to import.
#
# The host's own screens keep their colours by importing the name that has the
# index they mean (e.g. `DarkGrey2 as DarkGrey`), never by changing the palette.
set -euo pipefail
cd "$(dirname "$0")/../.."
node --input-type=module -e '
const C = await import(process.cwd() + "/src/shared/constants.mjs");
const want = { DarkGrey: 119, DarkGrey2: 124, Blue: 33, PureBlue: 125, Mauve: 35,
  AzureBlue: 16, RoyalBlue: 17, TealCyan: 15, DarkViolet: 101, DarkRose: 111,
  VeryDarkRose: 112, VeryDarkGreen: 84, DarkMutedTeal: 89, DarkBrightPink: 113,
  VeryDarkPurple: 108, VeryDarkYellowOlive: 80 };
let bad = 0;
for (const [k, v] of Object.entries(want))
  if (C[k] !== v) { console.log("FAIL: " + k + " is " + C[k] + ", Schwung has " + v); bad++; }
if (!Array.isArray(C.MoveRGBLeds) || !C.MoveRGBLeds.includes(C.MoveRow1))
  { console.log("FAIL: MoveRGBLeds lacks MoveRow1-4"); bad++; }
if (bad) process.exit(1);
console.log("PASS: shared/constants.mjs is Schwung'"'"'s palette (" + Object.keys(want).length + " pinned names)");
'
