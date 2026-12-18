#!/usr/bin/env bash
# A module's web panel, however it is opened, knows where it is and says how
# tall it is — schwung-remote-api.js, the file every module's web_ui.html loads.
#
#  - Framed, it reports its content height to the page around it, so the frame
#    is sized to the panel instead of a 60vh guess (a tall panel was cropped, a
#    short one sat over empty space). That holds on BOTH transports: the Sound
#    view frames a panel on its own connection (?schwungStandalone=1), and a
#    popped-out window is not framed and reports nothing. It measures the BODY:
#    documentElement can never be shorter than the frame it fills.
#  - Embedded through the parent (no schwungStandalone), schwungRemote.component
#    is the component the page drives — it was undefined there.
#  - Opened for the Master FX (?master_fx=1), it subscribes to the master bus
#    and writes through set_master_fx_param; it used to subscribe to the first
#    track and write as a slot-0 param, so it got none of its own metadata.
#
# Runs the real file in a vm with a fake socket and a fake parent window.
set -euo pipefail
cd "$(dirname "$0")/../.."
command -v node >/dev/null 2>&1 || { echo "FAIL: node required (test_remote_api_panel)"; exit 1; }

node -e '
const vm = require("vm"), fs = require("fs");
const src = fs.readFileSync("schwung-manager/static/schwung-remote-api.js", "utf8");
let bad = 0;
const ok = (n, c, why) => { console.log((c ? "  ok   — " : "  FAIL — ") + n + (c ? "" : "  " + (why || ""))); if (!c) bad = 1; };

/* framed: a parent distinct from the page; top-level: its own parent */
function page(search, { framed, bodyHeight = 642, margins = [8, 8] } = {}) {
  let sock = null; const sent = [], posted = [], timers = [];
  class WS { constructor() { sock = this; this.readyState = 1; setTimeout(() => this.onopen && this.onopen(), 0); }
             send(m) { sent.push(JSON.parse(m)); } close() {} }
  WS.OPEN = 1;
  const listeners = {};
  const body = { scrollHeight: bodyHeight };
  const win = { location: { search, protocol: "http:", host: "move.local:7700" },
                navigator: { userAgent: "node", maxTouchPoints: 0 }, WebSocket: WS,
                document: { body, documentElement: { scrollHeight: 1330 } },
                getComputedStyle: () => ({ marginTop: margins[0] + "px", marginBottom: margins[1] + "px" }),
                addEventListener(t, f) { (listeners[t] = listeners[t] || []).push(f); },
                removeEventListener() {}, setTimeout: (f, ms) => { timers.push(f); return setTimeout(() => {}, 0); },
                clearTimeout, URLSearchParams, console, JSON, Promise, Object };
  win.window = win; win.self = win;
  const parent = { postMessage(m) { posted.push(m); } };
  win.parent = framed ? parent : win; win.top = framed ? parent : win;
  if (!framed) win.postMessage = (m) => posted.push(m);
  vm.runInContext(src, vm.createContext(win));
  const fire = (t) => (listeners[t] || []).forEach((f) => f({}));
  const runTimers = () => timers.splice(0).forEach((f) => f());
  const feed = (m) => sock.onmessage({ data: JSON.stringify(m) });
  return { api: win.schwungRemote, sent, posted, fire, runTimers, feed, body, open: () => sock.onopen && sock.onopen() };
}
const heights = (p) => p.posted.filter((m) => m && m.type === "height").map((m) => m.height);
const tick = () => new Promise((r) => setTimeout(r, 5));

(async () => {
  /* the Sound view: framed, on its own connection */
  const sv = page("?schwungStandalone=1&slot=2&component=fx3", { framed: true, bodyHeight: 641.3 });
  sv.fire("load");
  ok("a framed panel on its own connection reports its height", heights(sv).length === 1, JSON.stringify(sv.posted));
  ok("...the BODY plus its margins, rounded up", heights(sv)[0] === 658, JSON.stringify(heights(sv)));
  sv.runTimers();
  ok("...and only when it changed", heights(sv).length === 1, JSON.stringify(heights(sv)));
  sv.body.scrollHeight = 900; sv.fire("resize");
  ok("...again when the content grows", heights(sv).pop() === 916, JSON.stringify(heights(sv)));

  /* a popped-out window: not framed */
  const pop = page("?schwungStandalone=1&slot=2&component=fx3", { framed: false });
  pop.fire("load"); pop.runTimers();
  ok("a popped-out window reports nothing", heights(pop).length === 0, JSON.stringify(pop.posted));

  /* embedded through the parent (no schwungStandalone) */
  const em = page("?component=fx2", { framed: true });
  ok("an embedded page knows its component", em.api.component === "fx2", String(em.api.component));
  em.fire("load");
  ok("...and reports its height", heights(em).length === 1, JSON.stringify(em.posted));
  const em0 = page("", { framed: true });
  ok("...an embedded page with no component drives the synth", em0.api.component === "synth", String(em0.api.component));

  /* the Master FX pop-out */
  const mfx = page("?schwungStandalone=1&master_fx=1&component=master_fx%3Afx1", { framed: false });
  await tick();
  ok("a Master FX page subscribes to the master bus",
     mfx.sent.length === 1 && mfx.sent[0].type === "subscribe_master_fx", JSON.stringify(mfx.sent));
  const cp = mfx.api.getChainParams();
  mfx.feed({ type: "chain_params", slot: 0, component: "master_fx:fx2", data: [{ key: "other" }] });
  mfx.feed({ type: "chain_params", slot: 0, component: "master_fx:fx1", data: [{ key: "gain" }] });
  const c = await Promise.race([cp, new Promise((r) => setTimeout(() => r(null), 300))]);
  ok("...gets ITS position’s chain_params", !!c && c[0].key === "gain", JSON.stringify(c));
  mfx.api.setParam("master_fx:fx1:gain", 0.5);
  const w = mfx.sent[mfx.sent.length - 1];
  ok("...writes through set_master_fx_param", w.type === "set_master_fx_param" && w.key === "master_fx:fx1:gain" && w.value === "0.5" && !("slot" in w), JSON.stringify(w));
  mfx.api.resubscribe();
  ok("...and resubscribes to the master bus", mfx.sent[mfx.sent.length - 1].type === "subscribe_master_fx", JSON.stringify(mfx.sent));

  /* a slot page is unchanged */
  const sl = page("?schwungStandalone=1&slot=3&component=fx4", { framed: false });
  await tick();
  sl.api.setParam("fx4:mix", 1);
  const s = sl.sent[sl.sent.length - 1];
  ok("a slot page still writes set_param on its slot", s.type === "set_param" && s.slot === 3 && s.key === "fx4:mix", JSON.stringify(s));

  console.log(bad ? "FAIL: test_remote_api_panel" : "PASS: test_remote_api_panel");
  process.exit(bad);
})();
'
