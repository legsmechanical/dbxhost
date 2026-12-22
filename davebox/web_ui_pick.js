/* dAVEBOx remote UI — the pickers: what plays a track, and its effects.
 *
 * The lists and their order are the device's own Instrument picker
 * (ui/ui_constants.mjs instrPickerRows) and module browser. Choosing asks the
 * device to make the change (web_ui_ask.js): it knows what would be cleared,
 * and says so first. The numbers are the device's (INSTR_* there).
 *
 * ⚠ UI LANGUAGE: never "chain", "slot" or "bus" in what the user reads. */

const INSTR = { SCHWUNG: 4, MIDI: 10, TRACK: 30, NONE: 40, CONDUCTOR: 50, AUDIO: 60, SLICER: 61 };

let pickEl = null;
function closePicker() {
  if (!pickEl) return;
  pickEl.remove(); pickEl = null;
  document.removeEventListener("pointerdown", pickOutside, true);
}
function pickOutside(e) { if (pickEl && !pickEl.contains(e.target)) closePicker(); }

/** A list to choose from, by a rect on the page. groups: [title, [{label,
 * note, off, cur, go}]]. `groups` is a function: the lists may arrive while it
 * is open (pickRefresh). */
function openPicker(at, groups) {
  closePicker();
  const el = document.createElement("div");
  el.className = "picker";
  el.innerHTML = '<input type="text" placeholder="Search" aria-label="Search"><div class="pickls"></div>';
  const find = el.querySelector("input"), ls = el.querySelector(".pickls");
  const fill = () => {
    const f = find.value.trim().toLowerCase();
    ls.innerHTML = "";
    let n = 0;
    for (const [title, items] of groups()) {
      const hit = items.filter(x => x.label.toLowerCase().indexOf(f) >= 0);
      if (!hit.length) continue;
      if (title) {
        const g = document.createElement("div");
        g.className = "pickg"; g.textContent = title;
        ls.appendChild(g);
      }
      for (const x of hit) {
        const b = document.createElement("button");
        b.type = "button";
        b.disabled = !!x.off;
        if (x.cur) b.className = "cur";
        b.innerHTML = "<span>" + escMix(x.label) + "</span>" + (x.note ? "<small>" + escMix(x.note) + "</small>" : "");
        b.onclick = () => { closePicker(); if (!x.cur) x.go(); };
        ls.appendChild(b);
        n++;
      }
    }
    if (!n) ls.innerHTML = '<div class="pickg">' + "Nothing found" + "</div>";
  };
  find.oninput = fill;
  el.onkeydown = e => {
    e.stopPropagation();
    if (e.key === "Escape") closePicker();
    else if (e.key === "Enter" && e.target === find) { const b = ls.querySelector("button:not(:disabled)"); if (b) b.click(); }
    else if (e.key === "ArrowDown" || e.key === "ArrowUp") {
      e.preventDefault();
      const all = [find, ...ls.querySelectorAll("button:not(:disabled)")];
      const i = all.indexOf(document.activeElement) + (e.key === "ArrowDown" ? 1 : -1);
      (all[Math.max(0, Math.min(all.length - 1, i))] || find).focus();
    }
  };
  document.body.appendChild(el);
  pickEl = el; el._fill = fill;
  fill();
  el.style.left = Math.max(6, Math.min(window.innerWidth - el.offsetWidth - 6, at.left)) + "px";
  el.style.top = Math.max(6, Math.min(window.innerHeight - el.offsetHeight - 6, at.bottom + 4)) + "px";
  /* a finger would raise the keyboard over the list */
  if (!window.matchMedia || !window.matchMedia("(pointer:coarse)").matches) find.focus();
  const cur = ls.querySelector(".cur");
  if (cur && cur.scrollIntoView) cur.scrollIntoView({ block: "center" });
  setTimeout(() => document.addEventListener("pointerdown", pickOutside, true), 0);
}

/* ---- what the device has installed: "synth;id=Name;…~fx;…~midi;…" ------ */
let catAsked = false;
function catalog(kind) {
  for (const part of (DEV.rui_cat || "").split("~")) {
    const p = part.split(";");
    if (p[0] === kind) return p.slice(1).map(x => { const i = x.indexOf("="); return { id: x.slice(0, i), name: x.slice(i + 1) }; });
  }
  return [];
}
/* The rows of one kind; until the Move has said what it has, a row saying so. */
function catRows(kind, row) {
  const l = catalog(kind);
  return l.length || DEV.rui_cat ? l.map(row) : [{ label: "Reading the list from the Move…", off: true }];
}
/* once a visit: the list it already has shows meanwhile */
function catRead() {
  if (catAsked) return;
  catAsked = true;
  ask("cat", code => { if (code !== 0) catAsked = false; if (pickEl) pickEl._fill(); });
}

/* ---- a track's instrument ---------------------------------------------- */
/** What plays track t now, in the device's numbers. */
function instrOf(tr) {
  if (tr.pm === 2) return INSTR.CONDUCTOR;
  if (tr.pm === PM_AUDIO) return INSTR.AUDIO;
  if (tr.pm === PM_SLICER) return INSTR.SLICER;
  if (tr.route === 1) return moveBusForChannel(tr.chan) - 1;
  if (tr.route === 2) return tr.to > 0 ? INSTR.TRACK + tr.to - 1 : INSTR.MIDI + ((tr.chan || 1) - 1);
  return INSTR.SCHWUNG;
}
function instrGroups(t) {
  const trks = M.tracks, cur = instrOf(trks[t]);
  const loaded = cur === INSTR.SCHWUNG ? (mixKV["chain:" + t + ":synth_module"] || "") : null;
  const row = (v, label, note, off) => ({ label, note, off, cur: v === cur, go: () => setInstrument(t, v, "", label) });
  const cond = trks.findIndex((x, i) => i !== t && x.pm === 2);
  return [
    ["", [{ label: "None", cur: loaded === "", go: () => setInstrument(t, INSTR.NONE, "", "no instrument") }]],
    ...(DEV.rui_nat === "1" ? [] : [["Move instruments", [0, 1, 2, 3].map(m => {
      const o = moveOwner(trks, t, m + 1);
      return row(m, "Move " + (m + 1), o >= 0 ? "Track " + (o + 1) + " has it" : "", o >= 0);
    })]]),
    ["Track types", [
      row(INSTR.CONDUCTOR, "Conductor", cond >= 0 ? "Track " + (cond + 1) + " is it" : "", cond >= 0),
      row(INSTR.AUDIO, "Audio"), row(INSTR.SLICER, "Slicer")]],
    ["Schwung instruments", catRows("synth", m => ({ label: m.name, cur: loaded === m.id, go: () => setInstrument(t, INSTR.SCHWUNG, m.id, m.name) }))],
    ["MIDI out", Array.from({ length: 16 }, (_, i) => row(INSTR.MIDI + i, "MIDI Ch " + (i + 1)))],
    /* a MIDI track can play another track's instrument (never a MIDI track's) */
    ["Play another track's instrument", trks.map((x, i) => [x, i]).filter(([x, i]) => i !== t && x.pm !== 2 && (x.route === 0 || x.route === 1))
      .map(([, i]) => row(INSTR.TRACK + i, "Track " + (i + 1)))]
  ];
}
function openInstrPicker(t, at) {
  ensureMixSub();                          /* (which module it has loaded) */
  openPicker(at, () => instrGroups(t));
  catRead();
}
function setInstrument(t, v, id, name) {
  askDevice("inst " + t + " " + v + (v === INSTR.SCHWUNG || v === INSTR.NONE ? " " + (id || "-") : ""), {
    title: "Change track " + (t + 1) + " to " + name + "?",
    done: ok => {
      if (!ok) return;
      if (v === INSTR.SCHWUNG || v === INSTR.NONE) {
        mixKV["chain:" + t + ":synth_module"] = id; mixKV["chain:" + t + ":synth_name"] = id ? name : "";
        sndReload(t, "synth", id);
      } else sndReload(t);
      refresh(true);
    }
  });
}
/** Keys or Drums, for a track that plays an instrument. */
function setTrackMode(t, drum) {
  askDevice("mode " + t + " " + (drum ? 1 : 0), {
    title: "Change track " + (t + 1) + " to " + (drum ? "Drums" : "Keys") + "?",
    done: ok => { if (ok) refresh(true); }
  });
}

/* ---- an effect, or a MIDI effect ---------------------------------------- */
/** comp: the component's own address, as the cards use it. id "": take it out. */
function setFx(t, comp, id, name) {
  askDevice("mod " + t + " " + comp + " " + (id || "-"), {
    title: id ? "Change to " + name + "?" : "Remove this effect?", yes: id ? "Change" : "Remove",
    done: ok => { if (ok) sndReload(t, comp, id); }
  });
}
function openFxPicker(t, comp, at, curId) {
  const kind = /midi_fx1$/.test(comp) ? "midi" : "fx", set = (id, name) => setFx(t, comp, id, name);
  openPicker(at, () => [
    ["", [{ label: "None", cur: !curId, go: () => set("", "") }]],
    [kind === "midi" ? "MIDI effects" : "Effects",
      catRows(kind, m => ({ label: m.name, cur: m.id === curId, go: () => set(m.id, m.name) }))]
  ]);
  catRead();
}
