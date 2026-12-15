/* dAVEBOx remote UI — the Song view: the song's regions along a timeline, and
 * a region's clips opened under it in the sequencer's own note editor.
 *
 * What is shown is the device's (rui_song*, dsp/seq8_remote.c); every edit is
 * a request to its song screen (web_ui_ask.js, ui/ui_song_remote.mjs), so the
 * refusals, the Undo step and the rules are the device's own. Nothing here is
 * drawn ahead of its answer: a drag leaves its outline until the song moves.
 *
 * Everything is in master steps, as the device counts: 4 to a beat, 16 to a
 * bar. A region plays, on each of its tracks, either a Session clip it is
 * linked to or (a unique region) its own copy, which is a clip like any other
 * with an index past the Session's (SONG_OWN + its row).
 *
 * The timeline is one canvas the size of its window, inside a scrolling box as
 * wide as the song: a song of 999 bars costs no more than one of ten.
 *
 * Loads after web_ui_ribbon.js, before web_ui_sound.js. */

const BEAT = 4, BAR = 16, SONG_STEPS = 999 * BAR, SONG_OWN = 17, PIC_COLS = 32;

/* ui/ui_song_model.mjs SONG_COLORS, in its order: the palette's number, the
 * name, and what that color looks like (0: the region's kind's own). */
const SONG_PAL = [
  [0, "Default", ""], [120, "White", "#e9edf2"],
  [1, "Red", "#ff4136"], [2, "Deep Red", "#c22a20"], [3, "Orange", "#ff8a2b"], [4, "Rust", "#c1592b"],
  [5, "Amber", "#ffb52e"], [6, "Brown", "#a8733f"], [7, "Yellow", "#ffe14a"], [8, "Gold", "#d9ab2c"],
  [9, "Lime", "#b9ee45"], [10, "Spring", "#86ea5c"], [11, "Green", "#4fd964"], [12, "Olive", "#98a43f"],
  [13, "Mint", "#7ff0bd"], [14, "Sea Green", "#36b98a"], [15, "Teal", "#2dc4bd"], [16, "Sky", "#6dcbff"],
  [17, "Blue", "#4f93ff"], [18, "Deep Blue", "#3a66dd"], [19, "Indigo", "#6c63f0"], [20, "Navy", "#4c5cae"],
  [21, "Periwinkle", "#9aa6ff"], [22, "Violet", "#b07cff"], [23, "Purple", "#9a50e0"], [24, "Plum", "#a8518f"],
  [25, "Crimson", "#e03063"], [26, "Magenta", "#ff5cc8"]
];
const songRgb = {};
SONG_PAL.forEach(([c, , rgb]) => { songRgb[c] = rgb; });

let SONG = { len: 0, loopSet: false, loopOn: false, a: 0, b: 0, regs: [], lanes: [], off: 0, run: false };
let songPics = {}, songCs = [];
let songSel = 0;                  /* the region picked, by id (0 none) */
let songEd = null;                /* {id, start, t, c}: the clip open below */
let songPps = 1.75;               /* px a step */
let songFollow = true, songGrid = true, songGridEd = false;
let songAt = 0;                   /* where the playhead is while the song is stopped */
let songAnchor = { run: false, pos: 0, dev: 0, bpm: 120, at: 0 };
let songDrag = null, songGhost = null;
let songCopied = 0;               /* the region Copy marked, by id */
const songOk = new Set();         /* linked clips the person chose to edit ("t:c") */
const songLenWant = {};           /* region id -> length being dialed */
try {
  const p = JSON.parse(localStorage.getItem("dbx_song") || "{}");
  if (p.pps > 0) songPps = p.pps;
  if (p.follow === false) songFollow = false;
  if (p.grid === false) songGrid = false;
} catch (e) { /* ignore */ }
function songKeep() {
  try { localStorage.setItem("dbx_song", JSON.stringify({ pps: songPps, follow: songFollow, grid: songGrid })); } catch (e) { /* ignore */ }
}
const sEl = id => document.getElementById(id);

/* ---- what the device sent ---------------------------------------------- */
function songParse() {
  const n = s => String(s || "").split(":").map(Number);
  const s = n(DEV.rui_song), p = n(DEV.rui_song_pos);
  const lanes = String(DEV.rui_song_rg || "").split("/").map(l => l.split(";").filter(Boolean).map(x => {
    const [start, len, off, slot, id, row] = x.split(":").map(Number);
    return { start, len, off, slot, id, row, clip: slot >= 0 ? slot : SONG_OWN + row };
  }));
  const regs = String(DEV.rui_song_sr || "").split(";").filter(Boolean).map((x, i) => {
    const [id, start, len, flags, tracks, color] = x.split(":").map(Number);
    const r = { i, id, start, len, end: start + len, uq: !!(flags & 1), tracks, color, e: [] };
    for (let t = 0; t < 8; t++)
      r.e.push((tracks >> t) & 1 ? (lanes[t] || []).find(e => e.start >= start && e.start < r.end) || null : null);
    return r;
  });
  regs.forEach(r => { r.name = songName(r); });
  SONG = { len: s[0] || 0, loopSet: !!s[1], loopOn: !!s[2], a: s[3] || 0, b: s[4] || 0, regs, lanes, run: !!p[0], off: p[2] || 0 };
  songCs = String(DEV.rui_song_cs || "").split(" ").map(Number);
  songPics = {};
  String(DEV.rui_song_pic || "").split(";").filter(Boolean).forEach(x => {
    const [t, c, len, pic] = x.split(":");
    songPics[t + ":" + c] = { len: +len, pic };
  });
}
/* The device's names (songRegionName): U and its place in the song for a
 * unique region, S and the Session row its links share, MIX when they differ. */
function songName(r) {
  if (r.uq) return "U" + (r.i + 1);
  const rows = new Set(r.e.filter(e => e && e.slot >= 0).map(e => e.slot));
  return rows.size > 1 ? "MIX" : rows.size ? "S" + ([...rows][0] + 1) : "Region";
}
/* What reads on a track's color: dark, or light on a dark one (blue). */
function songInk(t, a) {
  const n = parseInt(trackColor(t).slice(1), 16), dark = (n >> 16) * 0.3 + (n >> 8 & 255) * 0.59 + (n & 255) * 0.11 < 70;
  return dark ? "rgba(233,238,255," + a + ")" : "rgba(11,13,17," + a + ")";
}
const songChip = t => "background:" + trackColor(t) + ";color:" + songInk(t, 1);
const songReg = id => SONG.regs.find(r => r.id === id);
const songRegAt = s => SONG.regs.find(r => s >= r.start && s < r.end);
const songColor = r => songRgb[r.color] || (r.uq ? songRgb[120] : songRgb[11]);
const songPlaying = () => !!(M && M.play && M.play.on);

/** "5", or "5.3" off the bar line. */
const songBar = s => (Math.floor(s / BAR) + 1) + (s % BAR ? "." + (Math.floor(s % BAR / BEAT) + 1) : "");
function songLenText(n) {
  if (n % BAR) return n / BEAT + (n === BEAT ? " beat" : " beats");
  return n / BAR + (n === BAR ? " bar" : " bars");
}
function songSpan(r) {
  if (r.start % BAR || r.len % BAR) return songBar(r.start) + " to " + songBar(r.end);
  return r.len === BAR ? "Bar " + songBar(r.start) : "Bars " + songBar(r.start) + "-" + r.end / BAR;
}

/* The device sent something about the song (web_ui_ask.js). */
let songPosRaw = null;
function songChanged() {
  songParse();
  if (DEV.rui_song_pos !== songPosRaw) {
    songPosRaw = DEV.rui_song_pos;
    const [run, pos, , dev, bpm] = String(songPosRaw || "").split(":").map(Number);
    if (songAnchor.run && !run) songAt = songPos();
    songAnchor = { run: !!run, pos: pos || 0, dev: dev || 0, bpm: bpm > 0 ? bpm / 100 : 120, at: now() };
  }
  if (songSel && !songReg(songSel)) songSel = 0;
  songEdFollow();
  if (curView === "song") songRender();
}

/** Where the song is, in steps, run on from the device's last word at its
 * tempo (and on the device's own clock, as the roll's playhead is). */
function songPos() {
  const a = songAnchor;
  if (!a.run) return songAt;
  const ms = a.dev > 0 && Number.isFinite(phOff) ? now() - phOff - a.dev : now() - a.at;
  let pos = a.pos + Math.max(0, ms) * a.bpm / 60000 * BEAT;
  const er = songEd && songReg(songEd.id);
  const lo = er ? er.start : SONG.loopOn ? SONG.a : -1, hi = er ? er.end : SONG.b;
  if (lo >= 0 && hi > lo && a.pos < hi && pos >= hi) pos = lo + (pos - hi) % (hi - lo);
  else if (SONG.len && pos > SONG.len) pos = SONG.len;
  return pos;
}

/** The note editor's playhead, in the selected clip's ticks: a clip the song
 * plays follows the song. undefined: the track's own playhead is right; NaN:
 * this clip is not what plays. */
function songRollTick() {
  const t = M.sel.t, c = M.sel.c, tr = M.tracks[t];
  if (!songAnchor.run || (SONG.off >> t) & 1) return tr && tr.ac !== c ? NaN : undefined;
  const pos = songPos(), e = (SONG.lanes[t] || []).find(x => pos >= x.start && pos < x.start + x.len);
  if (!e || e.clip !== c) return NaN;
  const [a, b] = loopTicks(), win = b - a;
  if (!(win > 0)) return NaN;
  const at = (pos - e.start + e.off) * 24, dir = isDrum() && M.laneInfo ? M.laneInfo.dir : M.clip.dir;
  const x = at % win, odd = Math.floor(at / win) % 2 === 1;
  const back = dir === 1 || (dir === 2 && odd) || (dir === 3 && !odd);
  return a + (back ? win - x : x);
}

/* ---- the timeline ------------------------------------------------------- */
const TL = { gut: 118, rul: 24, loop: 14, reg: 34, lane: 26 };
const tlTop = () => TL.rul + TL.loop;                       /* where the regions row starts */
const tlLanes = () => tlTop() + TL.reg;
const tlHeight = () => tlLanes() + 8 * TL.lane;
const songX = s => TL.gut + s * songPps - sEl("tl").scrollLeft;
const songSteps = () => Math.min(SONG_STEPS, Math.max(SONG.len + 16 * BAR, 40 * BAR));

function songLayout() {
  const tl = sEl("tl"), cv = sEl("songcv");
  TL.gut = window.innerWidth <= 960 ? 78 : 118;
  TL.lane = songEd ? 18 : 26;                 /* with a clip open the height is its editor's */
  sEl("tlin").style.width = TL.gut + songSteps() * songPps + "px";
  sEl("tlin").style.height = tlHeight() + "px";
  const w = tl.clientWidth, h = Math.max(tlHeight(), tl.clientHeight), dpr = window.devicePixelRatio || 1;
  sEl("songph").style.height = tlHeight() + "px";
  if (cv._w !== w || cv._h !== h || cv._d !== dpr) {
    cv._w = w; cv._h = h; cv._d = dpr;
    cv.style.width = w + "px"; cv.style.height = h + "px";
    cv.width = Math.round(w * dpr); cv.height = Math.round(h * dpr);
  }
}
function songDraw() {
  const tl = sEl("tl"), cv = sEl("songcv"), g = cv.getContext && cv.getContext("2d");
  if (!g || !M) return;
  const W = cv._w, H = cv._h, d = cv._d, from = tl.scrollLeft / songPps, to = from + (W - TL.gut) / songPps;
  g.setTransform(d, 0, 0, d, 0, 0);
  g.clearRect(0, 0, W, H);
  const box = (x, y, w, h, c) => { g.fillStyle = c; g.fillRect(x, y, w, h); };
  const round = (x, y, w, h, r) => { g.beginPath(); g.roundRect ? g.roundRect(x, y, w, h, r) : g.rect(x, y, w, h); };
  box(0, 0, W, H, "#14171c");
  box(0, 0, W, TL.rul, "#0f1115");
  box(0, TL.rul, W, TL.loop, "#0c0e12");
  box(0, tlTop(), W, TL.reg, "#12151a");
  g.textBaseline = "middle";
  /* bar lines, as many as there is room for */
  const barPx = BAR * songPps;
  let every = 1;
  while (barPx * every < 34) every *= 2;
  g.font = "10px ui-monospace,monospace";
  for (let b = Math.floor(from / BAR / every) * every; b * BAR <= to; b += every) {
    const x = Math.round(songX(b * BAR)) + 0.5;
    box(x, TL.rul, 1, tlHeight() - TL.rul, "#242933");
    box(x, 6, 1, TL.rul - 6, "#39414f");
    g.fillStyle = "#878d9a"; g.fillText(String(b + 1), x + 4, TL.rul / 2 + 3);
  }
  for (let t = 0; t <= 8; t++) box(0, tlLanes() + t * TL.lane - 1, W, 1, "#0e1014");
  /* the loop */
  const drawn = songDrag && songDrag.k === "loop" ? songDrag : null;
  const la = drawn ? drawn.a : SONG.a, lb = drawn ? drawn.b : SONG.b;
  if (drawn || SONG.loopSet) {
    g.globalAlpha = drawn || SONG.loopOn ? 1 : 0.35;
    g.fillStyle = "#39d0c8"; round(songX(la), TL.rul + 2, Math.max(2, (lb - la) * songPps), TL.loop - 4, 3); g.fill();
    g.globalAlpha = 1;
  }
  /* regions, and what each plays on its tracks */
  for (const r of SONG.regs) {
    if (r.end < from || r.start > to) continue;
    const x = songX(r.start) + 1, w = Math.max(2, r.len * songPps - 2), y = tlTop() + 3, h = TL.reg - 6;
    const sel = r.id === songSel;
    round(x, y, w, h, 5);
    g.fillStyle = songColor(r); g.fill();
    g.save(); g.clip();
    if (r.uq) {
      g.strokeStyle = "rgba(0,0,0,.14)"; g.lineWidth = 5;
      for (let k = Math.max(0, Math.floor((-x) / 14)) * 14 - h; k < w && x + k < W; k += 14) {
        g.beginPath(); g.moveTo(x + k, y + h); g.lineTo(x + k + h, y); g.stroke();
      }
      g.lineWidth = 1;
    }
    if (w > 18) box(x + w - 8, y, 8, h, "rgba(0,0,0,.2)");
    /* its name stays in sight while any of it is */
    const tx = Math.max(x + 8, Math.min(TL.gut + 8, x + w - 40));
    g.fillStyle = "#0b0d11"; g.font = "700 12px ui-sans-serif,system-ui,sans-serif";
    if (w > 20) g.fillText(r.name, tx, y + h / 2 + 1);
    if (w > 78) {
      const nw = g.measureText(r.name).width;
      g.font = "11px ui-sans-serif,system-ui,sans-serif"; g.globalAlpha = 0.75;
      g.fillText(songLenText(r.len), tx + nw + 7, y + h / 2 + 1); g.globalAlpha = 1;
    }
    g.restore();
    if (sel) { g.strokeStyle = "#fff"; g.lineWidth = 2; round(x, y, w, h, 5); g.stroke(); g.lineWidth = 1; }
    for (let t = 0; t < 8; t++) if (r.e[t]) songDrawCell(g, r, t, r.e[t], x, w, from, to, sel);
  }
  if (songGhost) {
    const x = songX(songGhost.a), w = songGhost.len * songPps;
    g.fillStyle = "rgba(57,208,200,.14)"; g.strokeStyle = "#39d0c8"; g.lineWidth = 2; g.setLineDash([5, 4]);
    round(x + 1, tlTop() + 1, Math.max(4, w - 2), TL.reg - 2, 5); g.fill(); g.stroke();
    g.setLineDash([]); g.lineWidth = 1;
  }
  /* the names, over whatever scrolled under them */
  box(0, 0, TL.gut, H, "#171a20"); box(TL.gut - 1, 0, 1, H, "#000");
  g.fillStyle = "#878d9a"; g.font = "11px ui-sans-serif,system-ui,sans-serif";
  g.fillText("Bars", 8, TL.rul / 2 + 1); g.fillText("Regions", 8, tlTop() + TL.reg / 2 + 1);
  g.font = "10px ui-sans-serif,system-ui,sans-serif"; g.fillText("Loop", 8, TL.rul + TL.loop / 2 + 1);
  g.font = "11px ui-monospace,monospace";
  for (let t = 0; t < 8; t++) {
    const y = tlLanes() + t * TL.lane, off = SONG.run && (SONG.off >> t) & 1, tr = M.tracks[t];
    box(0, y + TL.lane - 1, TL.gut, 1, "#0e1014");
    g.globalAlpha = off ? 0.45 : 1;
    box(8, y + TL.lane / 2 - 7, 8, 14, trackColor(t));
    g.fillStyle = "#e9ebf0";
    g.save(); g.beginPath(); g.rect(0, y, TL.gut - 4, TL.lane); g.clip();
    g.fillText((t + 1) + " " + (off ? "off song" : (tr && trackInstName(tr, t)) || ""), 22, y + TL.lane / 2 + 1);
    g.restore(); g.globalAlpha = 1;
  }
  songHead();
}
/** One track of a region: the notes of what it plays, as often as they come
 * round in it, and the Session clip's letter where it is a linked one. */
function songDrawCell(g, r, t, e, x, w, from, to, sel) {
  const y = tlLanes() + t * TL.lane + 2, h = TL.lane - 5;
  const open = songEd && songEd.id === r.id && songEd.t === t;
  g.globalAlpha = r.uq ? 1 : 0.8; g.fillStyle = trackColor(t); g.fillRect(x, y, w, h); g.globalAlpha = 1;
  const p = songPics[t + ":" + e.clip];
  g.save(); g.beginPath(); g.rect(x, y, w, h); g.clip();
  if (p && p.pic && p.len > 0) {
    const col = p.len / PIC_COLS, cw = Math.max(1, col * songPps * 0.85), a = Math.max(r.start, from), b = Math.min(r.end, to);
    g.fillStyle = songInk(t, 0.72);
    if (p.len * songPps >= 10)
      for (let k = Math.floor((a - e.start + e.off) / p.len); ; k++) {
        const at = e.start - e.off + k * p.len;
        if (at >= b) break;
        for (let i = 0; i < PIC_COLS; i++) {
          if (p.pic[i] === ".") continue;
          const s = at + i * col;
          if (s < r.start - 0.01 || s > b) continue;
          g.fillRect(songX(s) + 1, y + 2 + (88 - p.pic.charCodeAt(i)) / 23 * (h - 6), cw, 2.5);
        }
      }
  }
  if (e.slot >= 0 && w > 16) {
    const tx = Math.max(x + 3, TL.gut + 3);
    g.font = "700 10px ui-monospace,monospace"; g.fillStyle = songInk(t, 0.9);
    g.fillText(SCENE_LETTERS[e.slot], tx, y + 6);
  }
  g.restore();
  if (open || sel) {
    g.strokeStyle = open ? "#fff" : "rgba(255,255,255,.5)"; g.lineWidth = open ? 2 : 1;
    g.strokeRect(x + 0.5, y + 0.5, Math.max(1, w - 1), h - 1); g.lineWidth = 1;
  }
}

/* The playhead and the place it names; runs while the song does. */
let songRaf = 0;
function songHead() {
  const ph = sEl("songph"), pos = songPos(), x = songX(pos);
  ph.style.display = x >= TL.gut && x <= sEl("tl").clientWidth ? "block" : "none";
  ph.style.transform = "translateX(" + x + "px)";
  const at = "BAR " + (Math.floor(pos / BAR) + 1) + "." + (Math.floor(pos % BAR / BEAT) + 1);
  if (sEl("songpos").textContent !== at) { sEl("songpos").textContent = at; songInsp(); }
}
function songFrame() {
  songRaf = 0;
  if (curView !== "song") return;
  if (songAnchor.run && songFollow && !songDrag) {
    const tl = sEl("tl"), x = songX(songPos());
    if (x < TL.gut || x > tl.clientWidth - 60) tl.scrollLeft = Math.max(0, songPos() * songPps - 20);
  }
  songHead();
  if (songAnchor.run) songRaf = requestAnimationFrame(songFrame);
}

/* ---- the region's panel -------------------------------------------------- */
let songInspHtml = "";
function songInsp() {
  const el = sEl("songinsp"), r = songReg(songSel), pos = songPos();
  let h;
  if (!r) {
    h = `<h4>${SONG.regs.length ? "No region selected" : "The song is empty"}</h4><div class="sub">` +
      (SONG.regs.length ? "Click a region to edit it, or drag" : "Drag") + " a clip or a scene from the grid to make one.</div>";
  } else {
    const len = songLenWant[r.id] || r.len, stop = songPlaying() ? ' disabled title="Stop playback first"' : "";
    const cut = Math.floor(pos / BEAT) * BEAT, inside = cut > r.start && cut < r.end;
    const nx = SONG.regs[r.i + 1], pv = SONG.regs[r.i - 1];
    h = `<h4>${escMix(r.name)}</h4><div class="sub">${songSpan(r)} · ${r.uq ? "Unique: its own copies" : "Linked to Session"}</div>` +
      `<div class="r"><span>Length</span><span class="seg"><button data-a="len-" aria-label="Shorter"${len <= BEAT ? " disabled" : ""}>−</button>` +
      `<span class="lenv">${songLenText(len)}</span><button data-a="len+" aria-label="Longer">+</button></span></div>` +
      `<div class="r"><span>Tracks</span><span class="trks">` + r.e.map((e, t) =>
        `<button data-tk="${t}" class="${e ? "" : "off"}" style="${songChip(t)}" title="${e ? "Take track " + (t + 1) + " out"
          : r.uq && !songSampled(t) ? "Add an empty clip for track " + (t + 1) : "Track " + (t + 1) + " is not in this region"}">${t + 1}</button>`).join("") +
      `</span></div><div class="r top"><span>Color</span><span class="sw">` + SONG_PAL.map(([c, n, rgb]) =>
        `<button data-c="${c}" style="background:${rgb || (r.uq ? songRgb[120] : songRgb[11])}" class="${c === r.color ? "on" : ""}${c ? "" : " def"}" title="${n}" aria-label="${n}"></button>`).join("") +
      `</span></div><div class="col"><button data-a="play">Play from here</button><button data-a="loop">Loop this region</button>` +
      `<button data-a="clips"${songEd && songEd.id === r.id ? " disabled" : ""}>Edit clips</button></div>` +
      `<div class="col"><button data-a="split"${inside ? "" : ' disabled title="Shift-click the ruler to put the playhead inside the region"'}>Split at playhead</button>` +
      (r.uq ? "" : `<button data-a="uq"${stop}>Make unique</button>`) +
      (pv ? `<button data-a="mp"${stop}>Merge with previous</button>` : "") + (nx ? `<button data-a="mn"${stop}>Merge with next</button>` : "") +
      `<button data-a="ins">Insert 1 bar before</button><button data-a="del" class="danger">Delete</button></div>`;
  }
  if (h === songInspHtml) return;                    /* never under a finger for nothing */
  songInspHtml = h; el.innerHTML = h;
}
const songSampled = t => { const tr = M && M.tracks[t]; return !!tr && (tr.pm === PM_AUDIO || tr.pm === PM_SLICER); };

/** The whole view, from what the device last said. */
function songRender() {
  if (!M || curView !== "song") return;
  songLayout(); songDraw(); songInsp(); songEdBar();
  const play = songPlaying();
  sEl("songloop").classList.toggle("on", SONG.loopOn);
  sEl("songfollow").classList.toggle("on", songFollow);
  sEl("songgrid").classList.toggle("on", songEd ? songGridEd : songGrid);
  sEl("songback").style.display = SONG.run && SONG.off ? "" : "none";
  sEl("songflat").disabled = play || !SONG.regs.length || (SONG.regs.length === 1 && SONG.regs[0].uq);
  sEl("songflat").title = play ? "Stop playback first" : "Join every region into one";
  sEl("songclr").disabled = !SONG.regs.length;
  sEl("songhint").textContent = songEd ? "Play loops this region while its clips are open."
    : SONG.regs.length ? "Click the ruler to play from there. Double-click a clip to edit it." : "Drag a clip or a scene from the grid onto the timeline.";
  if (songAnchor.run && !songRaf) songRaf = requestAnimationFrame(songFrame);
}

/* ---- edits: each one request to the Move -------------------------------- */
const songDo = (text, done) => askDevice(text, { done: ok => { songGhost = null; if (done) done(ok); songRender(); } });

/** The length dialed with − and +: sent once the presses pause, each region's
 * on its own. */
const songLenT = {};
function songLen(r, by) {
  const len = songLenWant[r.id] || r.len, nx = SONG.regs[r.i + 1];
  const step = len > BAR || (len === BAR && by > 0) ? BAR : BEAT;
  const room = (nx ? nx.start : SONG_STEPS) - r.start, want = Math.max(BEAT, Math.min(room, len + by * step));
  if (want === len) { if (by > 0) showNotice("The next region starts there"); return; }
  songLenWant[r.id] = want;
  const id = r.id;
  clearTimeout(songLenT[id]);
  songLenT[id] = setTimeout(() => { delete songLenT[id]; songDo("len " + id + " " + want, () => { delete songLenWant[id]; }); }, 350);
  songInsp();
}
function songDelete(r) {
  const go = close => songDo("del " + r.id + " " + close);
  if (!SONG.regs[r.i + 1]) { go(0); return; }
  showConfirm("Delete " + r.name + "?", ["Later regions can move up to close the gap."],
    how => go(how === "alt" ? 0 : 1), null, ["Close the gap", "Cancel", "Leave the gap"]);
}
function songPlace(r, to, copy) {
  /* (by id: the regions are made anew with every message from the device) */
  const hit = SONG.regs.some(o => (copy || o.id !== r.id) && o.start < to + r.len && o.end > to);
  const go = mode => songDo((copy ? "copy " : "move ") + r.id + " " + to + " " + mode);
  if (!hit) { go(0); return; }
  showConfirm((copy ? "Copy " : "Move ") + r.name + " to bar " + songBar(to) + "?", ["There is already a region there."],
    how => go(how === "alt" ? 0 : 1), () => { songGhost = null; songRender(); }, ["Push later regions back", "Cancel", "Overwrite"]);
}
/** A Session clip ({t, c}) or a whole scene ({scene}) into the region at
 * `step`, or a new region there. */
function songLink(d, step) {
  const r = songRegAt(step), at = r ? r.start : step;
  const go = () => songDo(d.scene !== undefined ? "linkrow " + at + " " + d.scene : "link " + at + " " + d.t + " " + d.c, ok => {
    if (!ok) return;
    const n = songRegAt(at);
    if (n) songSel = n.id;
    if (curView !== "song") showNotice("Added to the song at bar " + songBar(at));
  });
  const over = r && r.uq && (d.scene !== undefined ? M.tracks.some((x, t) => x.has[d.scene] && r.e[t]) : r.e[d.t]);
  if (!over) { go(); return; }
  showConfirm("Replace the copy in " + r.name + "?", ["Its notes there go."], go, () => { songGhost = null; songRender(); }, ["Replace", "Cancel"]);
}
/** Where a clip dropped on step s goes: the region there, or a new one from
 * the bar line, or from where a region ends inside that bar. */
function songDropAt(s) {
  const r = songRegAt(s);
  if (r) return r.start;
  const a = Math.floor(s / BAR) * BAR, p = songRegAt(a);
  return p ? p.end : a;
}
/** The clip menu's Add to song. */
function songAdd(d) {
  const r = curView === "song" && songReg(songSel);
  songLink(d, r ? r.start : Math.ceil(SONG.len / BAR) * BAR);
}
/** How long a region made from that clip or scene lasts. */
function songNewLen(d, at) {
  let n = 0;
  for (let t = 0; t < 8; t++)
    if (d.scene !== undefined ? M.tracks[t] && M.tracks[t].has[d.scene] : t === d.t)
      n = Math.max(n, songCs[t * 16 + (d.scene !== undefined ? d.scene : d.c)] || 0);
  const nx = SONG.regs.find(r => r.start > at);
  return Math.min(n || BAR, (nx ? nx.start : SONG_STEPS) - at);
}
/** Play in the Song view: the song, from the region whose clips are open, the
 * loop, or the start. */
function songPlay() {
  const er = songEd && songReg(songEd.id);
  songDo("play " + (er ? er.start : SONG.loopOn ? SONG.a : 0));
}

sEl("songinsp").onclick = e => {
  const b = e.target.closest("button"), r = songReg(songSel);
  if (!b || !r) return;
  const d = b.dataset;
  if (d.c !== undefined) { songDo("color " + r.id + " " + d.c); return; }
  if (d.tk !== undefined) {
    const t = +d.tk;
    if (r.e[t]) songOut(r, t);
    else if (r.uq) songOpen(r, t);
    else showNotice("Drag a clip from the grid to add track " + (t + 1));
    return;
  }
  songAct(r, d.a);
};
function songOut(r, t) {
  const go = () => songDo("out " + r.id + " " + t);
  if (r.uq) showConfirm("Take track " + (t + 1) + " out?", ["Its notes in " + r.name + " go."], go, null, ["Take out", "Cancel"]);
  else go();
}
/** A region's edits, from its panel and its menu. */
function songAct(r, a) {
  const pv = SONG.regs[r.i - 1], nx = SONG.regs[r.i + 1];
  switch (a) {
    case "len-": songLen(r, -1); break;
    case "len+": songLen(r, 1); break;
    case "play": songDo("play " + r.start); break;
    case "loop": songDo("loop " + r.start + " " + r.end); break;
    case "clips": songOpen(r, r.e[M.sel.t] ? M.sel.t : r.e.findIndex(Boolean)); break;
    case "split": songDo("split " + r.id + " " + Math.floor(songPos() / BEAT) * BEAT); break;
    case "uq": songDo("uniq " + r.id); break;
    case "mp": songDo("merge " + pv.id + " " + r.id); break;
    case "mn": songDo("merge " + r.id + " " + nx.id); break;
    case "ins": songDo("ins " + r.start + " " + BAR); break;
    case "del": songDelete(r); break;
  }
}

/* ---- the timeline's menus (web_ui_menu.js) ------------------------------- */
const SONG_STOP = "Stop playback first";
/** What was pressed: h is songHit's. */
function songMenu(h, at) {
  const r = h.reg, bar = Math.floor(h.step / BAR) * BAR, beat = Math.floor(h.step / BEAT) * BEAT;
  if (h.zone === "names") { if (h.t < 0) return false; openTrackGear(h.t, at); return true; }
  if (h.zone === "loop") {
    const over = songRegAt(h.step);
    openMenu(at, "Loop", [
      over && { label: "Loop " + over.name, go: () => songAct(over, "loop") },
      !SONG.loopSet && { label: "Loop bar " + songBar(bar), go: () => songDo("loop " + bar + " " + (bar + BAR)) },
      SONG.loopSet && { label: "Loop on", cur: SONG.loopOn, go: () => songDo("loopon " + (SONG.loopOn ? 0 : 1)) },
      SONG.loopSet && { label: "Start at bar " + songBar(bar), off: bar >= SONG.b || bar === SONG.a, go: () => songDo("loop " + bar + " " + SONG.b) },
      SONG.loopSet && { label: "End after bar " + songBar(bar), off: bar + BAR <= SONG.a || bar + BAR === SONG.b, go: () => songDo("loop " + SONG.a + " " + (bar + BAR)) },
      SONG.loopSet && null, SONG.loopSet && { label: "Clear loop", danger: true, go: () => songDo("loopclr") }]);
    return true;
  }
  if (r && h.zone === "lanes" && h.t >= 0) { songSel = r.id; songRender(); songCellMenu(r, h.t, h, at); return true; }
  if (r) { songSel = r.id; songRender(); songRegMenu(r, h, at); return true; }
  const cp = songReg(songCopied), cc = clipClipboard && M.tracks[clipClipboard.t].has[clipClipboard.c] && clipClipboard;
  const free = !songRegAt(bar);                /* (a bar a region ends inside of: from the ruler or past it) */
  openMenu(at, "Bar " + songBar(bar), [
    { label: "Play from here", off: !SONG.regs.length, go: () => songDo("play " + beat) },
    { label: "Put the playhead here", off: songAnchor.run && SONG_STOP, go: () => { songAt = beat; songRender(); } },
    null,
    cp && { label: "Paste " + cp.name, go: () => songPlace(cp, bar, true) },
    cc && free && { label: "Add track " + (cc.t + 1) + ", clip " + SCENE_LETTERS[cc.c], go: () => songLink({ t: cc.t, c: cc.c }, bar) },
    h.zone === "ruler" && { label: "Insert 1 bar here", off: bar >= SONG.len, go: () => songDo("ins " + bar + " " + BAR) }]);
  return true;
}
function songRegMenu(r, h, at) {
  const pv = SONG.regs[r.i - 1], nx = SONG.regs[r.i + 1], stop = songPlaying() && SONG_STOP, cp = songReg(songCopied);
  const cut = Math.floor(h.step / BEAT) * BEAT, act = a => () => songAct(r, a);
  openMenu(at, r.name + ", " + songSpan(r).toLowerCase(), [
    { label: "Play from here", go: act("play") },
    { label: "Loop this region", go: act("loop") },
    { label: "Edit clips", off: !r.e.some(Boolean) || !!(songEd && songEd.id === r.id), go: act("clips") },
    null,
    { label: "Copy", go: () => { songCopied = r.id; showNotice(r.name + " copied. Right-click where it goes, or hold a finger there."); } },
    { label: "Duplicate", title: "A copy right after it; later regions move back", go: () => songDo("copy " + r.id + " " + r.end + " 1") },
    cp && { label: "Paste " + cp.name + " before", go: () => songDo("copy " + cp.id + " " + r.start + " 1") },
    cp && { label: "Paste " + cp.name + " after", go: () => songDo("copy " + cp.id + " " + r.end + " 1") },
    null,
    !r.uq && { label: "Make unique", off: stop, title: "Its own copies of its clips, apart from Session", go: act("uq") },
    { label: "Split at bar " + songBar(cut), off: cut <= r.start || cut >= r.end, go: () => songDo("split " + r.id + " " + cut) },
    pv && { label: "Merge with previous", off: stop, go: act("mp") },
    nx && { label: "Merge with next", off: stop, go: act("mn") },
    { label: "Insert 1 bar before", go: act("ins") },
    { label: "Color…", go: () => openMenu(at, r.name + " color", [{ cur: r.color, go: c => songDo("color " + r.id + " " + c),
      colors: SONG_PAL.map(([c, n, rgb]) => [c, n, rgb || (r.uq ? songRgb[120] : songRgb[11])]) }]) },
    null,
    { label: "Delete", danger: true, go: act("del") }]);
}
/** One track of a region: the clip there, or the place for one. */
function songCellMenu(r, t, h, at) {
  const e = r.e[t], cc = clipClipboard && clipClipboard.t === t && M.tracks[t].has[clipClipboard.c] && clipClipboard;
  const add = cc && !(e && e.slot === cc.c) && { label: (e ? "Replace with clip " : "Add clip ") + SCENE_LETTERS[cc.c], go: () => songLink({ t, c: cc.c }, r.start) };
  const more = { label: "More for " + r.name + "…", go: () => songRegMenu(r, h, at) };
  const open = songEd && songEd.id === r.id && songEd.t === t;
  openMenu(at, "Track " + (t + 1) + " in " + r.name, e ? [
    { label: "Edit clip", off: !!open, go: () => songOpen(r, t) },
    e.slot >= 0 && { label: "Show clip " + SCENE_LETTERS[e.slot] + " in the sequencer", go: () => viewClip(t, e.slot) },
    !r.uq && { label: "Make region unique", off: songPlaying() && SONG_STOP, go: () => songAct(r, "uq") },
    add, null,
    { label: "Take out of " + r.name, danger: true, go: () => songOut(r, t) }, null, more
  ] : [
    r.uq && { label: "Add an empty clip", off: songSampled(t) && "Add audio to this region on the Move", go: () => songOpen(r, t) },
    add, null, more]);
}

/* ---- pointer on the timeline -------------------------------------------- */
function songHit(e) {
  const q = sEl("songcv").getBoundingClientRect(), x = e.clientX - q.left, y = e.clientY - q.top;
  const step = Math.max(0, (x - TL.gut + sEl("tl").scrollLeft) / songPps);
  const h = { x, y, step, reg: null, t: -1, zone: x < TL.gut ? "names" : y < TL.rul ? "ruler" : y < tlTop() ? "loop" : y < tlLanes() ? "regions" : "lanes" };
  if (h.zone === "regions" || h.zone === "lanes") h.reg = songRegAt(step) || null;
  if (y >= tlLanes()) { h.t = Math.floor((y - tlLanes()) / TL.lane); if (h.t > 7) h.t = -1; }
  h.edge = h.zone === "regions" && h.reg && songX(h.reg.end) - x < (e.pointerType === "touch" || e.pointerType === "pen" ? 18 : 9);
  return h;
}
const songSnap = (s, n) => Math.round(s / n) * n;
(function () {
  const tl = sEl("tl"), cv = sEl("songcv");
  let tap = null, last = { key: "", at: 0 }, hold = 0;
  /* a press becomes a drag: at once with a mouse, after a hold with a finger
   * (which otherwise scrolls the song). A held finger also has the menu up,
   * which goes as soon as it moves. */
  const held = () => {
    const p = tap;
    if (!p) return;
    begin();
    p.held = true;
    if (songMenu(p.h, { x: p.x, y: p.y })) menuAte = true;
  };
  const begin = () => {
    const h = tap.h, r = h.reg;
    clearTimeout(hold);
    if (h.zone === "loop") songDrag = { k: "loop", from: Math.floor(h.step / BAR) * BAR, a: Math.floor(h.step / BAR) * BAR, b: Math.floor(h.step / BAR) * BAR + BAR };
    else if (h.zone === "regions" && r) {
      songSel = r.id;
      songDrag = h.edge ? { k: "len", r, len: r.len } : { k: "move", r, grab: h.step - r.start, to: r.start };
    } else return;
    tap.drag = true;
    songRender();
  };
  cv.addEventListener("pointerdown", e => {
    if (e.button || !M || !e.isPrimary) return;
    tap = { h: songHit(e), x: e.clientX, y: e.clientY, touch: e.pointerType === "touch" || e.pointerType === "pen", drag: false };   /* (a finger or a pen) */
    if (tap.touch) { hold = setTimeout(held, 350); return; }
    try { cv.setPointerCapture(e.pointerId); } catch (_) { /* ignore */ }
    if (tap.h.reg) { songSel = tap.h.reg.id; songRender(); }
  });
  cv.addEventListener("pointermove", e => {
    if (!tap) { const h = songHit(e); cv.style.cursor = h.edge ? "ew-resize" : h.zone === "regions" && h.reg ? "grab" : h.zone === "loop" ? "crosshair" : h.zone === "names" ? "default" : "pointer"; return; }
    if (!tap.drag) {
      if (Math.hypot(e.clientX - tap.x, e.clientY - tap.y) < 5) return;
      if (tap.touch) { clearTimeout(hold); return; }
      begin();
      if (!tap.drag) return;
    } else if (tap.held && !tap.moved) {
      if (Math.hypot(e.clientX - tap.x, e.clientY - tap.y) < 8) return;
      tap.moved = true;
      closeMenu();
    }
    const h = songHit(e), d = songDrag;
    if (d.k === "loop") { const b = Math.floor(h.step / BAR) * BAR; d.a = Math.min(d.from, b); d.b = Math.max(d.from, b) + BAR; }
    else if (d.k === "len") {
      const nx = SONG.regs[d.r.i + 1];
      d.len = Math.max(BEAT, Math.min((nx ? nx.start : SONG_STEPS) - d.r.start, songSnap(h.step - d.r.start, BEAT)));
      songGhost = { a: d.r.start, len: d.len };
    } else {
      d.copy = e.altKey;
      d.to = Math.max(0, Math.min(SONG_STEPS - d.r.len, songSnap(h.step - d.grab, e.shiftKey ? BEAT : BAR)));
      songGhost = { a: d.to, len: d.r.len };
    }
    songDraw();
  });
  const drop = e => {
    const d = songDrag; songDrag = null;
    if (d.k === "loop") songDo("loop " + d.a + " " + d.b);
    else if (d.k === "len" && d.len !== d.r.len) songDo("len " + d.r.id + " " + d.len);
    else if (d.k === "move" && d.to !== d.r.start) songPlace(d.r, d.to, d.copy || e.altKey);
    else { songGhost = null; songRender(); }
  };
  cv.addEventListener("pointerup", e => {
    clearTimeout(hold);
    const p = tap; tap = null;
    if (!p) return;
    if (p.held && !p.moved) { songDrag = songGhost = null; songRender(); return; }      /* its menu is up */
    if (p.drag) { drop(e); return; }
    if (Math.hypot(e.clientX - p.x, e.clientY - p.y) > 8) return;
    const h = p.h, key = h.reg ? h.reg.id + ":" + h.t : "", twice = key && last.key === key && now() - last.at < 450;
    last = { key: twice ? "" : key, at: now() };
    if (h.zone === "ruler") {
      const at = Math.floor(h.step / BEAT) * BEAT;
      if (e.shiftKey && !songAnchor.run) { songAt = at; songRender(); }   /* the playhead there, nothing played */
      else songDo("play " + at);
      return;
    }
    if (h.zone === "names") { if (h.t >= 0) jumpTo("sound", h.t); return; }
    if (h.zone === "loop") return;
    if (h.reg && h.t >= 0 && (twice || (songEd && !(songEd.id === h.reg.id && songEd.t === h.t)))) { songOpen(h.reg, h.t); return; }
    songSel = h.reg ? h.reg.id : songEd ? songSel : 0;
    songRender();
  });
  cv.addEventListener("pointercancel", () => { clearTimeout(hold); tap = null; songDrag = null; songGhost = null; songRender(); });
  cv.addEventListener("touchmove", e => { if (songDrag) e.preventDefault(); }, { passive: false });
  menuFor("#songcv", (el, at, e) => {
    clearTimeout(hold);
    tap = songDrag = songGhost = null;         /* (Ctrl-click: a press that was not one) */
    if (M && !songMenu(songHit(e), at)) closeMenu();
  }, { hold: false });
  tl.addEventListener("scroll", songDraw, { passive: true });
  tl.addEventListener("wheel", e => {
    if (!e.ctrlKey && !e.metaKey) return;
    e.preventDefault(); songZoom(Math.pow(1.01, -e.deltaY), songHit(e));
  }, { passive: false });
  /* a clip or a scene from the session grid */
  tl.addEventListener("dragover", e => {
    if (!clipDrag) return;
    e.preventDefault();
    const h = songHit(e), r = songRegAt(h.step), a = songDropAt(h.step);
    songGhost = { a, len: r ? r.len : songNewLen(clipDrag, a) };
    songDraw();
  });
  tl.addEventListener("dragleave", () => { songGhost = null; songDraw(); });
  tl.addEventListener("drop", e => {
    if (!clipDrag) return;
    e.preventDefault();
    const d = clipDrag, h = songHit(e); clipDrag = null;
    songLink(d, songDropAt(h.step));
  });
  window.addEventListener("resize", () => songRender());
})();
function songZoom(f, h) {
  const tl = sEl("tl"), x = h ? h.x - TL.gut : 0, at = (tl.scrollLeft + x) / songPps;
  songPps = Math.max(0.12, Math.min(12, songPps * f));
  songLayout();
  tl.scrollLeft = at * songPps - x;
  songKeep(); songRender();
}

/* ---- a region's clips, open in the note editor --------------------------- */
/** Open track t of region r below the timeline: what it plays, or (a unique
 * region without that track) an empty clip made for it. A linked clip is the
 * Session's own: said first, once. */
function songOpen(r, t) {
  if (t < 0) { showNotice("This region has no clips"); return; }
  const e = r.e[t];
  if (!e) {
    if (!r.uq) showNotice("Track " + (t + 1) + " has no clip in " + r.name);
    else if (songSampled(t)) showNotice("Add audio to this region on the Move");
    else songDo("blank " + r.id + " " + t, ok => { const n = ok && songRegAt(r.start); if (n && n.e[t]) songEnter(n, t); });
    return;
  }
  const key = t + ":" + e.clip;
  if (r.uq || songOk.has(key)) { songEnter(r, t); return; }
  const n = SONG.regs.filter(o => o !== r && o.e[t] && o.e[t].clip === e.clip).length;
  const lines = ["Edits change it in Session" + (n ? " and in " + n + " other region" + (n > 1 ? "s" : "") : "") + " too."];
  if (songPlaying()) lines.push("Stop playback to make the region unique.");
  showConfirm("Track " + (t + 1) + " plays Session clip " + SCENE_LETTERS[e.slot], lines, how => {
    if (how !== "alt") { songOk.add(key); songEnter(r, t); return; }
    songDo("uniq " + r.id, ok => { const u = ok && songRegAt(r.start); if (u && u.e[t]) songEnter(u, t); });
  }, null, ["Edit linked clip", "Cancel", songPlaying() ? "" : "Make unique first"]);
}
function songEnter(r, t) {
  const same = songEd && songEd.id === r.id;
  if (!songEd) songGridEd = false;
  songEd = { id: r.id, start: r.start, t, c: r.e[t].clip };
  songSel = r.id;
  selectClip(t, r.e[t].clip);
  if (!same) songAud(r);                 /* Play loops it; playing, from its start */
  songPanes();
}
/* Play loops the region whose clips are open, as on the Move. A refusal
 * (a region is open there) is no reason not to edit. */
let songAudOn = false;
function songAud(r) { songAudOn = true; ask("aud " + r.id + " 1", code => { if (code !== 0) songAudOn = false; }); }
function songAudEnd() { if (songAudOn) { songAudOn = false; ask("aud 0"); } }

/** Close the editor; the selection goes back to a Session clip (`keep`: it
 * already did, that is why it closes). */
function songClose(keep) {
  if (!songEd) return;
  const was = songEd; songEd = null;
  songOk.clear();
  songAudEnd();
  if (!keep && M) selectClip(was.t, was.c < 16 ? was.c : sessClip(was.t));
  songPanes();
}
/** A Session clip of that track: the one shown, else the one it plays. */
function sessClip(t) {
  if (M.sel.c < 16) return M.sel.c;
  const c = M.tracks[t] ? M.tracks[t].ac : 0;
  return c >= 0 && c < 16 ? c : 0;
}
/* selectClip was called (web_ui_seq.js): for another clip than the one open? */
function songSelected(t, c) { if (songEd && (songEd.t !== t || songEd.c !== c)) songClose(true); }
/* The song changed: the open clip's region may have moved, gone, or have
 * another clip there now (an Undo, Make unique, an edit on the Move). */
function songEdFollow() {
  if (!songEd) return;
  const r = songReg(songEd.id), e = r && r.e[songEd.t];
  if (!e) { if (askNow) return; songClose(); return; }
  if (r.start !== songEd.start) { songEd.start = r.start; songAud(r); }
  if (e.clip !== songEd.c) { songEd.c = e.clip; selectClip(songEd.t, e.clip); }
}
let songEdHtml = "";
function songEdBar() {
  const r = songEd && songReg(songEd.id), el = sEl("songed");
  if (!r || !r.e[songEd.t]) { if (songEdHtml) { songEdHtml = ""; el.innerHTML = ""; } return; }
  const t = songEd.t, e = r.e[t], p = songPics[t + ":" + e.clip], n = p && p.len ? r.len / p.len : 1;
  const h = `<span class="trks">` + r.e.map((x, i) => `<button data-t="${i}" class="${x ? "" : "off"}${i === t ? " cur" : ""}" style="${songChip(i)}" ` +
      `title="Track ${i + 1}${x ? "" : r.uq && !songSampled(i) ? ": add an empty clip" : ": no clip here"}">${i + 1}</button>`).join("") + `</span>` +
    `<span class="ttl">${escMix(trackInstName(M.tracks[t], t) || "Track " + (t + 1))} in ${escMix(r.name)}</span>` +
    `<span class="st${e.slot >= 0 ? " lk" : ""}">${e.slot >= 0 ? "Linked to Session clip " + SCENE_LETTERS[e.slot] : "Own copy"}` +
    `${n > 1 ? ", plays " + +n.toFixed(2) + " times here" : ""}</span><span class="spacer"></span><button data-x="1" title="Back to the song (Esc)">Done</button>`;
  if (h === songEdHtml) return;
  songEdHtml = h; el.innerHTML = h;
}
sEl("songed").onclick = e => {
  const b = e.target.closest("button");
  if (!b) return;
  if (b.dataset.x) { songClose(); return; }
  const r = songEd && songReg(songEd.id);
  if (r && +b.dataset.t !== songEd.t) songOpen(r, +b.dataset.t);
};

/* ---- the view's panes (setView, web_ui_mix.js) --------------------------- */
function songPanes() {
  const on = curView === "song", ed = on && !!songEd;
  document.body.classList.toggle("ed", ed);
  sEl("songv").style.display = on ? "" : "none";
  sEl("songed").style.display = ed ? "" : "none";
  if (!on) return;
  sEl("session").style.display = (songEd ? songGridEd : songGrid) ? "" : "none";
  sEl("main").style.display = ed ? "" : "none";
  songRender();
  if (ed && M) { layout(); draw(); }
}
const songRollShown = () => curView === "seq" || (curView === "song" && !!songEd);

sEl("viewSong").onclick = () => setView("song");
sEl("songloop").onclick = () => {
  const r = songReg(songSel);
  if (SONG.loopSet) songDo("loopon " + (SONG.loopOn ? 0 : 1));
  else if (r) songDo("loop " + r.start + " " + r.end);
  else showNotice("Drag along the Loop row to set a loop");
};
sEl("songfollow").onclick = () => { songFollow = !songFollow; songKeep(); songRender(); };
sEl("songgrid").onclick = () => { if (songEd) songGridEd = !songGridEd; else { songGrid = !songGrid; songKeep(); } songPanes(); };
sEl("songzi").onclick = () => songZoom(1.4);
sEl("songzo").onclick = () => songZoom(1 / 1.4);
sEl("songback").onclick = () => songDo("back");
sEl("songflat").onclick = () => showConfirm("Flatten the song?", ["Joins every region into one.", "Scenes and clips stay."],
  () => songDo("flat"), null, ["Flatten", "Cancel"]);
sEl("songclr").onclick = () => showConfirm("Clear the song?", ["Removes every region. This can't be undone.", "Scenes and clips stay."],
  () => songDo("clear"), null, ["Clear song", "Cancel"]);
document.addEventListener("keydown", e => {
  if (curView !== "song" || !M || document.querySelector(".dlg:not(.notice),.picker")) return;
  const ae = document.activeElement;
  if (ae && /^(INPUT|SELECT|TEXTAREA)$/.test(ae.tagName)) return;
  if (e.key === "Escape" && songEd && !(selSet.size || marquee || selNote || selDrum || selStep >= 0)) songClose();
  else if ((e.key === "Delete" || e.key === "Backspace") && !songEd) { const r = songReg(songSel); if (r) { e.preventDefault(); songDelete(r); } }
}, true);                                   /* ahead of the roll's own (it drops its selection first) */
/* the page goes: so does the loop round the open region (no answer to wait for) */
window.addEventListener("pagehide", () => {
  if (songAudOn) { songAudOn = false; R.setParam(P + "ui_ask", askMe + (++askCount) + " aud 0"); }
});
/* Opened on a region's own clip (the page was reloaded while one was open):
 * back to a Session clip, once. */
let songBooted = false;
if (R && typeof R.onParamChange === "function") R.onParamChange(() => {
  if (!M) return;
  if (!songBooted) { songBooted = true; if (M.sel.c >= 16 && !songEd) selectClip(M.sel.t, sessClip(M.sel.t)); }
  if (curView === "song") songRender();
});
songChanged();                              /* (what arrived while the scripts loaded) */
