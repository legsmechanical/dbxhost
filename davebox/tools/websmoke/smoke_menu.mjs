/* Smoke for the context menus (web_ui_menu.js): right-click, or a finger held
 * still, on the session grid, the piano roll, the Mixer, the level ribbon and
 * the Sound view. The Song view's are in tests/js/test_web_song.mjs.
 * Run through ./run.sh (see README). */
import { JSDOM } from 'jsdom';
import { installCanvasStub } from './ctxstub.mjs';

const html = await (await fetch('http://localhost:8199/web_ui.html')).text();
const dom = new JSDOM(html, {
  url: 'http://localhost:8199/web_ui.html', runScripts: 'dangerously',
  resources: 'usable', pretendToBeVisual: true, beforeParse(w) { installCanvasStub(w); }
});
const { window } = dom;
for (let i = 0; i < 100 && typeof window.chainParams !== "object"; i++) await new Promise(r => setTimeout(r, 100));
await new Promise(r => setTimeout(r, 1200));
if (typeof window.renderSound !== "function" || typeof window.openMenu !== "function") {
  console.log("HARNESS: script drop (retry)"); process.exit(2);
}

const d = window.document, out = {}, fails = [];
const ok = (n, c, x) => { out[n] = c ? "PASS" : ("FAIL " + (x === undefined ? "" : x)); if (!c) fails.push(n); };
const sleep = ms => new Promise(r => setTimeout(r, ms));
const fire = (el, type, o) => { const e = new window.MouseEvent(type, { bubbles: true, cancelable: true, ...o });
  Object.assign(e, { pointerId: 1 }); for (const k of ["pointerType", "isPrimary"]) if (o && k in o) Object.defineProperty(e, k, { value: o[k] });
  el.dispatchEvent(e); return e; };
const right = (el, x, y) => { const o = { clientX: x || 50, clientY: y || 50, button: 2, pointerType: "mouse" };
  fire(el, "pointerdown", o); fire(el, "pointerup", o); return fire(el, "contextmenu", o); };
const finger = { clientX: 50, clientY: 50, pointerType: "touch", isPrimary: true };
const menu = () => d.querySelector(".clipmenu");
const rows = () => menu() ? [...menu().querySelectorAll("button")].map(b => b.textContent) : [];
const pick = l => { const b = menu() && [...menu().querySelectorAll("button")].find(x => x.textContent === l); if (!b || b.disabled) return false; b.click(); return true; };
const $ = q => d.querySelector(q);
window.eval(`window.__sent=[]; (function(){ const f=R.setParam.bind(R);
  R.setParam=function(k,v){ window.__sent.push(k.replace(P,"")+"="+v); return f(k,v); }; })();`);
const sent = () => { const s = [...window.eval("window.__sent")]; window.eval("window.__sent.length=0"); return s; };

/* ---- the session grid ---- */
let e = right($('.sclip[data-t="0"][data-c="0"]'));
ok("clipMenu", menu() && /Track 1, clip A/.test(menu().textContent) && rows().includes("Delete"), rows().join("|"));
ok("clipMenuNotTheBrowsers", e.defaultPrevented);
ok("rightClickLaunchesNothing", !sent().some(s => /launch/.test(s)));
d.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
ok("escapeCloses", !menu());
right($('.sclip[data-t="0"][data-c="0"]')); fire($("#top"), "pointerdown", { pointerType: "mouse" });
ok("aClickElsewhereCloses", !menu());
right($('.slaunch[data-scene="1"]'));
ok("sceneMenu", rows().join("|") === "Launch|Add scene B to song", rows().join("|"));
pick("Launch"); ok("sceneLaunches", sent().some(s => /launch_scene=1/.test(s)));
/* Ctrl-click on a Mac: no click follows it, so Enter's own is not eaten */
{ const o = { clientX: 50, clientY: 50, button: 0, ctrlKey: true, pointerType: "mouse" }, sl = $('.slaunch[data-scene="1"]');
  fire(sl, "pointerdown", o); fire(sl, "contextmenu", o); fire(sl, "pointerup", o); sent();
  const b = menu() && [...menu().querySelectorAll("button")].find(x => x.textContent === "Launch");
  b && b.focus(); d.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true })); b && b.click();
  ok("ctrlClickThenEnter", !!b && sent().some(s => /launch_scene=1/.test(s))); }
right($('.strk[data-t="2"]'));
ok("trackMenu", !!$(".trkgear") && /Track 3/.test($(".trkgear").textContent));
d.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
ok("trackMenuEscape", !$(".trkgear"));

/* ---- a finger held: the menu, and the lift launches nothing ---- */
sent();
let cell = $('.sclip[data-t="0"][data-c="0"]');
fire(cell, "pointerdown", finger); await sleep(500);
ok("holdOpens", !!menu());
fire(cell, "pointerup", finger); fire(cell, "click", {});
ok("liftLaunchesNothing", !!menu() && !sent().some(s => /launch/.test(s)));
fire($("#top"), "pointerdown", finger); fire($("#top"), "pointerup", finger);
cell = $('.sclip[data-t="0"][data-c="0"]');
fire(cell, "pointerdown", finger); fire(cell, "pointerup", finger); fire(cell, "click", {});
ok("aTapStillLaunches", sent().some(s => /launch/.test(s)));
await sleep(500); ok("aTapOpensNoMenu", !menu());
fire(cell, "pointerdown", finger); fire(cell, "pointermove", { ...finger, clientY: 90 }); await sleep(500);
ok("aScrollOpensNoMenu", !menu());
fire(cell, "pointerup", finger);

/* ---- the piano roll ---- */
window.eval("selectClip(1,0)"); await sleep(900);
const cv = $("#rollcanvas");
const at = (x, y) => ({ clientX: x, clientY: y, button: 2, pointerType: "mouse" });
const spot = JSON.parse(window.eval(`(()=>{ const n=M.notes[0]; return JSON.stringify({n:M.notes.length,
  x:xOfTick(n.tick)+3, y:yOfRow(rowIdxForPitch(n.pitch))+3, W:GUTTER, R:RULER, vh:VH, sb:STEPBAND}); })()`));
let empty = null;
for (let y = spot.R + 4; y < spot.vh - spot.sb && !empty; y += 6) if (!window.eval(`noteAt(${spot.W + 40},${y})`)) empty = [spot.W + 40, y];
const before = window.eval("M.notes.length");
fire(cv, "pointerdown", at(...empty)); fire(cv, "pointerup", at(...empty)); fire(cv, "contextmenu", at(...empty));
ok("rollMenu", rows().join("|") === "Select all notes|Delete selected note|Fit to window", rows().join("|"));
ok("rollAddsNothing", window.eval("M.notes.length") === before);
pick("Select all notes");
ok("selectsAll", window.eval("selSet.size") === before, window.eval("selSet.size") + "/" + before);
window.eval("selSet.clear(); setTool('draw')");
sent(); fire(cv, "pointerdown", at(spot.x, spot.y)); fire(cv, "pointerup", at(spot.x, spot.y)); fire(cv, "contextmenu", at(spot.x, spot.y));
ok("rightClickOnANoteDeletesIt", window.eval("M.notes.length") === before - 1 && !menu() && sent().some(s => /note_del/.test(s)));
/* a right-drag wipes (it threw on its first move until now) */
const two = JSON.parse(window.eval(`JSON.stringify(M.notes.slice(0,1).map(n=>[xOfTick(n.tick)+3, yOfRow(rowIdxForPitch(n.pitch))+3]))`));
fire(cv, "pointerdown", at(...empty)); fire(cv, "pointermove", at(...two[0])); fire(cv, "pointerup", at(...two[0])); fire(cv, "contextmenu", at(...two[0]));
ok("rightDragWipes", window.eval("M.notes.length") === before - 2 && !menu(), window.eval("M.notes.length") + " of " + before);
/* a finger held on a note deletes it, as the manual says */
const three = JSON.parse(window.eval(`JSON.stringify((n=>[xOfTick(n.tick)+3, yOfRow(rowIdxForPitch(n.pitch))+3])(M.notes[0]))`));
const t3 = { ...finger, clientX: three[0], clientY: three[1] };
fire(cv, "pointerdown", t3); await sleep(650); fire(cv, "pointerup", t3);
ok("holdOnANoteDeletesIt", window.eval("M.notes.length") === before - 3 && !menu());
const t4 = { ...finger, clientX: empty[0], clientY: empty[1] };
fire(cv, "pointerdown", t4); await sleep(650); fire(cv, "pointerup", t4);
ok("holdOnEmptyOpens", !!menu() && window.eval("M.notes.length") === before - 3);
fire($("#top"), "pointerdown", finger); fire($("#top"), "pointerup", finger);
/* a pen's barrel button: a right-click */
const barrel = { clientX: empty[0], clientY: empty[1], button: 2, pointerType: "pen", isPrimary: true };
fire(cv, "pointerdown", barrel); fire(cv, "pointerup", barrel); fire(cv, "contextmenu", barrel);
ok("penBarrelMenu", rows()[0] === "Select all notes" && window.eval("M.notes.length") === before - 3, rows().join("|"));
sent(); right(cv, spot.W + 60, spot.R - 6);
ok("rulerMenu", rows().slice(0, 2).join("|") === "Loop starts here|Loop ends here", rows().join("|"));
pick("Loop ends here"); ok("rulerSetsTheLoop", sent().some(s => /loop_set=/.test(s)));
window.eval("selectClip(0,0)"); await sleep(1200);
if (window.eval("isDrum()")) {
  right(cv, 10, spot.vh - spot.sb - 10); const l = rows();
  ok("laneMenu", l.slice(0, 3).join("|") === "Mute lane|Solo lane|Clear lane", l.join("|"));
  sent(); pick("Mute lane"); ok("laneMutes", sent().some(s => /_l\d+_mute=1/.test(s)));
} else ok("laneMenu", false, "track 1 is not a drum track in the mock");

/* ---- the Mixer, and the ribbon's level ---- */
window.eval('setView("mix")'); await sleep(400);
const mt = +[...d.querySelectorAll("#mixstrips .strip:not(.ext)")][0].dataset.t;
const strip = () => $(`#mixstrips .strip[data-t="${mt}"]`);
const pan = window.eval(`mixPrefixFor(${mt})`) + "pan";
window.eval(`mixSet(${JSON.stringify(pan)},0.2); updateStrips(document.getElementById("mixstrips"))`);
right(strip().querySelector(`input[data-k="${pan}"]`));
ok("sliderNamesItself", rows()[0] === "Reset pan to C", rows().join("|"));
sent(); pick("Reset pan to C"); ok("sliderResets", sent().some(s => s === pan + "=0.5"));
right(strip().querySelector(".thead"));
ok("stripMenu", rows()[0] === "Mute audio" && rows().includes("Open in Sound") && !rows().includes("Open in Mixer"), rows().join("|"));
sent(); pick("Mute audio"); ok("stripMutes", sent().some(s => /muted=1$/.test(s)));
right($(".clipchip")); ok("chipMenu", !!menu() || !!$(".trkgear"));
d.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
/* the song playing a region's own copy: no grid clip to name */
window.eval("M.tracks[0].pl=1; M.tracks[0].ac=17; M.tracks[0].qc=-1; renderClipRibbon()");
right($('.clipchip[data-t="0"]'));
ok("chipOfARegionCopy", !menu() && !!$(".trkgear") && /Track 1/.test($(".trkgear").textContent), menu() ? menu().textContent : "");
d.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
window.eval('setView("seq")'); ok("anotherViewCloses", !menu());

/* ---- the Song timeline: a pen's barrel button is a right-click there too ---- */
window.eval('setView("song")'); await sleep(400);
{ const scv = $("#songcv"), o = { clientX: 300, clientY: 60, button: 2, pointerType: "pen", isPrimary: true };
  fire(scv, "pointerdown", o); fire(scv, "pointerup", o); fire(scv, "contextmenu", o);
  ok("penBarrelSongMenu", !!menu() || !!$(".trkgear"), "no menu");
  d.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true })); }
window.eval('setView("seq")');

/* ---- the Sound view ---- */
/* (a track that plays a Schwung instrument: the mock opens on a Move one) */
window.eval('setView("sound"); jumpTo("sound", M.tracks.findIndex(t => (t.route || 0) === 0 && (t.pm === 0 || t.pm === 1)))'); await sleep(1500);
const card = [...d.querySelectorAll("#sound .sndcard[data-comp]")].find(c => c.offsetParent !== undefined && /synth$/.test(c.dataset.comp));
ok("instrumentCard", !!card);
if (card) { right(card.querySelector(".sndcard-h")); ok("instrumentMenu", rows()[0] === "Change instrument…" && rows().includes("Drums"), rows().join("|")); }
/* the mock loads no effects: one is put there */
window.eval(`(()=>{ const c=Object.values(sndComps).find(c=>c.comp==="fx2"); clearTimeout(c.timer);
  Object.assign(c,{timer:0,asked:true,knownEmpty:false,moduleId:"crest",moduleName:"Crest",chainParams:[{key:"mix"}],gotParams:true}); sndCardBody(c); })()`);
const fx = [...d.querySelectorAll("#sound .sndcard[data-comp]")].find(c => /(^|:)fx\d$/.test(c.dataset.comp) && c.querySelector(".sndbypass").style.display !== "none" && c.querySelector(".sndmod").textContent);
ok("effectCard", !!fx);
if (fx) {
  right(fx.querySelector(".sndcard-h"));
  ok("effectMenu", rows()[0] === "Change…" && ["Bypass", "Move up", "Move down", "Remove"].every(x => rows().includes(x)), rows().join("|"));
  sent(); pick("Remove"); ok("removeAsksTheDevice", sent().some(s => /ui_ask=\S+ mod \d \S*fx\d -/.test(s)));
}
right($(".sndchip")); ok("soundTrackMenu", !!$(".trkgear"));

console.log(JSON.stringify(out, null, 1));
console.log(fails.length ? "FAILED: " + fails.join(", ") : "ALL PASS");
process.exit(fails.length ? 1 : 0);
