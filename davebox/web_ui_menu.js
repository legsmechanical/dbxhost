/* dAVEBOx remote UI — the context menu: right-click, or a finger held still.
 *
 * menuFor(selector, open) says what a thing offers: open(el, at, e) is called
 * with the element, where it was pressed ({x, y}) and the event, and puts up
 * openMenu(at, ...). Returning false passes it on to what is around it, and
 * in the end to the browser's own menu.
 *
 * One listener on the document serves every view, so a rebuilt grid or strip
 * needs no wiring. A canvas that reads its own pointer (the roll, the song's
 * timeline) does its own hold and is registered with {hold: false}.
 *
 * On a touch screen the finger is still down when the menu comes up: the
 * click its lifting makes is swallowed, so a held clip is never launched and
 * the row under the finger never chosen. A hold that turns into a drag of a
 * clip takes the menu away again.
 *
 * Loads after web_ui_core.js. */

const MENU_HOLD = 400, MENU_SLOP = 10;       /* ms held · px a finger may wander */
const menuOn = [];
let menuEl = null, menuFrom = null;          /* what is up · the button it hangs from */
let menuPress = null, menuTimer = 0, menuAte = false;

function menuFor(sel, open, opt) { menuOn.push({ sel, open, hold: !opt || opt.hold !== false }); }

function closeMenu() {
  if (!menuEl) return;
  menuEl.remove();
  menuEl = menuFrom = null;
}

/** Up at `at` ({x, y}, or the element it belongs to). items: {label, go, off
 * (true, or why not), cur, danger}, {colors: [[c, name, rgb]], cur, go(c)};
 * null is a rule, false nothing. opt.tag: renderSession's, see closeClipMenu. */
function openMenu(at, title, items, opt) {
  closeMenu();
  const el = document.createElement("div");
  el.className = "clipmenu";
  el.setAttribute("role", "menu");
  if (opt && opt.tag) el.dataset.tc = opt.tag;
  if (title) {
    const h = document.createElement("div");
    h.className = "menut"; h.textContent = title;
    el.appendChild(h);
  }
  const pick = (go, v) => { closeMenu(); go(v); };
  let rule = false, any = false;
  for (const x of items) {
    if (x === null) { rule = any; continue; }
    if (!x) continue;
    if (rule) { el.appendChild(document.createElement("hr")); rule = false; }
    any = true;
    if (x.colors) {
      const g = document.createElement("div");
      g.className = "sw";
      x.colors.forEach(([c, name, rgb]) => {
        const b = document.createElement("button");
        b.type = "button"; b.title = name; b.style.background = rgb;
        b.setAttribute("aria-label", name);
        b.className = (c === x.cur ? "on" : "") + (c ? "" : " def");
        b.onclick = () => pick(x.go, c);
        g.appendChild(b);
      });
      el.appendChild(g);
      continue;
    }
    const b = document.createElement("button");
    b.type = "button";
    b.setAttribute("role", "menuitem");
    b.textContent = x.label;
    b.className = (x.danger ? "danger" : "") + (x.cur ? " cur" : "");
    if (x.off) { b.disabled = true; if (x.off !== true) b.title = x.off; }
    else if (x.title) b.title = x.title;
    b.onclick = () => pick(x.go);
    el.appendChild(b);
  }
  document.body.appendChild(el);
  menuEl = el;
  menuFrom = at.getBoundingClientRect ? at : null;
  menuPlace(el, at);
}
/** Put a pop-up by `at`, measured: all of it on the screen. */
function menuPlace(el, at) {
  const r = at.getBoundingClientRect ? at.getBoundingClientRect() : { left: at.x + 2, bottom: at.y - 2 };
  el.style.left = Math.max(6, Math.min(window.innerWidth - (el.offsetWidth || 0) - 6, r.left)) + "px";
  el.style.top = Math.max(6, Math.min(window.innerHeight - (el.offsetHeight || 0) - 6, r.bottom + 4)) + "px";
}

/* The menu of what was pressed, or of the nearest thing around it that has one. */
function menuAsk(target, at, e, hold) {
  for (let el = target; el && el.matches; el = el.parentElement)
    for (const m of menuOn)
      if ((!hold || m.hold) && el.matches(m.sel) && m.open(el, at, e) !== false) return true;
  return false;
}
const menuHoldEnd = () => { clearTimeout(menuTimer); menuTimer = 0; };

document.addEventListener("contextmenu", e => {
  if (e.target.closest && e.target.closest(".clipmenu")) { e.preventDefault(); return; }
  /* text is the browser's to cut, copy and paste */
  if (e.target.matches && e.target.matches("input:not([type=range]),textarea")) return;
  const touch = menuPress && menuPress.touch;
  menuHoldEnd();
  /* a finger: the hold has it already, or a canvas sees to its own */
  if (touch && (menuPress.done || menuOn.some(m => !m.hold && e.target.closest(m.sel)))) { e.preventDefault(); return; }
  if (!menuAsk(e.target, { x: e.clientX, y: e.clientY }, e, touch)) return;
  e.preventDefault();
  if (touch) menuPress.done = true;
  if (touch || e.ctrlKey) menuAte = true;
});
document.addEventListener("pointerdown", e => {
  menuAte = false;
  if (menuEl && !menuEl.contains(e.target) && !(menuFrom && menuFrom.contains(e.target))) closeMenu();
  menuHoldEnd();
  /* a finger or a pen; a pen's barrel button is a right-click, as a mouse's */
  menuPress = { touch: (e.pointerType === "touch" || e.pointerType === "pen") && e.button !== 2, x: e.clientX, y: e.clientY, id: e.pointerId, done: false };
  if (!menuPress.touch || e.isPrimary === false) return;
  /* a slider or a list is held to be used */
  if (e.target.closest && e.target.closest(".clipmenu,input,select,textarea")) return;
  const p = menuPress;
  menuTimer = setTimeout(() => {
    menuTimer = 0;
    if (menuAsk(e.target, { x: p.x, y: p.y }, e, true)) p.done = menuAte = true;
  }, MENU_HOLD);
}, true);
document.addEventListener("pointermove", e => {
  if (menuTimer && menuPress && Math.hypot(e.clientX - menuPress.x, e.clientY - menuPress.y) > MENU_SLOP) menuHoldEnd();
}, true);
["pointerup", "pointercancel"].forEach(t => document.addEventListener(t, menuHoldEnd, true));
document.addEventListener("click", e => {
  if (!menuAte) return;
  menuAte = false;
  e.preventDefault(); e.stopImmediatePropagation();
}, true);
/* held, then carried off: it was a drag after all */
document.addEventListener("dragover", e => {
  if (menuEl && menuPress && Math.hypot(e.clientX - menuPress.x, e.clientY - menuPress.y) > MENU_SLOP) closeMenu();
}, true);
/* the keys are the menu's while it is up */
document.addEventListener("keydown", e => {
  /* no click is on its way: a Ctrl-click on a Mac sends none, so Enter's must not be eaten */
  menuAte = false;
  if (!menuEl) { if (e.key === "Escape") closeTrackGear(); return; }
  if (e.metaKey || e.ctrlKey) return;
  const all = [...menuEl.querySelectorAll("button:not(:disabled)")], i = all.indexOf(document.activeElement);
  e.stopImmediatePropagation();
  if (e.key === "Escape") { e.preventDefault(); closeMenu(); }
  else if (e.key === "ArrowDown" || e.key === "ArrowUp") {
    e.preventDefault();
    const n = e.key === "ArrowDown" ? i + 1 : i < 0 ? all.length - 1 : i - 1;
    if (all.length) all[(n + all.length) % all.length].focus();
  }
}, true);
document.addEventListener("wheel", e => { if (menuEl && !menuEl.contains(e.target)) closeMenu(); }, { capture: true, passive: true });
window.addEventListener("blur", closeMenu);           /* (an instrument's own page took the click) */
window.addEventListener("resize", closeMenu);
