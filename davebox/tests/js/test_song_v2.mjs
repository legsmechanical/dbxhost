/* tests/js/test_song_v2.mjs — Song mode v2 through the real dispatch: the two
 * worlds and their two views, placing clips and scenes from held steps, the
 * region gestures (select, settings on K1-K3, move, delete, Shift + tap opens),
 * copy, clear and remove bars, the song loop, paging and zoom, the
 * back-to-song chord, and the step shortcuts on Shift + Vol. */
import { rig, bootSong, step, assert, finish, NOTE_SESSION, SHIFT, COPY, DELETE, LEFT, RIGHT, LOOP, JOG_TURN } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, note, tick, tap, chord, frame, header, prompt, stepDown, stepUp, padFor, sideFor, take } = r;
const PLAY = 85;
const vol = (on) => note(8, on ? 127 : 0);
const digest = (rev, lenSteps) => { rig.dsp.song_digest = rev + ' ' + lenSteps + ' 0 0 0 0 0 0 ' + rev + '|' + new Array(16).fill(1).join('.'); };
const regions = (t, list) => { rig.dsp['song_rg_' + t] = list.length + '|' + list.map((x) => x.join(':') + ';').join(''); };
for (let t = 0; t < 8; t++) regions(t, []);
digest(1, 0);
rig.dsp.song_pos = '0 0 0';
const settle = () => { S.songEditMs = -1e9; tick(8); };
/* rows 0-2 hold a clip on every track; row 3 is empty */
for (let t = 0; t < 8; t++) for (let r = 0; r < 3; r++) S.clipNonEmpty[t][r] = true;
tick(2);

step('⭐⭐ Shift + Note/Session: into the song world, on Song Overview; empty says how to begin', () => {
    chord();
    assert(S.songView && !S.songTrack && S.sessionView, 'flags ' + [S.songView, S.songTrack, S.sessionView]);
    const p = prompt();
    assert(p && p.title === 'SONG' && p.lines[1] === 'HOLD A STEP + SCENE', JSON.stringify(p));
});

step('⭐⭐ Note/Session flips Song Overview <-> Song Track View, inside the song world', () => {
    tap(NOTE_SESSION);
    assert(S.songView && S.songTrack && !S.sessionView, 'flags ' + [S.songView, S.songTrack, S.sessionView]);
    assert(header() === 'SONG  TRACK 1 | EMPTY', 'header ' + header());
    tap(NOTE_SESSION);
    assert(S.songView && !S.songTrack && S.sessionView, 'back to the overview');
});

step('⭐⭐ Shift + Note/Session leaves to the clip view it came from, and comes back to the song view it left', () => {
    tap(NOTE_SESSION);                               /* Song Track View */
    chord();
    assert(!S.songView && S.sessionView, 'the clip world was Session: ' + [S.songView, S.sessionView]);
    chord();
    assert(S.songView && S.songTrack && !S.sessionView, 'the song world did not remember Song Track View');
    tap(NOTE_SESSION);                               /* Overview, for the next steps */
});

step('⭐ Overview: hold a step + a side button places that scene at its bar', () => {
    take();
    stepDown(2); cc(sideFor(0), 127); cc(sideFor(0), 0); stepUp(2);
    const w = take();
    assert(w.some(([k, v]) => k === 'song_scene' && v === '0 32 0'), JSON.stringify(w));
});

step('⭐ Overview: hold two steps + a pad places that clip over both bars', () => {
    stepDown(4); stepDown(5);
    note(padFor(3, 1), 100); note(padFor(3, 1), 0);
    stepUp(5); stepUp(4);
    const w = take();
    assert(w.some(([k, v]) => k === 'song_put' && v === '3 1 64 32 1'), JSON.stringify(w));
});

step('Overview: a pad alone picks the track', () => {
    note(padFor(5, 0), 100); note(padFor(5, 0), 0); tick();
    assert(S.activeTrack === 5, 'track ' + S.activeTrack);
    note(padFor(0, 0), 100); note(padFor(0, 0), 0); tick();
});

/* a song on track 0: R1 bars 1-2 looping, R2 bars 5-8 playing once */
regions(0, [[0, 32, 0, 1, 0], [64, 64, 16, 0, 1]]);
digest(2, 128);
settle();

step('⭐ the mirror reads the regions', () => {
    assert(S.song.rg[0].length === 2 && S.song.rg[0][1].off === 16 && !S.song.rg[0][1].loop, JSON.stringify(S.song.rg[0]));
    assert(S.song.len === 128, 'len ' + S.song.len);
});

step('⭐ Song Track View: a region starts bright, continues dim, gaps dark', () => {
    tap(NOTE_SESSION);
    const song = r.song;
    const tc = song.songStepColor;
    assert(tc(0) !== tc(1) && tc(1) !== 0 && tc(2) === 0 && tc(4) !== 0, [tc(0), tc(1), tc(2), tc(4)].join(','));
});

step('⭐ a tap selects the region; the screen describes it', () => {
    stepDown(5); stepUp(5);
    assert(S.songSel[0] === 1, 'sel ' + S.songSel[0]);
    assert(S.songCursor === 5, 'cursor ' + S.songCursor);
});

step('⭐⭐ holding a region step: K1 loop, K2 length, K3 start, jog moves', () => {
    take();
    stepDown(4);
    const h = frame().filter((x) => x.fam === 'KitHeaderParamPages').pop();
    assert(h && /^R2/.test(h.d.left), 'the region panel is not up: ' + JSON.stringify(h && h.d));
    for (let i = 0; i < 4; i++) cc(71, 1);
    for (let i = 0; i < 4; i++) cc(72, 1);
    for (let i = 0; i < 4; i++) cc(73, 1);
    cc(JOG_TURN, 1);
    stepUp(4);
    const w = take();
    assert(w.some(([k, v]) => k === 'song_rgloop' && v === '0 1 1'), 'loop ' + JSON.stringify(w));
    assert(w.some(([k, v]) => k === 'song_rglen' && v === '0 1 80'), 'len ' + JSON.stringify(w));
    assert(w.some(([k, v]) => k === 'song_rgoff' && v === '0 1 32'), 'off ' + JSON.stringify(w));
    assert(w.some(([k, v]) => k === 'song_rgmv' && v === '0 1 80'), 'move ' + JSON.stringify(w));
    assert(S.songSel[0] === 1, 'a used hold changed the selection');
});
settle();

step('⭐ Track View: hold a step + a side button places this track\'s clip of that row', () => {
    stepDown(10); cc(sideFor(2), 127); cc(sideFor(2), 0); stepUp(10);
    const w = take();
    assert(w.some(([k, v]) => k === 'song_put' && v === '0 2 160 0 1'), JSON.stringify(w));
});

step('⭐ Track View: Delete + a step deletes the region under it', () => {
    cc(DELETE, 127); stepDown(0); stepUp(0); cc(DELETE, 0); tick();
    const w = take();
    assert(w.some(([k, v]) => k === 'song_rgdel' && v === '0 0'), JSON.stringify(w));
});
settle();

step('⭐ Overview: Delete + a range clears those bars on every track; with Shift it removes them', () => {
    tap(NOTE_SESSION);
    cc(DELETE, 127); stepDown(1); stepDown(3); stepUp(3); stepUp(1); cc(DELETE, 0); tick();
    let w = take();
    assert(w.some(([k, v]) => k === 'song_clr' && v === '-1 16 64'), JSON.stringify(w));
    cc(SHIFT, 127); cc(DELETE, 127); stepDown(1); stepUp(1); cc(DELETE, 0); cc(SHIFT, 0); tick();
    w = take();
    assert(w.some(([k, v]) => k === 'song_rm' && v === '-1 16 16'), JSON.stringify(w));
});

step('⭐ Copy a range, then tap where it goes; Shift on that tap inserts', () => {
    cc(COPY, 127); stepDown(0); stepDown(1); stepUp(1); stepUp(0); stepDown(8); stepUp(8); cc(COPY, 0); tick();
    let w = take();
    assert(w.some(([k, v]) => k === 'song_copy' && v === '-1 0 32 128 0'), JSON.stringify(w));
    S.copySrc = null;
    cc(COPY, 127); stepDown(0); stepUp(0); cc(SHIFT, 127); stepDown(12); stepUp(12); cc(SHIFT, 0); cc(COPY, 0); tick();
    w = take();
    assert(w.some(([k, v]) => k === 'song_copy' && v === '-1 0 16 192 1'), JSON.stringify(w));
    S.copySrc = null;
});

step('⭐ Loop + two steps sets the song loop, in steps', () => {
    cc(LOOP, 127); stepDown(2); stepUp(2); stepDown(5); stepUp(5); cc(LOOP, 0); tick();
    const w = take();
    assert(w.some(([k, v]) => k === 'song_loop' && v === '32 96'), JSON.stringify(w));
});

step('⭐ < > page; Shift + < > zooms (bars per step) and keeps the place', () => {
    tap(RIGHT);
    assert(S.songPage === 1 && r.song.songStepBar(0) === 16, 'page ' + S.songPage);
    cc(SHIFT, 127); tap(LEFT); cc(SHIFT, 0); tick();
    assert(S.songZoom === 2 && r.song.songStepBar(0) === 0 && r.song.songStepBar(1) === 2, 'zoom ' + S.songZoom + ' page ' + S.songPage);
    cc(SHIFT, 127); tap(RIGHT); cc(SHIFT, 0); tick();
    assert(S.songZoom === 1, 'zoom back ' + S.songZoom);
    S.songPage = 0;
});

step('⭐⭐ Play plays the song from the step last tapped', () => {
    stepDown(6); stepUp(6);
    rig.writes.length = 0;
    tap(PLAY);
    assert(rig.writes.some(([k, v]) => k === 'song_play' && v === '96'), JSON.stringify(rig.writes));
});

step('⭐⭐ hold Note/Session + Play: back to the song, and the view stays where it was', () => {
    S.song.run = true; S.song.off = 4; S.noteSessionPressedTick = -1;
    const before = [S.songTrack, S.sessionView];
    rig.writes.length = 0;
    cc(NOTE_SESSION, 127);
    cc(PLAY, 127); cc(PLAY, 0);
    cc(NOTE_SESSION, 0); tick();
    assert(rig.writes.some(([k]) => k === 'song_back'), JSON.stringify(rig.writes));
    assert(!rig.writes.some(([k, v]) => k === 'transport'), 'the chord also played the transport');
    assert(S.songTrack === before[0] && S.sessionView === before[1], 'the view moved: ' + [S.songTrack, S.sessionView]);
    S.song.run = false; S.song.off = 0;
});

step('⭐⭐ Shift + tap a step opens the region under it in Track View (stopped)', () => {
    regions(0, [[0, 32, 0, 1, 3]]); digest(3, 32); settle();
    tap(NOTE_SESSION);                                  /* Song Track View */
    rig.writes.length = 0;
    cc(SHIFT, 127); stepDown(1); stepUp(1); cc(SHIFT, 0); tick();
    assert(rig.writes.some(([k, v]) => k === 'song_focus' && v === '0 0'), JSON.stringify(rig.writes));
    assert(!S.songView && !S.sessionView && S.trackActiveClip[0] === 17 + 3, 'not in Track View on the region: ' + [S.songView, S.sessionView, S.trackActiveClip[0]]);
    chord();
    assert(S.songView && S.songTrack, 'Shift + Note/Session did not come back to Song Track View');
});

step('⭐⭐ the step shortcuts are Shift + Vol + Step; bare Shift + Step is not one', () => {
    chord();                                            /* the clip world's Track View */
    assert(!S.songView && !S.sessionView, 'setup');
    cc(SHIFT, 127); stepDown(5); stepUp(5); cc(SHIFT, 0); tick();
    assert(!S.tapTempoOpen, 'bare Shift + Step 6... (metronome) — control on step 5 below');
    const metro = S.metronomeOn;
    cc(SHIFT, 127); stepDown(5); stepUp(5); cc(SHIFT, 0); tick();
    assert(S.metronomeOn === metro, 'bare Shift + Step 6 toggled the metronome');
    cc(SHIFT, 127); vol(true); stepDown(5); stepUp(5); vol(false); cc(SHIFT, 0); tick();
    assert(S.metronomeOn !== metro, 'Shift + Vol + Step 6 did not toggle the metronome');
});

step('⭐ inside the song world the shortcut chord still works (Shift + Vol + Step)', () => {
    chord();                                            /* back to the song world */
    assert(S.songView, 'setup');
    const metro = S.metronomeOn;
    rig.writes.length = 0;
    cc(SHIFT, 127); vol(true); stepDown(5); stepUp(5); vol(false); cc(SHIFT, 0); tick();
    assert(S.metronomeOn !== metro, 'Shift + Vol + Step 6 did nothing in the song world');
    assert(!rig.writes.some(([k]) => /^song_/.test(k)), 'the chord also did a song gesture: ' + JSON.stringify(rig.writes));
});

step('the song world ends when something else moves the view away', () => {
    assert(S.songView, 'setup');
    S.sessionView = S.songTrack;                        /* e.g. a menu's "go to Session" */
    tick(8);
    assert(!S.songView, 'the song world outlived its view');
});

step('⭐⭐ back to the song works from the clip world too (the position is polled there)', () => {
    if (S.songView) chord();
    assert(!S.songView, 'setup: the clip world');
    rig.dsp.song_pos = '1 40 8';
    tick(8);
    assert(S.song.run && S.song.off === 8, 'the clip world did not read the position: ' + [S.song.run, S.song.off]);
    rig.writes.length = 0;
    cc(NOTE_SESSION, 127); cc(PLAY, 127); cc(PLAY, 0); cc(NOTE_SESSION, 0); tick();
    assert(rig.writes.some(([k]) => k === 'song_back'), JSON.stringify(rig.writes));
    rig.dsp.song_pos = '0 0 0'; tick(8);
});

step('⭐⭐ a Volume touch whose release never arrives is healed from the hardware flag', () => {
    const metro = S.metronomeOn;
    note(8, 127);                                       /* touched... */
    assert(S.volTouchHeld, 'setup');
    const keep = globalThis.shadow_get_volume_touched;
    globalThis.shadow_get_volume_touched = () => 0;     /* ...and let go; no release message */
    cc(SHIFT, 127); stepDown(5); stepUp(5); cc(SHIFT, 0); tick();
    globalThis.shadow_get_volume_touched = keep;
    assert(!S.volTouchHeld, 'the stale touch was not cleared');
    assert(S.metronomeOn === metro, 'a bare Shift + Step ran the shortcut on a stale touch');
});

step('⭐⭐ Track View overview: a track on a song region shows S under its number, never "undefined"', () => {
    if (S.songView) chord();
    const wasSession = S.sessionView;
    S.sessionView = false;
    const keep = S.trackActiveClip[2];
    S.trackActiveClip[2] = 17 + 4;
    const rows = frame().filter((x) => x.fam === 'Tracks').pop();
    S.trackActiveClip[2] = keep; S.sessionView = wasSession;
    assert(rows, 'the overview did not draw its track row');
    assert(rows.d.rows[2].clip === 'S', 'clip letter ' + JSON.stringify(rows.d.rows[2].clip));
    assert(rows.d.rows.every((r) => r.clip !== undefined && String(r.clip) !== 'undefined'), JSON.stringify(rows.d.rows.map((r) => r.clip)));
});

/* ---- review fixes (2026-11-24) ---- */
step('⭐⭐ the jog keeps moving a held region after it leaves the held step; K4-K8 stay on the panel', () => {
    if (!S.songView) chord();
    if (!S.songTrack) tap(NOTE_SESSION);
    S.activeTrack = 0;
    regions(0, [[0, 16, 0, 1, 5]]); digest(40, 16); settle();
    take();
    const chainSets = [], keepSet = globalThis.shadow_set_param;
    globalThis.shadow_set_param = (sl, k, v) => { chainSets.push([sl, k, v]); return 1; };
    S.activeBank = 0;                                     /* CLIP: its K4 writes the clip, so a leak shows */
    rig.writes.length = 0;
    const bank0 = JSON.stringify(S.bankParams[0]);
    stepDown(0);
    cc(JOG_TURN, 1); cc(JOG_TURN, 1); cc(JOG_TURN, 1);
    for (let i = 0; i < 6; i++) cc(74, 1);                /* K4: nothing, and not the bank */
    const bankAfter = JSON.stringify(S.bankParams[0]), knob = S.knobTouched;
    stepUp(0);
    globalThis.shadow_set_param = keepSet;
    assert(!chainSets.length && bankAfter === bank0 && !rig.writes.some(([k]) => /^t0_/.test(k)),
           'K4 reached the track bank: ' + JSON.stringify(chainSets.slice(0, 3).concat(rig.writes.filter(([k]) => /^t0_/.test(k)).slice(0, 3))));
    const w = take(), mv = w.filter(([k]) => k === 'song_rgmv').map(([, v]) => v);
    assert(JSON.stringify(mv) === JSON.stringify(['0 0 16', '0 0 32', '0 0 48']), 'moves ' + JSON.stringify(mv));
    assert(!rig.writes.some(([k]) => !/^song_|^scene_/.test(k) && /^t0_/.test(k)), 'a panel knob reached the track: ' + JSON.stringify(rig.writes));
    settle();
});

step('⭐ Delete over a region in Track View says DELETE R1', () => {
    regions(0, [[0, 16, 0, 1, 5]]); digest(41, 16); settle();
    cc(DELETE, 127); stepDown(0);
    const p = prompt();
    stepUp(0); cc(DELETE, 0); tick();
    take(); settle();
    assert(p && p.title === 'DELETE R1', JSON.stringify(p));
});

step('⭐ an empty clip is not placed: the screen says so', () => {
    regions(0, []); digest(42, 0); settle();
    take();
    stepDown(3); cc(sideFor(3), 127); cc(sideFor(3), 0); stepUp(3);   /* row 3 of track 1: empty */
    const w = take();
    assert(!w.some(([k]) => k === 'song_put'), JSON.stringify(w));
});

step('⭐ Play from a start past the end starts at the top', () => {
    regions(0, [[0, 16, 0, 1, 5]]); digest(43, 16); settle();
    S.songCursor = 30;
    rig.writes.length = 0;
    tap(PLAY);
    assert(rig.writes.some(([k, v]) => k === 'song_play' && v === '0'), JSON.stringify(rig.writes));
    tap(PLAY);
});

step('⭐⭐ back to the song from inside a song dialog: no transport stop, no view flip', () => {
    S.song.run = true; S.song.off = 4;
    cc(SHIFT, 127); cc(3, 127); cc(3, 0); cc(SHIFT, 0); tick();       /* the Song menu */
    assert(S.songMenu, 'setup: the menu');
    const before = [S.songTrack, S.sessionView];
    rig.writes.length = 0;
    cc(NOTE_SESSION, 127); cc(PLAY, 127); cc(PLAY, 0); cc(NOTE_SESSION, 0); tick();
    assert(rig.writes.some(([k]) => k === 'song_back'), JSON.stringify(rig.writes));
    assert(!rig.writes.some(([k]) => k === 'transport'), 'Play stopped the transport');
    assert(!S.nsHeld, 'Note/Session still reads held');
    S.song.run = false; S.song.off = 0;
});

step('⭐ the shortcut chord with a step down does not turn the track volume', () => {
    if (S.songView) chord();
    S.tvDeltaAcc = 0;
    cc(SHIFT, 127); vol(true); note(16 + 9, 100);
    cc(79, 1);                                            /* the touch nudges the knob */
    const nudged = S.tvDeltaAcc | 0;                       /* read before a tick consumes it */
    note(16 + 9, 0); vol(false); cc(SHIFT, 0); tick();
    const acc = 0;
    assert(nudged === 0, 'the nudge changed the volume (' + nudged + ')');
    S.tvDeltaAcc = 0;
    cc(SHIFT, 127); cc(79, 1);                            /* control: Shift + turn alone still does */
    const moved = (S.tvDeltaAcc | 0) !== acc;
    cc(SHIFT, 0); tick();
    assert(moved, 'control: Shift + turn did not reach the volume');
});

finish('test_song_v2');
}
main();
