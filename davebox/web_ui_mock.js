/* dAVEBOx remote UI — the offline preview's Move: a song, and answers to what
 * the page asks (web_ui_ask.js), for opening web_ui.html with no device behind
 * it. Nothing here runs on the Move's own page (R._mock is the preview's).
 *
 * It keeps the shape of the device's answers, not all of its rules: those are
 * in the engine and the device UI, and tested there. */
if (R && R._mock) (function () {
  const KV = R._kv, tracks = R._tracks, put = (k, v) => { KV[P + k] = v; };
  let nid = 6, uid = 0, run = null, off = 0, hist = [], fut = [];
  let song = { loop: null, on: false, regs: [
    { id: 1, start: 0, len: 64, uq: 0, color: 0, trk: [0, 0, 0, 0, 0, -1, -1, -1], off: 0 },
    { id: 2, start: 64, len: 128, uq: 0, color: 17, trk: [1, 1, 1, 1, 1, 1, -1, -1], off: 0 },
    { id: 3, start: 192, len: 32, uq: 1, color: 0, trk: [0, 1, -1, -1, -1, -1, -1, -1], off: 0 },
    { id: 4, start: 256, len: 128, uq: 0, color: 0, trk: [2, 2, 2, -1, 1, 1, -1, 2], off: 0 }] };
  const clipLen = (t, c) => [16, 32, 64, 16][(t + c) % 4];
  const pic = (t, c) => { let x = t * 7 + c * 13 + 5, s = "";
    for (let i = 0; i < 32; i++) { x = (x * 37 + 11) % 101; s += x % (t % 3 + 2) ? "." : String.fromCharCode(65 + x % 24); } return s; };
  const end = r => r.start + r.len, copy = x => JSON.parse(JSON.stringify(x));
  function send() {
    const rs = song.regs.sort((a, b) => a.start - b.start), len = rs.length ? end(rs[rs.length - 1]) : 0, pics = {};
    put("rui_song", [len, song.loop ? 1 : 0, song.on ? 1 : 0, song.loop ? song.loop[0] : 0, song.loop ? song.loop[1] : 0].join(":"));
    put("rui_song_pos", run === null ? "0:0:0:0:0" : "1:" + run + ":" + off + ":0:12000");
    put("rui_song_sr", rs.map(r => [r.id, r.start, r.len, r.uq, r.trk.reduce((m, x, t) => m | (x >= 0 ? 1 << t : 0), 0), r.color].join(":") + ";").join(""));
    put("rui_song_rg", tracks.map((_, t) => rs.filter(r => r.trk[t] >= 0).map(r => {
      const own = r.uq ? r.id : -1, c = r.uq ? 17 + own : r.trk[t];
      pics[t + ":" + c] = t + ":" + c + ":" + (r.uq ? r.len : clipLen(t, c)) + ":" + pic(t, r.trk[t]) + ";";
      return [r.start, r.len, r.off, r.uq ? -1 : r.trk[t], r.id, own].join(":") + ";"; }).join("")).join("/"));
    put("rui_song_cs", tracks.map((_, t) => Array.from({ length: 16 }, (_, c) => clipLen(t, c)).join(" ")).join(" "));
    put("rui_song_pic", Object.values(pics).join(""));
    R._bump();
  }
  const answers = [];
  function answer(seq, code, text) {
    answers.push(seq + " " + code + (text ? " " + text : ""));
    while (answers.length > 3) answers.shift();
    put("rui_ans", answers.join("~"));
    send();
  }
  const reg = id => song.regs.find(r => r.id === +id), at = s => song.regs.find(r => s >= r.start && s < end(r));
  const push = (from, by) => song.regs.forEach(r => { if (r.start >= from) r.start += by; });
  function part(r, a, b) { const q = copy(r); q.start = a; q.len = b - a; if (!r.uq) q.off += a - r.start; return q; }
  function cut(a, b, but) {
    const out = [];
    song.regs.forEach(r => {
      if (r === but || end(r) <= a || r.start >= b) { out.push(r); return; }
      if (r.start < a) out.push(part(r, r.start, a));
      if (end(r) > b) out.push(Object.assign(part(r, b, end(r)), { id: nid++ }));
    });
    song.regs = out;
  }
  function link(s, sets) {
    let r = at(s);
    if (!r) {
      const nx = song.regs.filter(x => x.start > s).sort((a, b) => a.start - b.start)[0];
      const n = Math.max(...sets.map(([t, c]) => clipLen(t, c)));
      r = { id: nid++, start: s, len: Math.min(n, nx ? nx.start - s : n), uq: 0, color: 0, trk: Array(8).fill(-1), off: 0 };
      song.regs.push(r);
    }
    sets.forEach(([t, c]) => { r.trk[t] = c; });
  }
  const has = (t, c) => { const b = ((KV[P + "rui_index"] || "").split(";")[t] || "").split(":")[4] || ""; return b[c] === "1"; };
  const E = {       /* edits: true, or why not */
    len: a => { reg(a[0]).len = +a[1]; return true; },
    color: a => { reg(a[0]).color = +a[1]; return true; },
    split: a => { const r = reg(a[0]), p = +a[1]; song.regs.push(Object.assign(part(r, p, end(r)), { id: nid++ })); r.len = p - r.start; return true; },
    uniq: a => { reg(a[0]).uq = 1; return true; },
    merge: a => { const x = reg(a[0]), y = reg(a[1]); x.trk = x.trk.map((c, t) => c >= 0 ? c : y.trk[t]); x.len = end(y) - x.start; x.uq = 1; song.regs = song.regs.filter(r => r !== y); return true; },
    del: a => { const r = reg(a[0]); song.regs = song.regs.filter(x => x !== r); if (+a[1]) push(end(r), -r.len); return true; },
    ins: a => { push(+a[0], +a[1]); return true; },
    move: a => { const r = reg(a[0]), to = +a[1]; song.regs = song.regs.filter(x => x !== r);
      if (+a[2]) { const o = at(to); if (o && o.start < to) { song.regs.push(Object.assign(part(o, to, end(o)), { id: nid++ })); o.len = to - o.start; } push(to, r.len); } else cut(to, to + r.len);
      r.start = to; song.regs.push(r); return true; },
    copy: a => { const r = copy(reg(a[0])), to = +a[1]; if (+a[2]) push(to, r.len); else cut(to, to + r.len); r.id = nid++; r.start = to; song.regs.push(r); return true; },
    link: a => { link(+a[0], [[+a[1], +a[2]]]); return true; },
    linkrow: a => { const s = tracks.map((_, t) => [t, +a[1]]).filter(([t, c]) => has(t, c)); if (!s.length) return "NOTHING IN THIS ROW"; link(+a[0], s); return true; },
    out: a => { const r = reg(a[0]); r.trk[+a[1]] = -1; if (r.trk.every(x => x < 0)) song.regs = song.regs.filter(x => x !== r); return true; },
    blank: a => { reg(a[0]).trk[+a[1]] = 9; return true; },
    flat: () => { const a = song.regs, l = Math.max(...a.map(end)), t = Array(8).fill(-1); a.forEach(r => r.trk.forEach((c, i) => { if (c >= 0 && t[i] < 0) t[i] = c; })); song.regs = [{ id: nid++, start: 0, len: l, uq: 1, color: 0, trk: t, off: 0 }]; return true; }
  };
  const V = {       /* the rest */
    play: a => { run = +a[0]; R.setParam(P + "transport", "play"); return true; },
    back: () => { off = 0; return true; },
    loop: a => { song.loop = [+a[0], +a[1]]; song.on = true; return true; },
    loopon: a => { song.on = !!+a[0]; return true; },
    aud: () => true, bakecancel: () => true,
    clear: () => { song = { loop: null, on: false, regs: [] }; hist = []; fut = []; return true; },
    undo: () => { if (!hist.length) return "NOTHING TO UNDO"; fut.push(copy(song)); song = hist.pop(); return true; },
    redo: () => { if (!fut.length) return "NOTHING TO REDO"; hist.push(copy(song)); song = fut.pop(); return true; },
    cat: () => { put("rui_cat", "synth;braids=Braids;dexed=Dexed;dr32=DR32;jv880=JV-880;obxd=OB-Xd;surge=Surge~fx;cloudseed=Cloudseed;crest=Crest;" +
      "ottx=OTTX;tapedelay=Tape Delay~midi;arp=Arp;chord=Chord;notetwist=Note Twist"); return true; },
    inst: a => {
      const tr = tracks[+a[0]], v = +a[1];
      if (v >= 50 && a[2] !== "yes") return ["ask", "Its notes will be cleared"];
      tr.pm = v === 50 ? 2 : v === 60 ? 3 : v === 61 ? 4 : tr.pm > 1 ? 0 : tr.pm;
      tr.route = v < 4 ? 1 : v >= 10 && v < 40 ? 2 : 0; tr.to = v >= 30 && v < 40 ? v - 29 : 0;
      if (v < 4) tr.chan = v + 1; else if (v >= 10 && v < 26) tr.chan = v - 9;
      return true;
    },
    mod: () => true, fxmove: () => true,
    mode: a => { tracks[+a[0]].pm = +a[1]; return true; }
  };
  R._asks = [];
  R._ask = text => {
    R._asks.push(text);
    const [seq, verb, ...a] = text.split(" "), was = copy(song);
    setTimeout(() => {
      const r = (E[verb] || V[verb] || (() => "NOT KNOWN HERE"))(a);
      if (E[verb] && r === true) { hist.push(was); fut = []; }
      if (Array.isArray(r)) answer(seq, 2, r[1]); else answer(seq, r === true ? 0 : 1, r === true ? "" : r);
    }, 60);
  };
  /* the transport: Stop ends the song */
  const raw = R.setParam;
  R.setParam = (k, v) => { raw(k, v); if (/transport$/.test(k) && v === "stop" && run !== null) { run = null; send(); } };
  send();
})();
