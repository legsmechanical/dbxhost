#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."

# WHAT A MODULE WRITTEN FOR SCHWUNG 1.10 IMPORTS FROM THE SHARED UI HELPERS
# LINKS HERE, AND DOES WHAT IT DOES THERE.
#
# A missing NAMED import is a link error: the module's whole UI fails to load,
# not just the one call. So every name below is imported by name, as a module
# would, and then exercised for the behaviour upstream gives it:
#
#   menu_layout   drawMenuList({ ctx }) draws into the caller's surface (and,
#                 with no ctx, exactly as before, through the device);
#                 drawMenuFooter takes an ORDERED ARRAY of hints, a Back hint
#                 pinned right; drawMenuHeader takes `inverted`;
#                 drawNamePreview; drawScrollbar.
#   scrollable_text  visibleLinesFor.
#
# This fork keeps its own generation of menu_layout (the dAVEBOx look: filled
# header bar, text footer, arrows), so the assertions are about WHERE and
# WHETHER things draw, not about upstream's pixels.
#
# NO APOSTROPHES inside the node script: single-quoted bash string.

if ! command -v node >/dev/null 2>&1; then echo "FAIL: node required" >&2; exit 1; fi

node --input-type=module -e '
let dev = [];
globalThis.fill_rect = (...a) => dev.push(["r", ...a]);
globalThis.print = (...a) => dev.push(["p", ...a]);
globalThis.set_pixel = (...a) => dev.push(["s", ...a]);
globalThis.text_width = (t) => String(t).length * 5;

const { drawMenuList, drawMenuFooter, drawMenuHeader, drawNamePreview, drawScrollbar,
        drawConfirmModal, drawArrowUp }
    = await import("./src/shared/menu_layout.mjs");
const { visibleLinesFor } = await import("./src/shared/scrollable_text.mjs");
/* The param_pages names a module may import, by name. */
const { activity } = await import("./src/shared/param_pages/anim_state.mjs");
const { fitHeadTail } = await import("./src/shared/param_pages/render_page.mjs");
const { bigValueText } = await import("./src/shared/param_pages/render_page_movy.mjs");
const { RELEASE_COMMIT_IDLE_MS } = await import("./src/shared/param_pages/page_controller.mjs");

let fail = 0;
const bad = (m) => { console.log("FAIL: " + m); fail++; };
for (const [n, f] of Object.entries({ activity, fitHeadTail, bigValueText, drawScrollbar, drawNamePreview, visibleLinesFor }))
  if (typeof f !== "function") bad(n + " is not a function");
if (!(RELEASE_COMMIT_IDLE_MS > 0)) bad("RELEASE_COMMIT_IDLE_MS is not a duration");

const items = Array.from({ length: 12 }, (_, i) => ({ label: "Row " + i, value: "v" + i }));
const list = (extra) => ({ items, selectedIndex: 7, getLabel: (it) => it.label,
                          getValue: (it) => it.value, valueAlignRight: true, announce: false, ...extra });

/* ---- drawMenuList: the ctx is the surface ---------------------------------- */
{
  dev = [];
  drawMenuList(list({}));
  const viaDevice = JSON.stringify(dev);
  if (!dev.length) bad("control: the list drew nothing on the device");
  if (!dev.some((e) => e[0] === "s")) bad("control: the scrolled list drew no arrow");

  dev = [];
  const mine = [];
  const ctx = { fillRect: (...a) => mine.push(["r", ...a]), print: (...a) => mine.push(["p", ...a]),
                setPixel: (...a) => mine.push(["s", ...a]), textWidth: (t) => String(t).length * 5 };
  drawMenuList(list({ ctx }));
  if (dev.length) bad("a list given a ctx still drew " + dev.length + " ops on the device");
  if (JSON.stringify(mine) !== viaDevice) bad("the ctx did not receive exactly what the device would have");

  /* A ctx from the param-page engine has no setPixel: the arrows still draw. */
  const noPx = [];
  drawMenuList(list({ ctx: { fillRect: (...a) => noPx.push(a), print: () => {} } }));
  if (!noPx.some((a) => a[2] === 1 && a[3] === 1)) bad("a ctx with no setPixel lost the scroll arrows");
  dev = [];
  drawArrowUp(10, 10);
  if (dev.length !== 8 || dev.some((e) => e[0] !== "s")) bad("drawArrowUp with no ctx stopped drawing through set_pixel");
}

/* ---- drawMenuFooter: an ordered array of hints ------------------------------ */
const printed = () => dev.filter((e) => e[0] === "p").map((e) => ({ x: e[1], t: String(e[3]) }));
{
  dev = [];
  drawMenuFooter(["Click: edit", "Back: exit"]);
  let p = printed();
  if (p.some((e) => e.t.indexOf(",") >= 0)) bad("an array footer printed the array as text: " + JSON.stringify(p));
  const left = p.find((e) => e.t === "Click: edit"), right = p.find((e) => e.t === "Back: exit");
  if (!left || left.x !== 2) bad("the first hint is not at the left: " + JSON.stringify(p));
  if (!right || right.x + 5 * "Back: exit".length !== 126) bad("Back is not pinned right: " + JSON.stringify(p));
  if (!dev.some((e) => e[0] === "r" && e[4] === 1 && e[5] === 1)) bad("the array footer drew no rule");

  dev = [];
  drawMenuFooter(["Back: slots", "Click: edit"]);
  p = printed();
  if (!p.find((e) => e.t === "Click: edit" && e.x === 2) || !p.find((e) => e.t === "Back: slots" && e.x > 64))
    bad("Back first in the array must still sit at the right: " + JSON.stringify(p));

  dev = [];
  drawMenuFooter(["Click: edit", "Jog: scroll"]);
  p = printed();
  if (p.length !== 1 || p[0].t !== "Click: edit  Jog: scroll" || p[0].x !== 2)
    bad("hints with no Back flow from the left in order: " + JSON.stringify(p));

  /* A hint that does not fit beside Back is the one dropped, never Back. */
  dev = [];
  drawMenuFooter(["Click: open the thing", "Jog: scroll every row", "Back: exit"]);
  p = printed();
  if (!p.find((e) => e.t === "Back: exit")) bad("Back lost the fight for room: " + JSON.stringify(p));
  if (p.some((e) => e.t.indexOf("Jog") >= 0)) bad("an overflowing hint was drawn under Back: " + JSON.stringify(p));

  /* Unchanged shapes. */
  dev = []; drawMenuFooter("Back: exit");
  if (printed().length !== 1 || printed()[0].t !== "Back: exit") bad("a string footer changed");
  dev = []; drawMenuFooter([]);
  if (dev.length) bad("an empty hint array drew a footer");
}

/* ---- drawMenuHeader: inverted is accepted, and the bar is already filled ---- */
{
  dev = []; drawMenuHeader("Title", "R"); const a = JSON.stringify(dev);
  dev = []; drawMenuHeader("Title", "R", true); const b = JSON.stringify(dev);
  if (a !== b) bad("inverted changed this fork header, which is already the filled band");
  if (!dev.some((e) => e[0] === "r" && e[1] === 0 && e[2] === 0 && e[5] === 1)) bad("the header band is not filled");
}

/* ---- drawNamePreview: the confirm widget with Edit / OK -------------------- */
{
  const shot = (sel) => { dev = []; drawNamePreview({ name: "My Patch", selectedIndex: sel }); return dev.slice(); };
  const edit = shot(0), okSel = shot(1);
  const texts = (d) => d.filter((e) => e[0] === "p").map((e) => String(e[3]));
  for (const t of ["Save As", "\"My Patch\"", "Edit", "OK"])
    if (texts(edit).indexOf(t) < 0) bad("the name preview did not draw " + t + ": " + JSON.stringify(texts(edit)));
  if (JSON.stringify(edit) === JSON.stringify(okSel)) bad("selecting OK drew the same as selecting Edit");
  /* black-on-white = the selected button */
  const inv = (d, t) => d.some((e) => e[0] === "p" && String(e[3]) === t && e[4] === 0);
  if (!inv(edit, "Edit") || inv(edit, "OK")) bad("selectedIndex 0 is not Edit");
  if (!inv(okSel, "OK") || inv(okSel, "Edit")) bad("selectedIndex 1 is not OK");
  dev = []; drawConfirmModal({ title: "Save As", name: "My Patch", selectedIndex: 0, labels: ["Edit", "OK"] });
  if (JSON.stringify(dev) !== JSON.stringify(edit)) bad("the name preview is not the confirm modal with Edit / OK");
}

/* ---- drawScrollbar --------------------------------------------------------- */
{
  const bar = (startIdx, total) => {
    const ops = [];
    drawScrollbar({ ctx: { fillRect: (...a) => ops.push(a) }, topY: 10, bottomY: 55, rowHeight: 9,
                    rowInk: 7, windowRows: 5, total, startIdx });
    return ops;
  };
  if (bar(0, 5).length) bad("a list that fits drew a scrollbar");
  const thumbY = (ops) => ops.filter((a) => a[3] >= 2)[0];
  const top = thumbY(bar(0, 40)), mid = thumbY(bar(17, 40)), end = thumbY(bar(35, 40));
  if (!top || !mid || !end) bad("no thumb drawn");
  else {
    if (top[0] !== 126) bad("the track is not at the right edge: x " + top[0]);
    if (!(top[1] < mid[1] && mid[1] < end[1])) bad("the thumb does not advance: " + [top[1], mid[1], end[1]]);
    if (top[1] !== 10) bad("at the start the thumb is not at the top");
  }
  dev = [];
  drawScrollbar({ topY: 10, bottomY: 55, rowHeight: 9, rowInk: 7, windowRows: 5, total: 40, startIdx: 3 });
  if (!dev.length) bad("with no ctx the bar did not draw on the device");
}

/* ---- visibleLinesFor ------------------------------------------------------- */
if (visibleLinesFor(14, 54) !== 4) bad("visibleLinesFor(14, 54) is " + visibleLinesFor(14, 54) + ", want 4 at the 10px text pitch");
if (visibleLinesFor(10, 55) !== 4) bad("visibleLinesFor(10, 55) is " + visibleLinesFor(10, 55) + ", want 4: this file draws a line every 10px");
if (visibleLinesFor(14, 15) !== 1) bad("visibleLinesFor never answers fewer than one line");

if (fail) process.exit(1);
console.log("PASS: the shared UI names a Schwung module imports link here and draw where it asks");
'
