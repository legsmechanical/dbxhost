/* dAVEBOx remote UI — the Sound view.
 *
 * One screen for "what does the selected track SOUND like": the signal path of
 * whatever that track plays, left to right, ending in its mixer strip.
 *
 *   plays a Schwung instrument  →  MIDI FX · INSTRUMENT · FX 1..4 · AUDIO
 *   plays a Move instrument     →  "Move N — edit on device" · FX 1..4 · AUDIO
 *   sends MIDI out              →  nothing to edit here
 *   is an Audio track           →  "plays its clips' samples — edit on device" · FX 1..4 · AUDIO
 *
 * The instrument card is the module's OWN web panel when it ships one (an
 * iframe running its own connection, exactly as the manager pops it out);
 * otherwise the generated editor from web_ui_params.js, built from the
 * module's declared hierarchy + chain_params.
 *
 * Wire plumbing (comments/keys only — never user-facing copy):
 *   R.requestComponent(slot, component)  → hierarchy + chain_params + values
 *   R.onComponentData(cb)                → {type, slot, component, data}
 *   R.onParamChange(cb)                  → (params, slot); keys "<component>:<param>"
 *   R.setParamAt(slot, "<component>:<param>", value)
 * Chain components live at the track's own position; a Move instrument's insert
 * blocks are self-addressing components ("move_fx:<bus>:fx1") on position 0.
 *
 * This page is not slot-subscribed, so device→browser echo for these params is
 * not guaranteed: every (re)entry to the view and every change of the selected
 * track's identity re-requests each component from scratch. Edits are applied
 * optimistically and mirrored locally.
 *
 * ⚠ UI LANGUAGE: user-visible copy never says "chain", "slot" or "bus" — it
 * says the instrument's name, "Move N", or "MIDI". */

/* role labels for a track's own signal path (order = signal order) */
const SND_CHAIN_COMPONENTS = [
  { comp: "midi_fx1", role: "MIDI FX" },
  { comp: "synth", role: "INSTRUMENT" },
  { comp: "fx1", role: "FX 1" },
  { comp: "fx2", role: "FX 2" },
  { comp: "fx3", role: "FX 3" },
  { comp: "fx4", role: "FX 4" }
];
const SND_MOVE_FX = ["fx1", "fx2", "fx3", "fx4"];
const SND_EMPTY_AFTER = 6000;   /* ms with no reply at all → treat the position as empty */
const SND_RETRIES = 3;          /* re-asks for a component whose read failed */
/* The order the positions are ASKED for (the manager answers one request at a
 * time): the instrument first, then its effects, MIDI FX last. The cards are
 * still drawn in signal order. */
const SND_ASK_ORDER = ["synth", "fx1", "fx2", "fx3", "fx4", "midi_fx1"];

let soundVisible = false;
let soundSig = "";              /* identity of what's on screen; a change rebuilds */
/* per-track scroll memory: returning to a track restores where you were in
 * its stack. Keyed by the track the pane was SHOWING when the scroll happened. */
const sndScroll = {};
let sndScrollTrack = -1;
document.getElementById("sound").addEventListener("scroll", () => {
  if (soundVisible && sndScrollTrack >= 0) {
    sndScroll[sndScrollTrack] = document.getElementById("sound").scrollTop;
  }
}, { passive: true });
const sndComps = {};            /* "<slot>|<component>" -> card state */
/* KEPT PAGES: each track's cards stay in the page once built, hidden while
 * another track (or another view) is up, so a module's own panel — an iframe
 * that, on the device's param channel, takes seconds to read its values —
 * is still loaded, live and where you left it when you come back. Moving an
 * iframe in the DOM reloads it, so pages are shown and hidden, never moved.
 * Keyed by the same identity as soundSig (track, route, channel, kind,
 * instrument): a change there rebuilds that track's page. The oldest beyond
 * SND_KEEP is let go (each panel holds its own connection). */
const SND_KEEP = 4;
const sndPages = new Map();     /* sig -> { t, row, keys: [sndComps keys], used } */
let sndPageClock = 0;
/* live device→browser sync: while the view shows a position, listen to its
 * notify-ring fan-out (listen-only — no seed; the cards request their own
 * metadata). A hardware knob turn then streams into the generated editors
 * through the onParamChange handler below. */
let sndListened = -1;
function sndListen(slot) {
  if (slot === sndListened) return;
  if (sndListened >= 0 && typeof R.unlistenSlot === "function") R.unlistenSlot(sndListened);
  sndListened = slot;
  if (slot >= 0 && typeof R.listenSlot === "function") R.listenSlot(slot);
}

/* ---- incoming metadata + values -------------------------------------- */
if (R && typeof R.onComponentData === "function") {
  R.onComponentData(msg => {
    if (!msg || !msg.component) return;
    const c = sndComps[msg.slot + "|" + msg.component];
    if (!c) return;
    if (msg.type !== "hierarchy" && msg.type !== "chain_params") return;
    /* A read that never got an answer (busy channel) is not "no parameters":
     * ask again, a few times, and keep showing "loading…" meanwhile. */
    if (msg.failed) {
      if ((c.retries || 0) < SND_RETRIES && !c.retryTimer) {
        c.retries = (c.retries || 0) + 1;
        c.retryTimer = setTimeout(() => { c.retryTimer = 0; if (sndComps[msg.slot + "|" + msg.component] === c) R.requestComponent(c.slot, c.comp); }, 300);
      }
      if (c.retryTimer) return;
    }
    if (msg.empty) c.knownEmpty = true;
    /* the manager names what is loaded there: the panel decision below needs
     * no wait on the mixer namespace, which can lag an instrument change */
    if (msg.module) c.moduleId = msg.module;
    if (msg.name) c.moduleName = msg.name;       /* its module.json name: an effect has no other */
    if (msg.type === "hierarchy") { c.hierarchy = msg.data || null; c.gotHierarchy = true; }
    else { c.chainParams = msg.data || []; c.gotParams = true; }
    sndCardBody(c);
  });
}
if (R && typeof R.onParamChange === "function") {
  R.onParamChange((params, msgSlot) => {
    for (const key in sndComps) {
      const c = sndComps[key];
      /* the second arg is the message's position; tool pushes carry 0 and
       * overtake_dsp:-prefixed keys, so match BOTH position and prefix */
      if (msgSlot !== undefined && msgSlot !== c.slot) continue;
      const pfx = c.comp + ":";
      let fresh = null;
      for (const k in params) {
        if (k.indexOf(pfx) !== 0) continue;
        const bare = k.slice(pfx.length);
        if (String(c.values[bare]) === String(params[k])) continue;
        c.values[bare] = params[k];
        (fresh || (fresh = {}))[bare] = params[k];
      }
      if (!fresh) continue;
      c.gotValues = true;
      if (c.editor) c.editor.updateValues(fresh);
      if (fresh.bypassed !== undefined) sndPaintBypass(c);
    }
  });
}

/* ---- helpers ---------------------------------------------------------- */
function sndSel() { return (M && M.sel && M.sel.t) || 0; }
function sndRoute(t) {
  const trk = (M && M.tracks && M.tracks[t]) || {};
  return trk.route === undefined ? 0 : trk.route;
}
/** What the header of a component card calls the thing loaded there. The
 * instrument has the mixer's display name; a module's own hierarchy may name
 * itself (root label); otherwise the manifest name the manager sends with the
 * card's metadata. Empty positions say so. */
function sndModuleName(c) {
  if (c.comp === "synth") {
    const n = mixKV["chain:" + c.slot + ":synth_name"] || mixKV["chain:" + c.slot + ":synth_module"];
    if (n) return n;
  }
  const h = c.hierarchy;
  if (h && h.levels && h.levels.root && h.levels.root.label) return h.levels.root.label;
  if (h && h.label) return h.label;
  /* the manager names the module by its manifest (most hierarchies leave the
   * root unlabelled, and only the instrument has a mixer name) */
  return c.moduleName || "";
}
function sndIsEmpty(c) {
  if (c.knownEmpty) return true;            /* the manager says nothing is loaded here */
  const hasH = !!(c.hierarchy && c.hierarchy.levels && Object.keys(c.hierarchy.levels).length);
  const hasP = !!(c.chainParams && c.chainParams.length);
  return !hasH && !hasP && !sndModuleName(c);
}

/* ---- the view --------------------------------------------------------- */
function renderSound() {
  const wrap = document.getElementById("soundwrap");
  if (!wrap) return;
  const t = sndSel();
  const trk = (M && M.tracks && M.tracks[t]) || {};
  const sig = [t, sndRoute(t), trk.chan, trk.pm, mixKV["chain:" + t + ":synth_module"] || ""].join("|");
  if (sig === soundSig && wrap.childNodes.length) { sndTick(); return; }
  soundSig = sig;
  /* the header bar is rebuilt; the pages below it are kept (see sndPages) */
  const oldBar = wrap.querySelector(".sndheadbar");
  if (oldBar) oldBar.remove();
  for (const pg of sndPages.values()) pg.row.style.display = "none";

  sndScrollTrack = t;
  /* which position to stream: the track's own for a hosted instrument, 0 for
   * a Move instrument's insert blocks, none for MIDI-out */
  const r0 = sndRoute(t);
  sndListen(r0 === 2 ? -1 : (r0 === 1 ? 0 : t));

  /* track chips: pick which track you're sound-editing without leaving the
   * view — same colored identity as the session grid and the ribbon */
  const chips = document.createElement("div");
  chips.className = "sndtracks";
  for (let i = 0; i < 8; i++) {
    const ch = document.createElement("button");
    ch.className = "sndchip" + (i === t ? " sel" : "");
    ch.dataset.t = i;
    ch.style.background = trackColor(i);
    ch.textContent = i + 1;
    ch.title = "Edit T" + (i + 1) + " — " + mixInstLabel(i);
    ch.onclick = () => jumpTo("sound", i);
    chips.appendChild(ch);
  }
  const head = document.createElement("div");
  head.className = "sndhead";
  head.dataset.t = t;
  head.textContent = "T" + (t + 1) + " — " + mixInstLabel(t);
  head.title = "Back to the sequencer on this track";
  head.onclick = () => jumpTo("seq", t);
  const bar = document.createElement("div");
  bar.className = "sndheadbar";
  bar.appendChild(chips);
  bar.appendChild(head);
  wrap.insertBefore(bar, wrap.firstChild);

  /* The instrument reads "" until the mixer's first answers land — on a busy
   * device several seconds after this page was built, panels and all. Its
   * becoming known is not a new instrument: the page's own card was told by
   * the manager what is there, so when that agrees (or has not said yet), the
   * page carries on under the new identity instead of rebuilding — a rebuild
   * reloads every panel, and each panel reads all its values again. */
  const inst = mixKV["chain:" + t + ":synth_module"] || "";
  if (inst && !sndPages.has(sig)) {
    const unknownSig = [t, sndRoute(t), trk.chan, trk.pm, ""].join("|");
    const pg = sndPages.get(unknownSig);
    const syn = sndComps[t + "|synth"];
    if (pg && (!syn || (!syn.knownEmpty && (!syn.moduleId || syn.moduleId === inst)))) {
      sndPages.delete(unknownSig);
      sndPages.set(sig, pg);
    }
  }

  /* this track's page as it was left: panels loaded, editors in place */
  const kept = sndPages.get(sig);
  if (kept) {
    kept.used = ++sndPageClock;
    kept.row.style.display = "";
    /* the generated editors re-read their values (a knob turned on the device
     * while this page was hidden); a module's own panel keeps its own live
     * connection and needs nothing */
    for (const k of kept.keys) {
      const c = sndComps[k];
      if (c && c.asked && c.rendered === "editor") R.requestComponent(c.slot, c.comp);
    }
    sndAskAll();
    document.getElementById("sound").scrollTop = sndScroll[t] || 0;
    sndTick();
    return;
  }
  /* a page this track had with another instrument or kind is stale */
  for (const [k, pg] of sndPages) if (pg.t === t) sndDropPage(k);

  /* two panes: the signal path as a VERTICAL stack (top → bottom = signal
   * order), the track's audio strip as a sticky sidebar on the right */
  const instr = () => [sndButton("Change", "Choose what this track plays", e => openInstrPicker(t, e.currentTarget.getBoundingClientRect()))];
  const row = document.createElement("div");
  row.className = "sndcards";
  wrap.appendChild(row);
  const keysBefore = new Set(Object.keys(sndComps));
  const page = { t, row, keys: [], used: ++sndPageClock };
  sndPages.set(sig, page);
  const notePage = () => { page.keys = Object.keys(sndComps).filter(k => !keysBefore.has(k)); sndTrimPages(sig); };
  const chain = document.createElement("div");
  chain.className = "sndchain";
  row.appendChild(chain);

  const route = sndRoute(t);
  if (trk.pm === 2) {
    chain.appendChild(sndStaticCard("CONDUCTOR", "steers the other tracks — it plays nothing itself", instr()));
    notePage();
    return;
  }
  const midiCard = () => chain.appendChild(sndCard(t, "midi_fx1", "MIDI FX"));   /* any route: its notes pass through it */
  if (route === 2) {
    midiCard();
    chain.appendChild(sndStaticCard("INSTRUMENT", trackInstName(trk, t) + " — sends its notes there", [sndModeSwitch(t), ...instr()]));
    notePage();
    sndAskAll();
    return;
  }
  if (route === 1) {
    const bus = moveBusForChannel(trk.chan);
    midiCard();
    chain.appendChild(sndStaticCard("INSTRUMENT", "Move " + bus + " — edit its sound on the Move", [sndModeSwitch(t), ...instr()]));
    for (let i = 0; i < SND_MOVE_FX.length; i++) {
      /* a Move instrument's insert blocks are self-addressing components on
       * position 0 — the same keys the on-device editor builds */
      chain.appendChild(sndCard(0, "move_fx:" + bus + ":" + SND_MOVE_FX[i], "FX " + (i + 1)));
    }
  } else if (trk.pm === PM_AUDIO || trk.pm === PM_SLICER) {
    /* its sound is its samples, played into the effects; no MIDI reaches a
     * MIDI FX or an instrument there */
    chain.appendChild(sndStaticCard("SAMPLE", trk.pm === PM_SLICER
      ? "plays its sample's chops — edit the sample and chops on the device"
      : "plays each clip's own sample — edit the samples on the device", instr()));
    for (const spec of SND_CHAIN_COMPONENTS)
      if (spec.comp !== "synth" && spec.comp !== "midi_fx1") chain.appendChild(sndCard(t, spec.comp, spec.role));
  } else {
    for (const spec of SND_CHAIN_COMPONENTS) chain.appendChild(sndCard(t, spec.comp, spec.role));
  }
  notePage();
  sndAskAll();
  row.appendChild(sndMixCard(t));
  /* restore where this track's stack was scrolled to last time */
  document.getElementById("sound").scrollTop = sndScroll[t] || 0;
  sndTick();
}

/** Ask for every card's component, the instrument first (SND_ASK_ORDER). */
function sndAskAll() {
  const rank = c => { const i = SND_ASK_ORDER.indexOf(c.comp.replace(/^move_fx:\d+:/, "")); return i < 0 ? 99 : i; };
  const cards = Object.keys(sndComps).map(k => sndComps[k]).filter(c => !c.asked);
  cards.sort((a, b) => rank(a) - rank(b));
  for (const c of cards) {
    c.asked = true;
    R.requestComponent(c.slot, c.comp);
    c.timer = setTimeout(() => { c.timer = 0; sndCardBody(c); }, SND_EMPTY_AFTER);
  }
}

/* ---- what is loaded: a card's own buttons (web_ui_pick.js asks the Move) -- */
function sndButton(text, title, go) {
  const b = document.createElement("button");
  b.type = "button";
  b.className = "sndbtn";
  b.textContent = text;
  b.title = title;
  b.onclick = go;
  return b;
}
/** Keys / Drums, for a track that plays an instrument. */
function sndModeSwitch(t) {
  const g = document.createElement("span");
  g.className = "snduigroup sndkind";
  const drum = isDrumTrack(t);
  [["Keys", false], ["Drums", true]].forEach(([label, d]) => {
    const b = document.createElement("button");
    b.type = "button";
    b.className = "snduibtn" + (d === drum ? " active" : "");
    b.textContent = label;
    b.setAttribute("aria-pressed", d === drum ? "true" : "false");
    b.onclick = () => { if (d !== drum) setTrackMode(t, d); };
    g.appendChild(b);
  });
  return g;
}
function isDrumTrack(t) { const x = M && M.tracks && M.tracks[t]; return !!(x && x.pm === 1); }
/** Which track a card belongs to (a Move instrument's effects sit on position 0). */
function sndTrackOf(c) {
  const m = /^move_fx:(\d+):/.exec(c.comp);
  return m ? moveOwner(M.tracks, -1, +m[1]) : c.slot;
}
/** One place up or down the effects: it and its neighbor change places. */
function sndMoveFx(c, by) {
  const t = sndTrackOf(c), at = +c.comp.slice(-1);
  askDevice("fxmove " + t + " " + c.comp + " " + (at + by), { done: ok => { if (ok) sndReload(t, "fx"); } });
}
/** A card's menu: what its buttons do, and taking the effect out. */
function sndMenu(c, at) {
  const t = sndTrackOf(c), synth = c.comp === "synth", empty = !synth && sndIsEmpty(c), name = sndModuleName(c);
  const at2 = { left: at.x, bottom: at.y }, n = /(?:^|:)fx([1-4])$/.exec(c.comp);
  const tab = c.panelUrl && { label: "Open its editor in a tab", go: () => window.open(sndPanelUrl(c), "_blank", "noopener") };
  if (synth) {
    const drum = isDrumTrack(t);
    openMenu(at, "Track " + (t + 1) + (name ? ", " + name : ""), [
      { label: "Change instrument…", go: () => openInstrPicker(t, at2) }, tab, null,
      { label: "Keys", cur: !drum, go: () => { if (drum) setTrackMode(t, false); } },
      { label: "Drums", cur: drum, go: () => { if (!drum) setTrackMode(t, true); } }]);
    return;
  }
  const pick = { label: empty ? "Add…" : "Change…", go: () => openFxPicker(t, c.comp, at2, empty ? "" : c.moduleId) };
  openMenu(at, c.role + (!empty && name ? ", " + name : ""), empty ? [pick] : [
    pick, { label: "Bypass", cur: parseFloat(c.values.bypassed) >= 1, go: () => c.el.querySelector(".sndbypass").click() }, tab, null,
    n && { label: "Move up", off: n[1] === "1", go: () => sndMoveFx(c, -1) },
    n && { label: "Move down", off: n[1] === "4", go: () => sndMoveFx(c, 1) }, null,
    { label: "Remove", danger: true, go: () => setFx(t, c.comp, "", "") }]);
}
/* held, only its heading answers: the controls below are held to be turned */
menuFor(".sndcard[data-comp]", (el, at, e) => {
  if (menuPress && menuPress.touch && !e.target.closest(".sndcard-h")) return false;
  const c = Object.values(sndComps).find(x => x.el === el);
  if (c && (c.comp === "synth" || (c.asked && !c.timer))) sndMenu(c, at);      /* (still loading: nothing yet) */
});
menuFor(".sndchip,.sndhead", (el, at) => openTrackGear(+el.dataset.t, at));
/** What is loaded changed there. comp: the component's address ("fx": every
 * effect; the instrument, or none: the whole page); id: the new module. */
function sndReload(t, comp) {
  if (comp && comp !== "synth") {
    for (const k in sndComps) {
      const c = sndComps[k];
      if (sndTrackOf(c) !== t || (comp === "fx" ? !/fx\d$/.test(c.comp) || c.comp === "midi_fx1" : c.comp !== comp)) continue;
      if (c.timer) clearTimeout(c.timer);
      if (c.retryTimer) clearTimeout(c.retryTimer);
      if (c.editor) c.editor.destroy();
      sndCompReset(c);
      c.body.innerHTML = '<div class="sndnote dim">loading…</div>';
      const ui = c.el.querySelector(".sndui");
      if (ui) ui.remove();
      sndCardBody(c);
    }
    sndAskAll();
    return;
  }
  for (const [sig, pg] of [...sndPages]) if (pg.t === t) sndDropPage(sig);
  soundSig = "";
  if (soundVisible) renderSound();
}

/** A card with no controls — a role heading, a line of prose, its buttons. */
function sndStaticCard(role, line, btns) {
  const el = document.createElement("div");
  el.className = "sndcard sndcard-static";
  el.innerHTML = '<div class="sndcard-h"><span class="sndrole">' + escMix(role) + "</span></div>" +
    '<div class="sndcard-b"><div class="sndnote">' + escMix(line) + "</div></div>";
  if (btns) {
    const h = el.querySelector(".sndcard-h");
    h.insertAdjacentHTML("beforeend", '<span class="sndmod"></span>');
    btns.forEach(b => h.appendChild(b));
  }
  return el;
}

/** A card that knows nothing yet about what is loaded there. */
function sndCompReset(c) {
  Object.assign(c, {
    hierarchy: null, chainParams: null, values: {}, gotHierarchy: false, gotParams: false, gotValues: false,
    editor: null, timer: 0, retryTimer: 0, retries: 0, asked: false, rendered: undefined,
    knownEmpty: false, moduleId: "", moduleName: "", panelUrl: null, panelTries: 0
  });
}

/** A component card: header (role + what's loaded there + bypass) and a body
 * that becomes the module's own panel, the generated editor, or "empty". */
function sndCard(slot, comp, role) {
  const key = slot + "|" + comp;
  const c = sndComps[key] = { slot, comp, role, el: null, body: null };
  sndCompReset(c);
  const el = document.createElement("div");
  el.className = "sndcard";
  el.dataset.comp = comp;
  const h = document.createElement("div");
  h.className = "sndcard-h";
  h.innerHTML = '<span class="sndrole">' + escMix(role) + '</span><span class="sndmod"></span>';
  if (comp !== "synth") {
    /* bypass is a plain wire toggle — it exists whether or not the module
     * publishes metadata for it, so it never depends on chain_params */
    const bp = document.createElement("button");
    bp.className = "sndbypass";
    bp.textContent = "bypass";
    bp.title = "Take this effect out of the sound";
    bp.onclick = () => {
      const on = parseFloat(c.values.bypassed) >= 1;
      c.values.bypassed = on ? "0" : "1";
      sndSet(c, "bypassed", on ? 0 : 1);
      sndPaintBypass(c);
    };
    h.appendChild(bp);
  }
  const eff = /(?:^|:)fx([1-4])$/.exec(comp);
  if (eff) for (const [by, sign, word] of [[-1, "↑", "earlier"], [1, "↓", "later"]]) {
    if (+eff[1] + by < 1 || +eff[1] + by > 4) continue;
    const b = sndButton(sign, "Move this effect one place " + word, () => sndMoveFx(c, by));
    b.classList.add("sndmv");
    h.appendChild(b);
  }
  if (comp === "synth") h.appendChild(sndModeSwitch(slot));
  const pick = sndButton("Change", "Choose what is loaded here", e => {
    const at = e.currentTarget.getBoundingClientRect();
    if (comp === "synth") openInstrPicker(slot, at);
    else openFxPicker(sndTrackOf(c), comp, at, sndIsEmpty(c) ? "" : c.moduleId);
  });
  pick.classList.add("sndpick");
  h.appendChild(pick);
  el.appendChild(h);
  const body = document.createElement("div");
  body.className = "sndcard-b";
  body.innerHTML = '<div class="sndnote dim">loading…</div>';
  el.appendChild(body);
  c.el = el; c.body = body;

  /* asked for by sndAskAll, in SND_ASK_ORDER, once the whole stack exists */
  sndCardBody(c);
  return el;
}

function sndSet(c, param, value) {
  R.setParamAt(c.slot, c.comp + ":" + param, String(value));
}
function sndPaintBypass(c) {
  if (!c.el) return;
  const bp = c.el.querySelector(".sndbypass");
  if (bp) bp.classList.toggle("on", parseFloat(c.values.bypassed) >= 1);
}

/** (Re)build a card's body from whatever has arrived so far. */
function sndCardBody(c) {
  if (!c.body) return;
  const name = sndModuleName(c);
  const modEl = c.el.querySelector(".sndmod");
  if (modEl) modEl.textContent = name;
  sndPaintBypass(c);

  const waiting = !c.gotHierarchy && !c.gotParams && (c.timer || !c.asked);
  if (waiting) return;                       /* still the "loading…" placeholder */
  const empty = sndIsEmpty(c);
  const bp = c.el.querySelector(".sndbypass");
  if (bp) bp.style.display = empty ? "none" : "";   /* nothing here to take out */
  c.el.querySelectorAll(".sndmv").forEach(b => { b.style.display = empty ? "none" : ""; });
  const pick = c.el.querySelector(".sndpick");
  if (pick) pick.textContent = empty ? "Add" : "Change";
  if (empty) {
    if (c.editor) { c.editor.destroy(); c.editor = null; }
    if (c.rendered !== "empty") {
      c.rendered = "empty";
      c.body.innerHTML = '<div class="sndnote dim">empty</div>';
    }
    return;
  }
  if (c.timer) { clearTimeout(c.timer); c.timer = 0; }

  /* The module may ship its own web panel — an instrument, or an effect in
   * any chain position (a panel reads which one from its address, see
   * sndPanelUrl). Ask once the identity is KNOWN, then either embed it or fall
   * back to the generated editor. */
  if (c.rendered === undefined) {
    c.rendered = "pending-panel";
    const id = c.moduleId || (c.comp === "synth" ? mixKV["chain:" + c.slot + ":synth_module"] : "") || "";
    const done = d => {
      if (c.rendered !== "pending-panel") return;
      c.rendered = undefined;
      c.panelUrl = (d && d.url) || null;
      /* per-module preference: a user who switched to controls stays
       * there (sndPanelPref, localStorage) */
      if (c.panelUrl && sndPanelPref(id) !== "controls") sndMountPanel(c, c.panelUrl);
      else sndMountEditor(c);
      sndPanelHeader(c, id);
    };
    if (!id) {
      /* the mixer namespace seeds ASYNCHRONOUSLY (~220ms serial reads on
       * device) — deciding "no panel" now sticks the generated editor
       * forever, which is exactly how custom panels never appeared on
       * hardware. Wait for the identity instead (bounded). */
      c.panelTries = (c.panelTries || 0) + 1;
      c.rendered = undefined;
      if (c.panelTries <= 24) { setTimeout(() => sndCardBody(c), 250); return; }
      sndMountEditor(c); return;
    }
    /* Asking is best-effort: a preview with no server behind it 404s (the JSON
     * parse throws) and an environment without fetch at all throws on the call
     * itself — both mean "no panel", and both must land on the generated
     * editor rather than an empty card. */
    Promise.resolve()
      .then(() => fetch("/api/module-panel/" + encodeURIComponent(id)))
      .then(r => r.json())
      .catch(() => ({}))
      .then(done);
    return;
  }
  if (c.rendered === "pending-panel") return;
  if (c.rendered === "panel") return;
  sndMountEditor(c);
}

/** Which editor this module was last read with. Sticks per module, so
 * a player who prefers the generated controls for one synth keeps them there
 * without changing anything for the others. */
function sndPanelPref(id, set) {
  const key = "dbx_panelpref_" + id;
  try {
    if (set !== undefined) localStorage.setItem(key, set);
    return localStorage.getItem(key) || "panel";
  } catch (e) { return "panel"; }
}

/** Header controls for a module that ships its own editor: a segmented
 * Custom UI / Generic switch and the open-in-tab link.
 *
 * Both live in the card HEADER, matching the stock Remote UI's slot header
 * (`.ui-mode-toggle` + `.custom-ui-popout-btn`). The link used to sit UNDER the
 * panel, which put it below a 60vh iframe — reachable only by scrolling past
 * the thing you wanted to pop out. */
function sndPanelHeader(c, id) {
  const h = c.el && c.el.querySelector(".sndcard-h");
  if (!h) return;
  let box = h.querySelector(".sndui");
  if (!c.panelUrl) { if (box) box.remove(); return; }
  if (!box) {
    box = document.createElement("span");
    box.className = "sndui";
    h.appendChild(box);
  }
  box.innerHTML = "";

  const showingPanel = c.rendered === "panel";
  const group = document.createElement("span");
  group.className = "snduigroup";
  /* value is what the button SELECTS — a segmented switch shows both states and
   * marks the live one, so it never has to be read as an action */
  [["Custom UI", "panel"], ["Generic", "controls"]].forEach(([label, mode]) => {
    const b = document.createElement("button");
    b.type = "button";
    b.className = "snduibtn" + ((mode === "panel") === showingPanel ? " active" : "");
    b.textContent = label;
    b.setAttribute("aria-pressed", (mode === "panel") === showingPanel ? "true" : "false");
    b.title = mode === "panel"
      ? "This module's own editor"
      : "Controls generated from the module's parameters";
    b.onclick = () => {
      if ((mode === "panel") === showingPanel) return;
      sndPanelPref(id, mode);
      c.editor = null;
      if (mode === "panel") sndMountPanel(c, c.panelUrl);
      else { c.rendered = undefined; sndMountEditor(c); }
      sndPanelHeader(c, id);
    };
    group.appendChild(b);
  });
  box.appendChild(group);

  const a = document.createElement("a");
  a.className = "sndopen";
  a.href = sndPanelUrl(c);
  a.target = "_blank";
  a.rel = "noopener";
  a.textContent = "open in tab ↗";
  a.title = "Open this editor in its own tab";
  box.appendChild(a);
}

/** The panel URL with the position appended — the module reads it from the
 * query string, exactly as the manager's pop-out does. An effect's panel also
 * reads which chain position it drives (component=fx1..fx4 / midi_fx1): the
 * same module can sit in any of them. */
function sndPanelUrl(c) {
  const url = c.panelUrl || "";
  /* always names its component: the page then subscribes to that one alone,
   * so an instrument's panel no longer reads its effects' values (and an
   * effect's, the instrument's) every time it connects */
  return url + (url.indexOf("?") >= 0 ? "&" : "?") + "schwungStandalone=1&slot=" + c.slot +
    "&component=" + encodeURIComponent(c.comp);
}

/** The module's own panel, in its own connection. Full column width by CSS
 * rather than by width/height attributes: obxd and osirus both declare a 980px
 * layout, so a fixed 520px box was guaranteed to clip them. Its height starts
 * at the CSS guess (60vh) and then follows what the page reports
 * (sndPanelHeight). Sandboxed as stock's Remote UI sandboxes a module panel:
 * scripts and its own origin (its socket, its storage), nothing more. */
function sndMountPanel(c, url) {
  c.rendered = "panel";
  c.body.innerHTML = "";
  const frame = document.createElement("iframe");
  frame.className = "sndpanel";
  frame.setAttribute("sandbox", "allow-scripts allow-same-origin");
  frame.src = sndPanelUrl(c);
  frame.setAttribute("title", c.comp === "synth" ? "Instrument editor" : "Effect editor");
  c.body.appendChild(frame);
}

/* A module's panel measures itself (schwung-remote-api.js posts
 * {type:"height"} to the page it is framed in) so its frame can be sized to the
 * content instead of 60vh: a tall panel was cropped with no way to scroll to
 * the rest, a short one sat over empty space. Only a panel frame this view
 * mounted is listened to, and the height is clamped both ways, as stock's
 * Remote UI clamps it: a module that mis-measures looks wrong rather than
 * producing a 40000px frame or a sliver. */
function sndPanelHeight(e) {
  const d = e && e.data;
  if (!d || d.type !== "height") return;
  const h = Number(d.height);
  if (!isFinite(h) || h <= 0) return;
  for (const f of document.querySelectorAll("iframe.sndpanel")) {
    if (f.contentWindow !== e.source) continue;
    f.style.height = Math.min(Math.max(Math.round(h), 200), 4000) + "px";
    return;
  }
}
window.addEventListener("message", sndPanelHeight);

function sndMountEditor(c) {
  if (c.editor) { c.editor.updateValues(c.values, c.hierarchy, c.chainParams); return; }
  c.rendered = "editor";
  c.body.innerHTML = "";
  c.editor = window.chainParams.mount(c.body, {
    hierarchy: c.hierarchy,
    chainParams: c.chainParams || [],
    values: c.values,
    onSet: (param, value) => { c.values[param] = String(value); sndSet(c, param, value); }
  });
}

/* ---- the track's mixer strip, at the right edge ----------------------- */
function sndMixCard(t) {
  const el = document.createElement("div");
  el.className = "sndcard sndcard-mix";
  el.innerHTML = '<div class="sndcard-h"><span class="sndrole">AUDIO</span></div>';
  const body = document.createElement("div");
  body.className = "sndcard-b";
  el.appendChild(body);

  const prefix = mixPrefixFor(t);
  if (!prefix) {
    body.innerHTML = '<div class="sndnote dim">no audio to mix here</div>';
    return el;
  }
  const strip = document.createElement("div");
  strip.className = "strip";
  strip.dataset.t = t;
  body.appendChild(strip);

  /* level fader */
  const fwrap = document.createElement("div"); fwrap.className = "fader";
  fwrap.appendChild(sndRange(prefix + "volume", MIX_MODES[0], true));
  strip.appendChild(fwrap);
  const val = document.createElement("div");
  val.className = "val linky"; val.dataset.k = prefix + "volume";
  val.title = "Open the mixer";
  val.onclick = () => {
    jumpTo("mix", t);
    /* pulse the matching strip so the eye lands on it */
    setTimeout(() => {
      const s = document.querySelector('#mixer .strip[data-t="' + t + '"]');
      if (s) { s.classList.remove("pulse"); void s.offsetWidth; s.classList.add("pulse"); }
    }, 60);
  };
  strip.appendChild(val);

  /* pan + sends */
  for (let m = 1; m < MIX_MODES.length; m++) {
    const mode = MIX_MODES[m];
    const ctl = document.createElement("div"); ctl.className = "ctl";
    const lab = document.createElement("label");
    lab.innerHTML = mode.label + ' <span class="val" data-k="' + prefix + mode.key + '"></span>';
    ctl.appendChild(lab);
    ctl.appendChild(sndRange(prefix + mode.key, mode, false));
    strip.appendChild(ctl);
  }

  /* the channel strip (web_ui_mix.js): EQ, then COMP with its meter */
  mixStripCtls(strip, prefix, sndRange);

  /* audio mute / solo — the session grid's M/S stops the sequencer instead */
  const ms = document.createElement("div"); ms.className = "ms";
  const mb = document.createElement("button"); mb.className = "mute"; mb.textContent = "M";
  mb.title = "Audio mute — silences this track's audio (the session grid M stops the sequencer)";
  mb.onclick = () => { mixSet(prefix + "muted", mixNum(prefix + "muted", 0) >= 1 ? 0 : 1); sndTick(); };
  const sb = document.createElement("button"); sb.className = "solo"; sb.textContent = "S";
  sb.title = "Audio solo";
  sb.onclick = () => { mixSet(prefix + "soloed", mixNum(prefix + "soloed", 0) >= 1 ? 0 : 1); sndTick(); };
  ms.appendChild(mb); ms.appendChild(sb); strip.appendChild(ms);
  const msl = document.createElement("div"); msl.className = "mslabel"; msl.textContent = "AUDIO";
  strip.appendChild(msl);
  return el;
}
function sndRange(key, mode, vertical) {
  const inp = document.createElement("input");
  inp.type = "range";
  inp.min = mode.min; inp.max = mode.max; inp.step = mode.step || (mode.max - mode.min) / 255;
  inp.dataset.k = key;
  if (vertical) inp.title = "Level — 1.00x is unity";
  inp.addEventListener("pointerdown", () => { mixDragKey = key; });
  inp.addEventListener("input", () => {
    let v = parseFloat(inp.value);
    const sv = mixSnap(mode, v);
    if (sv !== v) { v = sv; inp.value = String(v); }
    mixSet(key, round4(v));
    const el = document.querySelector('#sound .val[data-k="' + cssq(key) + '"]');
    if (el) el.textContent = mode.fmt(v);
  });
  inp.addEventListener("pointerup", () => { mixDragKey = null; mixQuiet[key] = now(); });
  inp.addEventListener("dblclick", () => { inp.value = String(mode.def); mixSet(key, mode.def); sndTick(); });
  return inp;
}

/** Cheap per-frame refresh: strip values + card headings follow the model. */
function sndTick() {
  const root = document.getElementById("sound");
  if (!root) return;
  const head = root.querySelector(".sndhead");
  if (head) {
    const t = sndSel();
    head.textContent = "T" + (t + 1) + " — " + mixInstLabel(t);
  }
  /* scoped to the strip card: the generated editors also hold sliders and
   * value readouts, and they are NOT mixer wire keys */
  root.querySelectorAll(".sndcard-mix input[type=range]").forEach(inp => {
    const key = inp.dataset.k;
    if (!key || key === mixDragKey) return;
    const mode = mixModeFor(key);
    if (mode) inp.value = String(mixNum(key, mode.def));
  });
  root.querySelectorAll(".sndcard-mix .val").forEach(el => {
    const key = el.dataset.k;
    if (!key) return;
    const mode = mixModeFor(key);
    if (mode) el.textContent = mode.fmt(mixNum(key, mode.def));
  });
  root.querySelectorAll(".sndcard-mix").forEach(mixStripUpdate);
  root.querySelectorAll(".sndcard-mix .ms").forEach(ms => {
    const prefix = mixPrefixFor(+ms.closest(".strip").dataset.t);
    if (!prefix) return;
    ms.querySelector(".mute").classList.toggle("on", mixNum(prefix + "muted", 0) >= 1);
    ms.querySelector(".solo").classList.toggle("on", mixNum(prefix + "soloed", 0) >= 1);
  });
  /* module names arrive with the mixer seed, after the cards are built */
  for (const k in sndComps) {
    const c = sndComps[k];
    const el = c.el && c.el.querySelector(".sndmod");
    if (el) el.textContent = sndModuleName(c);
  }
}

function sndDropComp(k) {
  const c = sndComps[k];
  if (!c) return;
  if (c.timer) clearTimeout(c.timer);
  if (c.retryTimer) clearTimeout(c.retryTimer);
  if (c.editor) c.editor.destroy();
  delete sndComps[k];
}
/** Let a kept page go: its cards, its editors, its panels (and their
 * connections, with the iframes). */
function sndDropPage(sig) {
  const pg = sndPages.get(sig);
  if (!pg) return;
  for (const k of pg.keys) sndDropComp(k);
  pg.row.remove();
  sndPages.delete(sig);
}
/** Keep at most SND_KEEP pages: the least recently shown goes, never the one
 * on screen. */
function sndTrimPages(current) {
  while (sndPages.size > SND_KEEP) {
    let oldest = null, at = Infinity;
    for (const [k, pg] of sndPages) if (k !== current && pg.used < at) { oldest = k; at = pg.used; }
    if (oldest === null) break;
    sndDropPage(oldest);
  }
}
function sndTeardown() {
  for (const k of [...sndPages.keys()]) sndDropPage(k);
  for (const k in sndComps) sndDropComp(k);
}

/* follow the selection / routing at snapshot cadence, like the mixer does */
setInterval(() => { if (soundVisible) renderSound(); }, 300);

document.getElementById("viewSound").onclick = () => setView("sound");

/* Restore the last view — a #hash in the URL wins (bookmark / back-forward /
 * a phone home-screen shortcut straight into a view), localStorage otherwise.
 * This lives in the LAST view script so every view's render function exists
 * by the time setView runs. */
try {
  const h = (location.hash || "").slice(1);
  const v = VIEWS.indexOf(h) >= 0 ? h : localStorage.getItem("dbx_view");
  if (HUD_PAGE) setView("screen");
  else if (VIEWS.indexOf(v) > 0) setView(v);
} catch (e) { /* ignore */ }
