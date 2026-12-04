/* tests/js/test_song_unique.mjs — unique regions through the real dispatch:
 * the region menu (linked: Split here / Insert... / Delete / Make unique;
 * unique, or the transport running: no Make unique), Make unique (every input
 * waiting under MAKING UNIQUE until its answer, refusal or abandon) and Split here with their keys and the
 * mirror kept ahead, Copy / Shift + Copy + a region's step then a step to
 * paste at (at once into an empty stretch; the Overwrite / Extend prompt where
 * it lands on a region), the SONG FULL card, and a track with unique copies
 * converting as any other. */
import { rig, bootSong, step, assert, finish, SHIFT, COPY, JOG, JOG_TURN, BACK } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, song, cc, note, tick, chord, frame, list, stepDown, stepUp, padFor, take, menuTo } = r;

let rev = 1, seq = 1;
const digest = (lenSteps, o) => {
    o = o || {};
    rig.dsp.song_digest = [rev, lenSteps, 0, 0, 0, 0, 0, o.err || 0, seq].join(' ') + '|';
};
const ANSWERED = /^song_(link|link_row|len|clr|ins|rm|unique|split|paste)$/;
const refuse = [], waiting = [];
let defer = false;
const answer = () => { const err = waiting.shift(); seq++; digest(96, { err }); };
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (!ANSWERED.test(k)) return;
        waiting.push(refuse.length ? refuse.shift() : 0);
        if (!defer) answer();
    };
}
const regions = (l) => {
    rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ';').join('');
};
const N = -1;
const settle = () => { S.songEditMs = -1e9; tick(8); };
/* S1: Session row 1 on tracks 1-3, bars 1-2 · S2: row 2 on tracks 1-2, bars 5-6 */
const TWO = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]];
const reset = (l) => { S.songZoom = 16; S.songPage = 0; regions(l || TWO); rev++; digest(96); settle(); take(); S.actionPopupLines = []; };
const HOLD = 30;
/* A hold that opens the region menu lands on its first row, Edit region
 * clip (test_song_clip_edit); these tests drive the rows below it, so the
 * hold steps once past it. */
const tickHold = () => { const was = !!(S.songHeld && S.songHeld.menu); tick(HOLD);
    const h = S.songHeld; if (!was && h && h.menu && h.menu.sel === 0 && !h.b) cc(JOG_TURN, 1); };   /* (no tick: the polls keep their phase) */
const jog = (n) => { for (let i = 0; i < Math.abs(n); i++) cc(JOG_TURN, n > 0 ? 1 : 127); tick(); };
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
const headerText = () => { const h = frame().filter((x) => x.fam === 'KitHeader').pop(); return h ? h.d.text : null; };
const hints = () => { const h = frame().filter((x) => x.fam === 'KitHintRow').pop(); return h ? JSON.stringify(h.d.hints) : null; };
const labels = () => { const l = list(); return l ? l.rows.map((x) => x.label + (x.value ? '=' + x.value : '')).join(',') : null; };
const keys = () => take().map(([k, v]) => k + '=' + v);
const srText = () => S.song.sr.map((w) => w.start + '+' + w.len + (w.flags & 1 ? 'u' : '')).join(' ');
const popup = () => S.actionPopupLines.join('|');
const PAD_MODE_DRUM_T = 1, PAD_MODE_AUDIO_T = 3;

for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
regions([]); digest(0);
S.sessionView = false; tick(2);
chord();
assert(S.songView, 'setup: the song world');
reset();

step('⭐⭐ a linked region\'s menu: Edit region clips, Split here, Insert..., Merge next, Delete, Make unique, Color (05b)', () => {
    stepDown(1); tick(HOLD);
    assert(headerText() === 'S1  BARS 1-2  LINKED', 'header ' + headerText());
    assert(labels() === 'Edit region clips,Split here,Insert...,Merge next,Delete,Make unique,Color=Default', 'rows ' + labels());
    const L = list();          /* (one read: each draws a frame, which ticks) */
    assert(L.sel === 0, 'Edit region clips is not the first row');
    /* the row marks: Edit region clips opens the editor (a chevron); no other row does */
    assert(L.rows.map((r) => !!r.chevron).join() === 'true,false,false,false,false,false,false',
           'chevrons ' + JSON.stringify(L.rows));
    assert(hints() === JSON.stringify([['STEP', 'LENGTH']]), 'hints ' + hints());
    stepUp(1);
    assert(!keys().length, 'the menu wrote');
});

step('⭐⭐ Make unique: song_unique for the region, the mirror says U1 at once', () => {
    stepDown(1); tickHold();
    menuTo('unique'); click(); stepUp(1);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_unique=0']), 'keys');
    assert(srText() === '0+32u 64+32', 'mirror ' + srText());
    assert(S.song.sr[0].slot.every((x) => x === -1), 'the mirror still shows links');
    tick(8);
    assert(popup() === 'MADE UNIQUE|U1', popup());
});

/* Josh, 2026-11-30: Make unique only with the transport stopped, and while
 * it runs every input waits under MAKING UNIQUE, gone at its answer, its
 * refusal or when the wait for it gives up. */
const PLAY = 85, KNOB1 = 71, DELETE_B = 119;
step('⭐⭐ while the transport runs, no Make unique in the menu; up when it starts, it goes', () => {
    reset();
    S.playing = true; tick();
    stepDown(1); tickHold();
    assert(labels() === 'Edit region clips,Split here,Insert...,Delete,Color=Default', 'playing: rows ' + labels());
    jog(6); click();                                /* (the last row: Color, its edit) */
    click(); stepUp(1);
    assert(!keys().some((k) => /^song_unique/.test(k)), 'playing: made unique');
    S.playing = false; tick();
    reset();
    stepDown(1); tickHold();
    menuTo('unique');
    assert(labels() === 'Edit region clips,Split here,Insert...,Merge next,Delete,Make unique,Color=Default' && list().sel === 5, 'setup: on Make unique');
    S.playing = true; tick();
    assert(labels() === 'Edit region clips,Split here,Insert...,Delete,Color=Default', 'the row outlived the start: ' + labels());
    assert(song.songRegionMenuRows().sel === -1, 'a row selected in place of Make unique');   /* (no frame: the polls keep their phase) */
    click(); click(); stepUp(1);
    assert(!S.songDlg, 'the click acted on another row');
    assert(!keys().some((k) => /^song_unique/.test(k)), 'made unique once it started');
    S.playing = false; tick();
    reset();
});

const startUnique = () => {
    defer = true;
    stepDown(1); tickHold(); menuTo('unique'); click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_unique=0']), 'setup: Make unique sent');
    tick(8);
};
step('⭐⭐ while it runs: MAKING UNIQUE the whole time, and every input waits — then it is over and they go again', () => {
    reset();
    startUnique();
    for (let i = 0; i < 5; i++) { assert(popup() === 'MAKING UNIQUE', 'not MAKING UNIQUE while it runs: ' + popup()); tick(20); }
    stepUp(1);                                      /* (a release of what was held goes through) */
    const before = srText();
    stepDown(8); stepUp(8);
    note(68, 100); note(68, 0);
    cc(PLAY, 127); cc(PLAY, 0);
    cc(KNOB1, 1); cc(JOG_TURN, 1);
    click();
    cc(DELETE_B, 127); stepDown(2); stepUp(2); cc(DELETE_B, 0);
    cc(COPY, 127); cc(COPY, 0);
    tick(4);
    assert(!keys().length, 'an input while it ran wrote: ' + JSON.stringify(take()));
    assert(srText() === before && !S.songHeld && !S.playing, 'an input while it ran changed something: ' + srText());
    assert(popup() === 'MAKING UNIQUE', popup());
    defer = false; answer(); tick(8);
    assert(popup() === 'MADE UNIQUE|U1', 'finished: ' + popup());
    tick(60);
    assert(popup() !== 'MAKING UNIQUE', 'the card came back');
    stepDown(0);
    assert(S.songHeld && S.songHeld.btn === 0, 'input after it: a step press is not taken');
    stepUp(0);
    reset();
});

step('⭐⭐ a refused Make unique: the card goes, the reason said, input back', () => {
    reset();
    refuse.push(18);
    startUnique();
    assert(popup() === 'MAKING UNIQUE', popup());
    defer = false; answer(); tick(8);
    assert(popup() === 'CAN NOT MAKE UNIQUE|TRANSPORT RUNNING', 'refused: ' + popup());
    stepUp(1);
    settle();
    assert(srText() === '0+32 64+32', 'the refused Make unique stayed on screen: ' + srText());
    stepDown(0); stepDown(2);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'input after the refusal does nothing');
    stepUp(2); stepUp(0);
    reset();
});

step('⭐⭐ an abandoned Make unique (never answered): the card goes, said, input back', () => {
    reset();
    startUnique();
    stepUp(1);
    tick(400);                                      /* (well past the wait for an answer) */
    assert(!song.songJobLocked(), 'still locked after the wait gave up');
    assert(popup() === 'CAN NOT MAKE UNIQUE|NO ANSWER' || popup() === '', 'abandoned: ' + popup());
    waiting.length = 0; defer = false;
    settle();
    stepDown(0); stepDown(2);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'input after it was abandoned does nothing');
    stepUp(2); stepUp(0);
    reset();
});

step('⭐⭐ a unique region\'s menu: no Make unique (05c), the jog stops at Color', () => {
    reset([[1, 0, 32, 1, 7, [N, N, N, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]]);
    stepDown(0); tickHold();
    assert(headerText() === 'U1  BARS 1-2  UNIQUE', 'header ' + headerText());
    assert(labels() === 'Edit region clips,Split here,Insert...,Merge next,Delete,Color=Default', 'rows ' + labels());
    jog(7);
    assert(list().sel === 5, 'past Color: ' + list().sel);
    stepUp(0);
    reset();
});

step('⭐⭐ a unique region\'s menu names Copy in under the Note/Session ≡ and a pad\'s take-out; a linked one STEP LENGTH; no CLICK DO', () => {
    reset([[1, 0, 32, 1, 7, [N, N, N, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]]);
    stepDown(0); tickHold();
    assert(hints() === JSON.stringify([['\u2261', 'COPY IN'], ['PAD', 'TAKE OUT']]), 'unique hints ' + hints());
    const row = frame().filter((x) => x.fam === 'KitHintRow').pop();
    assert(row && row.d.hints.length === 2, 'not drawn');
    stepUp(0);
    stepDown(4); tickHold();
    assert(hints() === JSON.stringify([['STEP', 'LENGTH']]), 'linked hints ' + hints());
    stepUp(0 + 4);
    reset();
});

step('⭐⭐ Split here: song_split at the held step; a linked region\'s halves both linked in the mirror, a unique one\'s both unique', () => {
    stepDown(1); tickHold(); click(); stepUp(1);    /* bar 2 */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_split=16']), 'keys');
    assert(srText() === '0+16 16+16 64+32', 'mirror ' + srText());
    assert(JSON.stringify(S.song.sr[1].slot) === JSON.stringify(S.song.sr[0].slot), 'the second half does not link the same clips: ' + JSON.stringify(S.song.sr[1].slot));
    assert(popup() === 'SPLIT|BAR 2', popup());
    reset([[1, 0, 32, 1, 7, [N, N, N, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]]);
    stepDown(1); tickHold(); click(); stepUp(1);
    assert(srText() === '0+16u 16+16u 64+32', 'a unique region split: ' + srText());
    reset();
});

step('⭐ Split here at the 1/4 zoom: on the beat held', () => {
    S.songZoom = 4; tick();
    stepDown(5); tickHold(); click(); stepUp(5);    /* beat 6: bar 2.2 */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_split=20']), 'keys');
    reset();
});

step('⭐ Split here at the region\'s start: nothing, and a card says so', () => {
    stepDown(0); tickHold(); click(); stepUp(0);
    assert(!keys().length && srText() === '0+32 64+32', 'split at its start: ' + srText());
    assert(popup() === 'CAN NOT SPLIT|AT THE START', popup());
    reset();
});

step('⭐⭐ Copy + a region\'s step, then a step in an empty stretch: pasted at once, there', () => {
    cc(COPY, 127);
    stepDown(1); stepUp(1);
    assert(popup() === 'COPIED|S1', popup());
    stepDown(8); stepUp(8);                         /* bar 9: [128,160) is empty */
    cc(COPY, 0); tick();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_paste=0 128 0 0']), 'keys');
    assert(popup() === 'PASTED|S1', popup());
    assert(!S.copySrc, 'the source outlived Copy');
    reset();
});

step('⭐⭐ a paste that would land on a region: the prompt (08), Extend the default; Back cancels', () => {
    cc(COPY, 127);
    stepDown(0); stepUp(0);
    stepDown(5); stepUp(5);                         /* bar 6: inside S2 */
    assert(S.songDlg && S.songDlg.kind === 'paste', 'no prompt');
    cc(COPY, 0); tick();                            /* Copy let go under it: the prompt stays */
    assert(S.songDlg && !S.copyHeld, 'Copy stuck, or the prompt went');
    assert(headerText() === 'PASTE S1 AT BAR 6', 'header ' + headerText());
    assert(labels() === 'Overwrite,Extend=RIPPLE', 'rows ' + labels());
    assert(list().sel === 1, 'Extend is not the default');
    assert(hints() === JSON.stringify([['CLICK', 'OK'], ['BACK', 'CANCEL']]), 'hints ' + hints());
    cc(BACK, 127); cc(BACK, 0); tick();
    assert(!S.songDlg && !keys().length, 'Back pasted');
});

step('⭐⭐ Extend: song_paste mode 1; Overwrite: mode 0', () => {
    cc(COPY, 127);
    stepDown(0); stepUp(0); stepDown(5); stepUp(5);
    cc(COPY, 0); tick();
    click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_paste=0 80 1 0']), 'Extend keys');
    reset();
    cc(COPY, 127);
    stepDown(0); stepUp(0); stepDown(3); stepUp(3);  /* bar 4: [48,80) runs into S2 */
    assert(S.songDlg && S.songDlg.kind === 'paste', 'running into a region did not ask');
    cc(COPY, 0); tick();
    jog(-1); click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_paste=0 48 0 0']), 'Overwrite keys');
    reset();
});

step('⭐ Extend before the source, Copy still held: the source is followed to where it moved', () => {
    cc(COPY, 127);
    stepDown(4); stepUp(4);                         /* S2, bar 5 */
    stepDown(1); stepUp(1);                         /* bar 2: inside S1, so the prompt */
    click();                                        /* Extend */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_paste=64 16 1 0']), 'keys');
    assert(S.copySrc && S.copySrc.start === 96, 'the source was not followed: ' + JSON.stringify(S.copySrc));
    cc(COPY, 0); tick();
    reset();
});

step('⭐⭐ a paste tapped while an edit is unanswered: not taken blind, a card says so', () => {
    defer = true;
    cc(COPY, 127);
    stepDown(0); stepUp(0);
    stepDown(8); stepUp(8);                         /* the first paste: unanswered */
    tick(2);
    stepDown(12); stepUp(12);                       /* the second, before the answer */
    assert(popup() === 'NOT PASTED|TAP AGAIN', popup());
    defer = false; while (waiting.length) answer();
    tick(8);
    const k = keys().filter((x) => /^song_paste/.test(x));
    assert(JSON.stringify(k) === JSON.stringify(['song_paste=0 128 0 0']), 'keys ' + JSON.stringify(k));
    cc(COPY, 0); tick();
    reset();
});

step('⭐ a paste that cuts into its own source ends the copy (the source is not what was copied)', () => {
    cc(COPY, 127);
    stepDown(0); stepUp(0);                         /* S1 [0,32) */
    stepDown(1); stepUp(1);                         /* bar 2: inside itself, so the prompt */
    jog(-1); click();                               /* Overwrite */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_paste=0 16 0 0']), 'keys');
    assert(!S.copySrc, 'an Overwrite over its source kept the copy: ' + JSON.stringify(S.copySrc));
    stepDown(0); stepUp(0);                         /* a new source */
    stepDown(1); stepUp(1); click();                /* Extend inside it */
    assert(!S.copySrc, 'an Extend inside its source kept the copy ' + JSON.stringify([S.copySrc, S.songDlg, S.actionPopupLines, keys()]));
    cc(COPY, 0); tick();
    reset();
});

step('⭐ a refusal says why: no row for a copy, too many notes', () => {
    reset();
    refuse.push(11);
    stepDown(5); tickHold(); menuTo('unique'); click(); stepUp(5);
    tick(6);
    assert(popup() === 'CAN NOT MAKE UNIQUE|NO ROOM FOR A COPY', popup());
    reset();
    refuse.push(5);
    stepDown(5); tickHold(); menuTo('unique'); click(); stepUp(5);
    tick(6);
    assert(popup() === 'CAN NOT MAKE UNIQUE|TOO MANY NOTES', popup());
    reset();
});

step('⭐⭐ Shift + Copy: a cut — the source goes on the paste (gap left), the paste is the source after', () => {
    cc(COPY, 127);
    cc(SHIFT, 127); stepDown(0); stepUp(0); cc(SHIFT, 0);
    assert(popup() === 'CUT|S1', popup());
    stepDown(8); stepUp(8);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_paste=0 128 0 1']), 'keys');
    assert(S.copySrc && S.copySrc.kind === 'song_region' && S.copySrc.start === 128, 'the paste is not the source: ' + JSON.stringify(S.copySrc));
    cc(COPY, 0); tick();
    reset();
});

step('⭐ a cut onto its own place does nothing; Copy + an empty step says so', () => {
    cc(COPY, 127);
    cc(SHIFT, 127); stepDown(1); stepUp(1); cc(SHIFT, 0);
    stepDown(0); stepUp(0);
    assert(!keys().length && !S.songDlg, 'a cut onto itself wrote');
    cc(COPY, 0); tick();
    cc(COPY, 127);
    stepDown(3); stepUp(3);
    assert(popup() === 'COPY|NO REGION HERE' && !S.copySrc, popup());
    cc(COPY, 0); tick();
    reset();
});

step('⭐⭐ 62 unique regions: the SONG FULL card (12), and the mirror read again', () => {
    refuse.push(10);
    stepDown(1); tickHold(); menuTo('unique'); click(); stepUp(1);
    tick(6);
    assert(popup() === 'SONG FULL|62 UNIQUE REGIONS|MERGE OR DELETE ONE', popup());
    settle();
    assert(srText() === '0+32 64+32', 'the refused Make unique stayed on screen: ' + srText());
    reset();
});

step('⭐ a unique region takes no Session clip once made (Josh, 2026-12-02): a clip tapped under its held step sends nothing', () => {
    reset([[1, 0, 32, 1, 7, [N, N, N, N, N, N, N, N]]]);
    stepDown(0); note(padFor(4, 1), 100); note(padFor(4, 1), 0); stepUp(0);
    tick(24);
    const k = keys();
    assert(!k.some((x) => /^song_link=/.test(x)), JSON.stringify(k));
    reset();
});

step('⭐⭐ a track with unique copies converts like any other: the convert key goes out, no card', () => {
    regions([[1, 0, 32, 1, 0x06, [N, N, N, N, N, N, N, N]]]);
    S.actionPopupLines = [];
    S.pendingTrackConvert = { t: 2, toDrum: true };
    tick(2);
    let w = rig.writes.filter(([k]) => /convert_to/.test(k));
    assert(w.length === 1 && w[0][0] === 't2_convert_to_drum' && !/CAN NOT/.test(popup()), JSON.stringify(w) + ' ' + popup());
    S.pendingConductConvert = 1;
    tick(2);
    w = rig.writes.filter(([k]) => /convert_to_conduct/.test(k));
    assert(w.length === 1 && w[0][0] === 't1_convert_to_conduct', 'the Conductor conversion did not go out: ' + JSON.stringify(w));
});

step('⭐⭐ a conversion waits for the memory a long clip needs (prep, ready), and a refusal is a card with the track left as it was', () => {
    rig.writes.length = 0;
    rig.dsp.t3_convert_ready = '0';
    S.trackPadMode[3] = 0;
    S.pendingTrackConvert = { t: 3, toDrum: true };
    tick(2);
    let w = rig.writes.filter(([k]) => /^t3_convert/.test(k)).map(([k, v]) => k + '=' + v);
    assert(JSON.stringify(w) === JSON.stringify(['t3_convert_prep=drum']), 'asked once, not converted: ' + JSON.stringify(w));
    assert(S.pendingTrackConvert && S.trackPadMode[3] === 0, 'the conversion did not wait');
    rig.dsp.t3_convert_ready = '1';
    tick(2);
    w = rig.writes.filter(([k]) => /^t3_convert/.test(k)).map(([k, v]) => k + '=' + v);
    assert(w.indexOf('t3_convert_to_drum=1') >= 0 && !S.pendingTrackConvert, 'ready: not converted ' + JSON.stringify(w));
    rig.writes.length = 0;
    rig.dsp.t3_convert_ready = '-1';
    S.actionPopupLines = [];
    S.trackPadMode[3] = 1;
    S.pendingTrackConvert = { t: 3, toDrum: false };
    tick(2);
    w = rig.writes.filter(([k]) => /^t3_convert_to/.test(k));
    assert(!w.length && !S.pendingTrackConvert && S.trackPadMode[3] === 1, 'a refused conversion went out or changed the track');
    assert(popup() === 'CAN NOT CONVERT|NOT ENOUGH MEMORY', popup());
    /* memory that never comes (the ring never refilled): after the wait, the same card */
    rig.writes.length = 0;
    rig.dsp.t3_convert_ready = '0';
    S.actionPopupLines = [];
    S.pendingTrackConvert = { t: 3, toDrum: true };
    tick(2);
    assert(S.pendingTrackConvert && S.convWait[3], 'setup: waiting');
    S.convWait[3].ms -= 9000;
    tick(2);
    w = rig.writes.filter(([k]) => /^t3_convert_to/.test(k));
    assert(!w.length && !S.pendingTrackConvert && popup() === 'CAN NOT CONVERT|NOT ENOUGH MEMORY', 'a wait that never ends: ' + popup());
    delete rig.dsp.t3_convert_ready;
});

step('⭐⭐ conversion waits: one per track with its own timeout, given back when abandoned; never playing; a spread one waited for; the undo only when the engine took it', () => {
    const writes = (re) => rig.writes.filter(([k]) => re.test(k)).map(([k, v]) => k + '=' + v);
    /* two tracks waiting at once: each asked once, not every tick */
    rig.writes.length = 0;
    S.actionPopupLines = [];
    rig.dsp.t3_convert_ready = '0';
    rig.dsp.t4_convert_ready = '0';
    S.trackPadMode[3] = 0; S.trackPadMode[4] = 0;
    S.pendingTrackConvert = { t: 3, toDrum: true };
    S.pendingConductConvert = 4;
    tick(6);
    assert(writes(/^t3_convert_prep/).length === 1 && writes(/^t4_convert_prep/).length === 1,
           'two waits asked again and again: ' + JSON.stringify(writes(/convert_prep/)));
    /* each its own timeout: track 3's ends, track 4's goes on */
    S.convWait[3].ms -= 9000;
    tick(2);
    assert(!S.pendingTrackConvert && writes(/^t3_convert_cancel/).length === 1 && popup() === 'CAN NOT CONVERT|NOT ENOUGH MEMORY',
           'a timed-out wait did not give back its memory: ' + JSON.stringify(writes(/^t3_/)) + ' ' + popup());
    assert(S.pendingConductConvert === 4 && S.convWait[4] && !writes(/^t4_convert_cancel/).length, 'the other wait ended with it');
    /* Play pressed while it waits: refused, said, given back */
    S.actionPopupLines = [];
    S.playing = true;
    tick(2);
    S.playing = false;
    assert(S.pendingConductConvert === null && writes(/^t4_convert_cancel/).length === 1 && !writes(/^t4_convert_to/).length
           && popup() === 'CAN NOT CONVERT|STOP PLAYBACK', 'converted (or kept waiting) while playing: ' + popup());
    /* the engine refuses it playing: the same card */
    S.actionPopupLines = [];
    rig.dsp.t4_convert_ready = '-2';
    S.pendingConductConvert = 4;
    tick(2);
    assert(S.pendingConductConvert === null && popup() === 'CAN NOT CONVERT|STOP PLAYBACK' && S.trackPadMode[4] === 0, 'a -2: ' + popup());
    /* a request replaced by another: the first wait given back */
    rig.writes.length = 0;
    rig.dsp.t3_convert_ready = '0';
    rig.dsp.t4_convert_ready = '0';
    S.pendingTrackConvert = { t: 3, toDrum: true };
    tick(2);
    S.pendingTrackConvert = { t: 4, toDrum: true };
    tick(2);
    assert(writes(/^t3_convert_cancel/).length === 1 && !S.convWait[3], 'an abandoned wait kept its memory');
    S.pendingTrackConvert = null; tick(2);
    /* many notes: the engine converts a clip a block (2); the screen waits for it */
    rig.writes.length = 0;
    rig.dsp.t5_convert_ready = '1';
    S.trackPadMode[5] = 0;
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => { base(k, v); if (k === 't5_convert_to_drum') rig.dsp.t5_convert_ready = '2'; };
    S.pendingTrackConvert = { t: 5, toDrum: true };
    tick(4);
    assert(S.pendingTrackConvert && S.trackPadMode[5] === 0 && writes(/^t5_convert_to_drum/).length === 1,
           'a running conversion was not waited for: ' + JSON.stringify(writes(/^t5_/)));
    S.convWait[5].ms -= 9000;                        /* running: no timeout, it finishes on its own */
    tick(2);
    assert(S.pendingTrackConvert && !writes(/^t5_convert_cancel/).length, 'a running conversion given up on a timeout');
    rig.dsp.t5_convert_ready = '1';
    rig.dsp.t5_pad_mode = '1';                       /* (the engine done: a drum track) */
    tick(2);
    globalThis.host_module_set_param = base;
    assert(!S.pendingTrackConvert && S.trackPadMode[5] === PAD_MODE_DRUM_T, 'done: the screen did not take it');
    delete rig.dsp.t3_convert_ready; delete rig.dsp.t4_convert_ready; delete rig.dsp.t5_convert_ready; delete rig.dsp.t5_pad_mode;
    /* "u" leaving Audio: armed only when the engine took the step */
    for (const took of ['0', '1']) {
        rig.dsp.t6_convert_undo = took;
        S.trackPadMode[6] = PAD_MODE_AUDIO_T;
        S.undoAvailable = true; S.undoJsPatch = { kind: 'older' };
        S.pendingTrackConvert = { t: 6, toDrum: false };
        tick(2);
        if (took === '1') assert(S.undoJsPatch && S.undoJsPatch.kind === 'leave' && S.undoAvailable, 'the step taken: not armed');
        else assert(!S.undoJsPatch && !S.undoAvailable, 'no step taken: Undo still offered ' + JSON.stringify(S.undoJsPatch));
    }
    delete rig.dsp.t6_convert_undo;
});

step('⭐⭐ a press it took goes with its release: held through the end, let go after, nothing happens', () => {
    reset();
    startUnique();
    stepUp(1);
    /* pressed while it runs, held past its end */
    stepDown(8); note(68, 100); cc(DELETE_B, 127); cc(COPY, 127); cc(SHIFT, 127); cc(JOG, 127);
    defer = false; answer(); tick(8);
    assert(popup() === 'MADE UNIQUE|U1', 'setup: finished ' + popup());
    S.actionPopupLines = [];
    const sr0 = srText();
    stepUp(8); note(68, 0); cc(DELETE_B, 0); cc(COPY, 0); cc(SHIFT, 0); cc(JOG, 0);
    tick(8);
    assert(!keys().length, 'a release of a press it took wrote: ' + JSON.stringify(take()));
    assert(srText() === sr0 && !S.songHeld && !S.songDlg && !S.copySrc && !S.shiftHeld, 'a release of a press it took did something: ' + srText());
    assert(popup() === '', 'a release of a press it took said something: ' + popup());
    reset();
});

finish('test_song_unique');
}
main();
