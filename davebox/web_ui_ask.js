/* dAVEBOx remote UI — asking the device to do what is its own to do.
 *
 * Most edits here are engine parameters. A song edit, Undo, and a track's
 * instrument, type and effects are the device UI's: it has their rules, their
 * refusals and their Undo step. The page writes such a request
 *
 *   ui_ask "<seq> <verb> <args>"      (ui/ui_remote_ask.mjs lists the verbs)
 *
 * and the device answers in rui_ans: "<seq> <code> <line>|<line>", its last
 * few joined by "~". One request at a time from this page; `seq` starts with
 * a few letters of its own, so two open pages never take each other's answer.
 *
 * The fields read here (the answers, the busy card, the pickers' lists, the
 * song) are kept apart from kv: they are the device's word, never edited
 * ahead of it, so the hold-off after an edit (applyParams) does not apply.
 *
 * Loads after web_ui_seq.js. */

const DEV = {};                    /* rui_ans / rui_busy / rui_cat / rui_nat / rui_song*: last value */
const askMe = Math.random().toString(36).slice(2, 5);
const askQueue = [];               /* {text, cb} waiting their turn */
let askNow = null;                 /* the one asked: {seq, text, cb, at} */
let askCount = 0, askPump = 0;
const ASK_GIVE_UP = 9000;          /* no answer, and no long job showing */

/** Ask. cb(code, lines): 0 done · 1 not (why) · 2 and 3 want an answer first
 * (askDevice asks the person) · -1 the device never answered. */
function ask(text, cb) {
  askQueue.push({ text, cb });
  askNext();
}
function askNext() {
  if (askNow || !askQueue.length) return;
  askNow = askQueue.shift();
  askNow.seq = askMe + (++askCount);
  askNow.at = now();
  R.setParam(P + "ui_ask", askNow.seq + " " + askNow.text);
  if (!askPump) askPump = setInterval(askPoll, 180);
}
/* The answer moves the snapshot's rev; ask for it until it is here. */
function askPoll() {
  if (!askNow) { clearInterval(askPump); askPump = 0; return; }
  if (DEV.rui_busy) askNow.at = now();            /* a long job: it answers when done */
  if (now() - askNow.at > ASK_GIVE_UP) { askDone(-1, []); return; }
  fastUntil = now() + 400;
  refresh(true);
}
function askDone(code, lines) {
  const q = askNow;
  askNow = null;
  if (q && q.cb) q.cb(code, lines);
  askNext();
}
function askAnswers(s) {
  if (!askNow) return;
  for (const a of String(s || "").split("~")) {
    const m = /^(\S+) (\d) ?(.*)$/.exec(a);
    if (m && m[1] === askNow.seq) { askDone(+m[2], m[3] ? m[3].split("|") : []); return; }
  }
}

/** The device's card lines are capitals; here they read as a sentence. Names
 * of things (S2, U1, T3) keep theirs. */
function deviceText(lines) {
  return lines.map(l => {
    if (/[a-z]/.test(l)) return l;
    const t = l.toLowerCase().replace(/\b([stu]\d+|fx|midi|lfo|cc)\b/g, x => x.toUpperCase());
    return t.charAt(0).toUpperCase() + t.slice(1);
  }).join(". ");
}

/** Ask, putting what comes back in front of the person: the reason when it was
 * refused, the question when it asks first. opt: {title, yes, done(ok)}. */
function askDevice(text, opt) {
  opt = opt || {};
  const end = ok => { if (opt.done) opt.done(ok); };
  ask(text, (code, lines) => {
    if (code === 0) { if (lines.length) showNotice(deviceText(lines)); end(true); return; }
    if (code === 2 || code === 3) {
      showConfirm(opt.title || "Are you sure?", lines,
        how => askDevice(text + (how === "alt" ? " resample" : " yes"), opt), () => end(false),
        [opt.yes || "Change", "Cancel", code === 3 ? "Record as audio first" : ""]);
      return;
    }
    showNotice(code < 0 ? "The Move did not answer" : deviceText(lines) || "Not changed");
    end(false);
  });
}

/* ---- the card of a long job (Merge, Flatten, an Audio render) ---------- */
let busyEl = null;
function renderBusy() {
  const t = DEV.rui_busy || "";
  if (!t) { if (busyEl) { busyEl.remove(); busyEl = null; } return; }
  const lines = t.split("|");
  if (!busyEl) {
    busyEl = document.createElement("div");
    busyEl.className = "busywrap";
    busyEl.innerHTML = '<div class="dlg"><h4></h4><p></p><div class="dlgbtns"></div></div>';
    document.body.appendChild(busyEl);
  }
  busyEl.querySelector("h4").textContent = deviceText(lines.slice(0, 1));
  busyEl.querySelector("p").textContent = deviceText(lines.slice(1).filter(l => !/back/i.test(l)));
  /* one Back cancels there can be cancelled here */
  const can = /back/i.test(t), row = busyEl.querySelector(".dlgbtns");
  if (can !== !!row.firstChild) {
    row.innerHTML = can ? '<button class="sm">Cancel</button>' : "";
    /* past the queue: what is waiting is waiting for this */
    if (can) row.firstChild.onclick = () =>
      R.setParam(P + "ui_ask", askMe + (++askCount) + " bakecancel");
  }
}

/* ---- what the device sends --------------------------------------------- */
if (R && typeof R.onParamChange === "function") {
  R.onParamChange(params => {
    let song = false, busy = false, ans = null;
    for (const k in params) {
      if (k.indexOf(P + "rui_") !== 0) continue;
      const f = k.slice(P.length);
      if (f !== "rui_ans" && f !== "rui_busy" && f !== "rui_cat" && f !== "rui_nat" && f.indexOf("rui_song") !== 0) continue;
      const v = String(params[k]);
      if (f === "rui_ans") ans = v;
      if (DEV[f] === v) continue;
      DEV[f] = v;
      if (f === "rui_busy") busy = true;
      else if (f.indexOf("rui_song") === 0) song = true;
    }
    if (song && typeof songChanged === "function") songChanged();   /* web_ui_song.js, loaded after this */
    if (busy) renderBusy();
    if (ans !== null) askAnswers(ans);           /* last: its caller may read the song */
  });
}
