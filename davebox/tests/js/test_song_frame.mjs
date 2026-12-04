/* tests/js/test_song_frame.mjs — song mode's look (Josh, 2026-12-02), in real
 * pixels: the real UI drawn into a 1-bit framebuffer through the host's font.
 *   - the hanging rails: on the song screen and in a region's clip editor,
 *     columns 0 and 127 lit, 1 and 126 dark under the header, the header band
 *     edge to edge; the frame drawn 4 columns narrower, dropping only columns
 *     that copy their left neighbour (nothing drawn loses a column);
 *   - none of it in the clip world, or in Session View from the editor;
 *   - the editor's header names the region (U2, S1 LINKED), on every bank;
 *   - the editor's track row says what each track plays in the region;
 *   - Note/Session lit full White in song mode, dim (16) in the clip world.
 * DUMP=<dir> writes each screen as a PNG. */
import { rig, bootSong, step, assert, finish, BACK, NOTE_SESSION } from './_song_rig.mjs';
import HFONT from '../../tools/host_font_5x7.json';
import { writeFileSync } from 'node:fs';

async function main() {
const r = await bootSong();
const { S, tick, chord, frame, stepDown, stepUp } = r;
/* a 1-bit framebuffer and the host's print(), as js_display.c draws it */
let FB = new Uint8Array(128 * 64);
const fbm = { resetFb: () => { FB = new Uint8Array(128 * 64); }, currentFb: () => FB };
globalThis.set_pixel = (x, y, v) => { x |= 0; y |= 0; if (x >= 0 && x < 128 && y >= 0 && y < 64) FB[y * 128 + x] = v ? 1 : 0; };
globalThis.fill_rect = (x, y, w, h, v) => { for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) globalThis.set_pixel(x + i, y + j, v); };
globalThis.clear_screen = () => { FB.fill(0); };
const ink = (rows) => { let mn = 5, mx = -1; for (const b of rows) for (let x = 0; x < 5; x++) if (b & (1 << (4 - x))) { mn = Math.min(mn, x); mx = Math.max(mx, x); } return mx < 0 ? null : { mn, mx }; };
globalThis.print = (x, y, str, col) => {
    let cx = x | 0;
    for (const ch of String(str)) {
        const rows = HFONT[ch] ?? HFONT[ch.toUpperCase()] ?? null, b = rows && ink(rows);
        if (!b) { cx += 6; continue; }
        for (let r = 0; r < 7; r++) for (let i = b.mn; i <= b.mx; i++) if (rows[r] & (1 << (4 - i))) globalThis.set_pixel(cx + i - b.mn, (y | 0) + r, col ? 1 : 0);
        cx += b.mx - b.mn + 2;
    }
};
globalThis.text_width = (str) => { let w = 0; for (const ch of String(str)) { const rows = HFONT[ch] ?? null, b = rows && ink(rows); w += (b ? b.mx - b.mn + 1 : 5) + 1; } return w; };
globalThis.draw_line = (x0, y0, x1, y1, v) => {
    if (y0 === y1) { globalThis.fill_rect(Math.min(x0, x1), y0, Math.abs(x1 - x0) + 1, 1, v); return; }
    if (x0 === x1) { globalThis.fill_rect(x0, Math.min(y0, y1), 1, Math.abs(y1 - y0) + 1, v); return; }
    const n = Math.max(Math.abs(x1 - x0), Math.abs(y1 - y0));
    for (let i = 0; i <= n; i++) globalThis.set_pixel(Math.round(x0 + (x1 - x0) * i / n), Math.round(y0 + (y1 - y0) * i / n), v);
};
const sf = await import('../../ui/ui_song_frame.mjs');
const W = 128, H = 64;
const dump = process.env.DUMP;
const shot = (name) => {
    fbm.resetFb(); S.screenDirty = true; tick();
    const fb = fbm.currentFb().slice();
    if (dump) {
        let t = 'P1\n128 64\n';
        for (let y = 0; y < 64; y++) t += Array.from(fb.slice(y * 128, y * 128 + 128)).join(' ') + '\n';
        writeFileSync(dump + '/' + name + '.pbm', t);
    }
    return fb;
};
const px = (fb, x, y) => fb[y * W + x];
const colInk = (fb, x, y0, y1) => { let n = 0; for (let y = y0; y < y1; y++) n += px(fb, x, y); return n; };

/* the frame without the narrowing: the same calls, drawn as recorded */
const unnarrowed = () => {
    const l = sf.songFrameLast();
    fbm.resetFb();
    for (let k = 0; k < l.calls.length; k += 2) globalThis[l.calls[k]](...l.calls[k + 1]);
    return { fb: fbm.currentFb().slice(), plan: l.plan };
};
const railsOk = (fb, what) => {
    const l = sf.songFrameLast(), top = l.plan.band;
    assert(top >= 5, what + ': no header band found (' + top + ')');
    assert(colInk(fb, 0, top, H) === H - top && colInk(fb, 127, top, H) === H - top, what + ': a rail is broken');
    assert(colInk(fb, 1, top, H) === 0 && colInk(fb, 126, top, H) === 0, what + ': a rail touches the content');
    for (let y = 1; y < top; y++)
        for (const x of [0, 1, 126, 127]) assert(px(fb, x, y), what + ': the header band does not reach the edge at ' + x + ',' + y);
};
/* the narrowed frame is the frame with 4 columns taken out, and only columns
 * equal to the one on their left */
const exact = (fb, what) => {
    const u = unnarrowed();
    const drop = u.plan.drop;
    assert(drop.length === sf.SONG_FRAME_DROP, what + ': dropped ' + drop.length + ' columns');
    for (const c of drop)
        for (let y = 0; y < H; y++) assert(px(u.fb, c, y) === px(u.fb, c - 1, y), what + ': column ' + c + ' was not a copy of ' + (c - 1));
    const keep = [];
    for (let x = 0; x < W; x++) if (!drop.includes(x)) keep.push(x);
    for (let y = u.plan.band; y < H; y++)
        for (let i = 0; i < keep.length; i++)
            assert(px(fb, i + 2, y) === px(u.fb, keep[i], y), what + ': pixel ' + (i + 2) + ',' + y + ' moved wrong');
};

const regions = (l) => {
    rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ';').join('');
};
let rev = 1;
const digest = (lenSteps) => { rig.dsp.song_digest = [rev, lenSteps, 0, 0, 0, 0, 0, 0, 1].join(' ') + '|'; };
const N = -1;
/* S1: Session row 1 on tracks 1-3 · U2: unique, tracks 1-2 */
const SONG = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 1, 3, [N, N, N, N, N, N, N, N]]];
for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
regions([]); digest(0);
S.sessionView = false; tick(2);

step('⭐ the clip world: no rails, Note/Session dim', () => {
    const fb = shot('clip-world');
    assert(!sf.songFrameOn(), 'song mode in the clip world');
    assert(colInk(fb, 0, 9, H) < H - 9 || colInk(fb, 1, 9, H) > 0, 'rails in the clip world');
    tick(2);
    assert(rig.btn.get(NOTE_SESSION) === 16, 'Note/Session ' + rig.btn.get(NOTE_SESSION));
});

chord();
assert(S.songView, 'setup: the song world');
regions(SONG); rev++; digest(96); S.songEditMs = -1e9; tick(8);

step('⭐⭐ the song screen: hanging rails, the frame 4 columns narrower and nothing in it changed', () => {
    const fb = shot('song');
    railsOk(fb, 'song screen');
    exact(fb, 'song screen');
});

step('⭐⭐ the song screen held: the overview, the menu, an empty step: the rails and 4 columns each', () => {
    const short = [];
    const look = (what) => {
        const fb = shot('sweep-' + what);
        const l = sf.songFrameLast();
        if (!l || l.plan.drop.length !== sf.SONG_FRAME_DROP || colInk(fb, 0, 9, H) !== H - 9) short.push(what + ':' + (l ? l.plan.drop.length : 'none'));
    };
    stepDown(0); tick(4); look('song-held'); tick(30); look('song-menu'); stepUp(0); tick(4);
    stepDown(9); tick(4); look('song-empty'); stepUp(9); tick(4);
    assert(!short.length, 'short: ' + short.join(' '));
});

step('⭐ Note/Session full White in song mode', () => {
    tick(2);
    assert(rig.btn.get(NOTE_SESSION) === 120, 'Note/Session ' + rig.btn.get(NOTE_SESSION));
});

step('⭐⭐ Copy in on U2: the screen, the replace question, the row question, a long copied list: the rails and 4 columns each', () => {
    const short = [];
    const look = (what) => {
        const fb = shot('copy-' + what);
        const l = sf.songFrameLast();
        try { railsOk(fb, what); exact(fb, what); } catch (e) { short.push(String(e.message || e)); }
        return l;
    };
    const pad = (t, row) => { r.note(92 - row * 8 + t, 100); r.note(92 - row * 8 + t, 0); tick(2); };
    stepDown(4); tick(4);
    r.cc(NOTE_SESSION, 127); r.cc(NOTE_SESSION, 0); tick(2);
    assert(S.songHeld && S.songHeld.copy, 'setup: Copy in');
    look('start');
    pad(0, 1); look('replace-question');
    r.cc(40 + 3, 127); r.cc(40 + 3, 0); tick(2); look('row-question');
    for (let t = 2; t < 8; t++) pad(t, 1);
    look('copied-list');
    r.cc(NOTE_SESSION, 127); r.cc(NOTE_SESSION, 0); tick(2);
    stepUp(4); tick(8);
    regions(SONG); rev++; digest(96); S.songEditMs = -1e9; tick(8);
    assert(!short.length, short.join(' | '));
});

/* the editor on U2's copy, track 1 */
const HOLD = 30;
const JOG = 3;
stepDown(4); tick(HOLD);
r.cc(JOG, 127); r.cc(JOG, 0); tick();
stepUp(4);
tick(8);
assert(S.songClipEd && !S.songView, 'setup: the editor');

step('⭐⭐ the region editor: the rails, narrowed exactly', () => {
    S.actionPopupLines = []; S.actionPopupEndTick = -1;
    const fb = shot('editor-u2');
    railsOk(fb, 'editor');
    exact(fb, 'editor');
});

const hdrRight = () => { const h = frame().filter((x) => x.fam === 'KitBankHeader').pop(); return h ? h.d.right : null; };
const marks = () => { const h = frame().filter((x) => x.fam === 'Tracks').pop(); return h ? h.d.rows.map((x) => x.clip).join(',') : null; };

step('⭐⭐ the editor on a unique region: the header says U2, on every bank', () => {
    assert(hdrRight() === 'U2', 'header right ' + hdrRight());
    const b = S.activeBank;
    S.activeBank = 12; S.heldStep = -1;
    assert(hdrRight() === 'U2', 'STEP bank header right ' + hdrRight());
    S.activeBank = b; tick();
});

step('⭐⭐ the track row: U under the tracks with a copy in the region, nothing under the rest', () => {
    assert(marks() === 'U,U,,,,,,', 'marks ' + marks());
});

step('⭐ the linked S1 from the song screen: S1 LINKED, its Session letters, the rails over its entry card', () => {
    r.tap(BACK); tick(4);
    assert(S.songView && !S.songClipEd, 'setup: the song screen');
    stepDown(0); tick(HOLD);
    r.cc(JOG, 127); r.cc(JOG, 0); tick();            /* Edit region clips: the linked prompt */
    stepUp(0);
    r.cc(JOG, 127); r.cc(JOG, 0); tick(8);           /* Edit linked clip */
    assert(S.songClipEd && !S.songView, 'setup: the editor on S1');
    assert(hdrRight() === 'S1 LINKED', 'header right ' + hdrRight());
    assert(marks() === 'A,A,A,,,,,', 'marks ' + marks());
    /* the entry card is up: over a dimmed screen, still the rails and 4 columns */
    const card = shot('editor-s1-card');
    assert(S.actionPopupLines.join('|') === 'EDIT S1|T1 LINKED', 'no card: ' + S.actionPopupLines.join('|'));
    railsOk(card, 'editor S1 card');
    assert(sf.songFrameLast().plan.drop.length === sf.SONG_FRAME_DROP, 'with the card: dropped ' + sf.songFrameLast().plan.drop.length);
    S.actionPopupLines = []; S.actionPopupEndTick = -1;
    const fb = shot('editor-s1');
    railsOk(fb, 'editor S1');
    exact(fb, 'editor S1');
});

step('the clip world again: the instrument in the header, the Session letters under the tracks', () => {
    r.tap(BACK); tick(4); chord();
    assert(!S.songView && !S.songClipEd, 'setup: the clip world');
    assert(/^\[/.test(hdrRight() || ''), 'header right ' + hdrRight());
    assert(marks() === 'A,A,A,A,A,A,A,A', 'marks ' + marks());
    const fb = shot('clip-world-after');
    assert(colInk(fb, 1, 9, H) > 0 || colInk(fb, 0, 9, H) < H - 9, 'rails left behind');
    chord(); tick(4);
    stepDown(4); tick(HOLD); r.cc(JOG, 127); r.cc(JOG, 0); tick(); stepUp(4); tick(8);
    assert(S.songClipEd, 'setup: the editor again');
});

step('⭐⭐ every bank in the editor, at rest and with a knob touched, and a held step: the rails and 4 columns each', () => {
    S.actionPopupLines = []; S.actionPopupEndTick = -1;
    const short = [];
    const look = (what) => {
        const fb = shot('sweep-' + what);
        const l = sf.songFrameLast();
        if (!l || l.plan.drop.length !== sf.SONG_FRAME_DROP || colInk(fb, 0, 9, H) !== H - 9) short.push(what + ':' + (l ? l.plan.drop.length : 'none'));
    };
    const b0 = S.activeBank;
    for (let b = 0; b <= 16; b++) {
        if (b === 6) continue;                      /* (retired: no gesture reaches it) */
        S.activeBank = b; tick(2);
        look('bank' + b);
        S.knobTouched = 0; S.knobTouchedAt = S.clockMs; tick();
        look('bank' + b + '-knob');
        S.knobTouched = -1; tick();
    }
    S.activeBank = b0; tick(2);
    r.note(16, 100); tick(30); look('held-step'); r.note(16, 0); tick(4);
    assert(!short.length, 'short: ' + short.join(' '));
});

step('Session View from the editor: no rails', () => {
    r.cc(NOTE_SESSION, 127); r.cc(NOTE_SESSION, 0); tick(4);
    assert(!sf.songFrameOn(), 'song mode in Session View');
});

finish('test_song_frame');
}
main();
