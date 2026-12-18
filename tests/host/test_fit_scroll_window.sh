#!/usr/bin/env bash
# text_scroll.mjs fitScrollWindow (upstream #682): the widest window for which
# EVERY slice of the text fits, measured with a proportional measure — the
# last window, the end of the name, is the one a marquee exists to show.
set -euo pipefail
cd "$(dirname "$0")/../.."
command -v node >/dev/null || { echo "FAIL: node is required" >&2; exit 1; }
node --input-type=module -e '
const { fitScrollWindow } = await import(process.cwd() + "/src/shared/text_scroll.mjs");
let fails = 0;
const ok = (c, m) => { if (!c) { console.error("FAIL: " + m); fails++; } };
/* "W" is 6px wide, everything else 4px. */
const m = (s) => [...s].reduce((n, ch) => n + (ch === "W" ? 6 : 4), 0);
ok(fitScrollWindow("short", 100, m) === 5, "a text that fits uses its whole length");
ok(fitScrollWindow("", 100, m) === 0, "empty text has no window");
ok(fitScrollWindow("abc", 0, m) === 0, "no width has no window");
/* 10 chars of 4px fit 40px, but the slice at the end holds two W (6px). */
const t = "aaaaaaaaaaaaWW";
const k = fitScrollWindow(t, 40, m);
for (let i = 0; i + k <= t.length; i++) ok(m(t.slice(i, i + k)) <= 40, "slice " + i + " overflows at k=" + k);
ok(k === 9, "the widest window that keeps every slice inside is 9, got " + k);
if (fails) process.exit(1);
console.log("PASS: fitScrollWindow keeps every frame of the marquee inside the width");
'
