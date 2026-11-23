/* tests/js/test_song_s3_assign.mjs — the assign and section-editing gestures,
 * performed through the real dispatch; every assertion names the exact DSP key
 * or what the OLED / LEDs show. */
import { rig, bootSong, step, assert, finish, COPY, DELETE, LEFT, RIGHT, SHIFT, JOG, JOG_TURN, BACK } from './_song_rig.mjs';
import { TRACK_COLORS, TRACK_DIM_COLORS } from '../../ui/ui_constants.mjs';

async function main() {
const { S, song, hc, cc, note, tick, chord, frame, header, prompt, list, stepDown, stepUp, padFor, sideFor, take } = await bootSong();
const side = (row) => { cc(sideFor(row), 127); cc(sideFor(row), 0); };
const pad = (t, row) => { note(padFor(t, row), 100); note(padFor(t, row), 0); };
const scenes = () => S.song.sec.map((s) => s.scene).join(' ');
const held = (i, fn) => { stepDown(i); fn(); stepUp(i); };
const popup = () => (S.actionPopupLines || []).join('/');
S.clipNonEmpty[3][1] = true;                /* t3 has a clip on row B */
S.clipNonEmpty[0][0] = true;
tick(2);
chord();
assert(S.songView, 'setup: Song mode');

step('⭐⭐ hold step 1, tap side A, A, B: three distinct keys, three sections', () => {
    take();
    held(0, () => { side(0); side(0); side(1); });
    const w = take();
    assert(JSON.stringify(w) === JSON.stringify([['song_s0', '0'], ['song_s1', '0'], ['song_s2', '1']]), JSON.stringify(w));
    assert(S.song.count === 3 && scenes() === '0 0 1', scenes());
});

step('⭐ the steps show the song: blue linked, dark empty', () => {
    S.screenDirty = true; tick(2);
    assert(rig.leds.get(16) === hc.Blue && rig.leds.get(18) === hc.Blue, 'filled: ' + rig.leds.get(16));
    assert(rig.leds.get(19) === 0 && rig.leds.get(31) === 0, 'empty: ' + rig.leds.get(19));
});

step('⭐ a step tap selects on release; the press alone does not', () => {
    take();
    stepDown(2); tick();
    assert(take().length === 0, 'the press wrote');
    stepUp(2);
    assert(JSON.stringify(take()) === JSON.stringify([['song_sel', '2']]), 'release');
    assert(S.song.sel === 2 && list().sel === 2, 'list sel');
});

step('⭐⭐ the pads show every clip: dim with content, bright in the section, grey if empty in it', () => {
    S.sceneRow = 0; S.screenDirty = true; tick(2);
    assert(rig.leds.get(padFor(3, 1)) === TRACK_COLORS[3], 'in the section, with content: ' + rig.leds.get(padFor(3, 1)));
    assert(rig.leds.get(padFor(0, 0)) === TRACK_DIM_COLORS[0], 'content, not in the section: ' + rig.leds.get(padFor(0, 0)));
    assert(rig.leds.get(padFor(0, 1)) === hc.DarkGrey, 'in the section, empty: ' + rig.leds.get(padFor(0, 1)));
    assert(rig.leds.get(padFor(3, 0)) === 0, 'empty, not in the section: ' + rig.leds.get(padFor(3, 0)));
});

step('⭐⭐ hold + pad overrides one track: song_c0_3', () => {
    take();
    held(0, () => pad(3, 1));
    assert(JSON.stringify(take()) === JSON.stringify([['song_c0_3', '1']]), 'key');
    assert(S.song.sec[0].cell[3] === 1 && S.song.sec[0].scene === 0, 'mirror');
});

step('⭐ picking the scene\'s own row goes back to following it', () => {
    take();
    held(0, () => pad(3, 0));
    assert(JSON.stringify(take()) === JSON.stringify([['song_c0_3', 'x']]), 'key');
    assert(S.song.sec[0].cell[3] === -1, 'mirror');
});

step('⭐⭐ tapping the assigned clip silences the track; tapping it again brings it back', () => {
    S.song.sel = 0; S.sceneRow = 0; take();
    S.screenDirty = true; tick(2);
    assert(rig.leds.get(padFor(0, 0)) === TRACK_COLORS[0], 'control: bright in section 1');
    held(0, () => pad(0, 0));
    assert(JSON.stringify(take()) === JSON.stringify([['song_c0_0', '-']]), 'silence key');
    assert(S.song.sec[0].cell[0] === -2, 'mirror: ' + S.song.sec[0].cell[0]);
    S.screenDirty = true; tick(2);
    assert(rig.leds.get(padFor(0, 0)) === TRACK_DIM_COLORS[0], 'the clip goes dim: ' + rig.leds.get(padFor(0, 0)));
    held(0, () => pad(0, 0));
    assert(JSON.stringify(take()) === JSON.stringify([['song_c0_0', 'x']]), 'back to the scene');
    assert(S.song.sec[0].cell[0] === -1, 'mirror back');
    /* a picked clip: its own tap silences, and tapping it again picks it */
    held(0, () => pad(0, 2));
    assert(JSON.stringify(take()) === JSON.stringify([['song_c0_0', '2']]), 'pick');
    S.screenDirty = true; tick(2);
    assert(rig.leds.get(padFor(0, 2)) === hc.DarkGrey, 'a picked empty clip is grey');
    held(0, () => pad(0, 2));
    assert(JSON.stringify(take()) === JSON.stringify([['song_c0_0', '-']]), 'grey tap silences');
    held(0, () => pad(0, 2));
    assert(JSON.stringify(take()) === JSON.stringify([['song_c0_0', '2']]), 'picks it again');
    held(0, () => pad(0, 0));
    assert(JSON.stringify(take()) === JSON.stringify([['song_c0_0', 'x']]), 'the scene row follows');
    S.song.sel = 2; take();
});

step('⭐ a hold on an empty slot past the end is a hole: a popup and no write', () => {
    take();
    held(6, () => side(1));
    assert(take().length === 0, 'wrote a hole');
    assert(popup() === 'NO GAPS/NEXT IS SECTION 4', 'popup: ' + popup());
});

step('⭐ the OLED prompts while a step is held', () => {
    stepDown(1); tick();
    const p = prompt();
    assert(p && p.title === 'SECTION 2' && p.lines[0] === 'SCENE A', JSON.stringify(p));
    stepUp(1);
    take();
});

step('⭐⭐ paging: > shows SECTIONS 17-32, < comes back; no further than the first empty page', () => {
    cc(RIGHT, 127); cc(RIGHT, 0); tick();
    assert(S.songPage === 0, 'an unfilled song has one page');
    S.song.sec = Array.from({ length: 20 }, () => ({ scene: 0, bars: 0, uniq: 0, cell: new Array(8).fill(-1) }));
    S.song.count = 20;
    cc(RIGHT, 127); cc(RIGHT, 0); tick();
    assert(S.songPage === 1, 'page ' + S.songPage);
    assert(header().startsWith('SECTIONS 17-32'), 'header: ' + header());
    assert(popup() === 'SECTIONS 17-32', 'popup: ' + popup());
    assert(rig.leds.get(16) === hc.Blue && rig.leds.get(19) === hc.Blue && rig.leds.get(20) === 0, 'steps follow the page');
    /* a step on page 2 addresses section 17 + */
    take();
    held(1, () => {});
    assert(JSON.stringify(take()) === JSON.stringify([['song_sel', '17']]), 'page 2 step');
    cc(LEFT, 127); cc(LEFT, 0); tick();
    assert(S.songPage === 0, 'page ' + S.songPage);
    S.song.sec = S.song.sec.slice(0, 3);
    S.song.sec[0].scene = 0; S.song.sec[1].scene = 0; S.song.sec[2].scene = 1;
    S.song.count = 3; S.song.sel = 0;
});

step('⭐⭐ Delete + step: song_del, the gap closes', () => {
    take();
    held(1, () => {});
    take();
    cc(DELETE, 127); note(17, 100); note(17, 0); cc(DELETE, 0); tick();
    assert(JSON.stringify(take()) === JSON.stringify([['song_del1', '']]), 'key');
    assert(scenes() === '0 1', scenes());
    assert(popup() === 'SECTION 2/DELETED', 'popup: ' + popup());
});

step('⭐ Delete on an empty step does nothing', () => {
    take();
    cc(DELETE, 127); note(25, 100); note(25, 0); cc(DELETE, 0); tick();
    assert(take().length === 0, 'wrote');
});

step('⭐⭐ a UNIQUE section asks first: Cancel keeps it, OK deletes', () => {
    S.song.sec[1].uniq = 1;
    take();
    cc(DELETE, 127); note(17, 100); note(17, 0); cc(DELETE, 0); tick();
    assert(S.songConfirm && S.songConfirm.kind === 'delete', 'no confirm');
    assert(take().length === 0, 'deleted before the answer');
    cc(JOG, 127); cc(JOG, 0); tick();          /* the default is Cancel */
    assert(!S.songConfirm && take().length === 0 && S.song.count === 2, 'Cancel');
    cc(DELETE, 127); note(17, 100); note(17, 0); cc(DELETE, 0); tick();
    cc(JOG_TURN, 1); tick();
    assert(S.songConfirm.sel === 0, 'jog to OK');
    cc(JOG, 127); cc(JOG, 0); tick();
    assert(JSON.stringify(take()) === JSON.stringify([['song_del1', '']]), 'OK');
    assert(S.song.count === 1, 'count');
    held(1, () => side(1));                    /* back to two sections */
    take();
});

step('⭐⭐ Copy + tap + tap on a FILLED step inserts before it, never overwrites', () => {
    assert(scenes() === '0 1', 'setup ' + scenes());
    take();
    cc(COPY, 127); note(17, 100); note(17, 0); note(16, 100); note(16, 0); cc(COPY, 0); tick();
    assert(JSON.stringify(take()) === JSON.stringify([['song_ins0', '1']]), 'key');
    assert(scenes() === '1 0 1', scenes());
});

step('⭐ Copy onto the first empty step appends; past it is refused', () => {
    take();
    cc(COPY, 127); note(16, 100); note(16, 0); note(19, 100); note(19, 0); tick();
    assert(JSON.stringify(take()) === JSON.stringify([['song_ins3', '0']]), 'append');
    assert(scenes() === '1 0 1 1', scenes());
    note(30, 100); note(30, 0);                /* still holding Copy: past the end */
    assert(take().length === 0, 'pasted into a hole');
    assert(popup() === 'NO GAPS/NEXT IS SECTION 5', popup());
    cc(COPY, 0); tick();
});

step('⭐ the copy source follows when a paste lands before it', () => {
    take();
    cc(COPY, 127); note(17, 100); note(17, 0);
    assert(S.copySrc.idx === 1, 'source');
    note(16, 100); note(16, 0);
    assert(S.copySrc.idx === 2, 'source did not shift: ' + S.copySrc.idx);
    note(16, 100); note(16, 0);
    const w = take();
    assert(JSON.stringify(w) === JSON.stringify([['song_ins0', '1'], ['song_ins0', '2']]), JSON.stringify(w));
    assert(scenes() === '0 0 1 0 1 1', scenes());
    cc(COPY, 0); tick();
    assert(!S.copySrc, 'released Copy keeps a source');
});

step('⭐⭐ Shift + Copy moves: song_mv, the count stays, the source is gone from where it was', () => {
    S.song.sec = [0, 1, 2, 3].map((r) => ({ scene: r, bars: 0, uniq: 0, cell: new Array(8).fill(-1) }));
    S.song.count = 4;
    take();
    cc(SHIFT, 127); cc(COPY, 127); note(16, 100); note(16, 0); cc(SHIFT, 0);
    assert(S.copySrc && S.copySrc.cut, 'a cut source');
    note(19, 100); note(19, 0); cc(COPY, 0); tick();
    assert(JSON.stringify(take()) === JSON.stringify([['song_mv0', '3']]), 'key');
    assert(scenes() === '1 2 0 3', scenes());
});

step('⭐⭐ hold a step + < inserts a linked copy before it; still held, a side sets its scene', () => {
    take();
    stepDown(1);
    cc(LEFT, 127); cc(LEFT, 0);
    side(3);
    stepUp(1);
    const w = take();
    assert(JSON.stringify(w) === JSON.stringify([['song_ins1', '1'], ['song_s1', '3']]), JSON.stringify(w));
    assert(scenes() === '1 3 2 0 3', scenes());
    assert(S.songPage === 0, 'the arrow paged');
});

step('⭐ hold a step + > inserts after it', () => {
    take();
    held(0, () => { cc(RIGHT, 127); cc(RIGHT, 0); });
    assert(JSON.stringify(take()) === JSON.stringify([['song_ins1', '0']]), 'key');
    assert(scenes() === '1 1 3 2 0 3', scenes());
});

step('⭐⭐ at 64 sections everything that adds is refused with a message', () => {
    S.song.sec = Array.from({ length: 64 }, () => ({ scene: 0, bars: 0, uniq: 0, cell: new Array(8).fill(-1) }));
    S.song.count = 64;
    take();
    held(0, () => { cc(LEFT, 127); cc(LEFT, 0); });
    assert(take().length === 0, 'inserted a 65th');
    assert(popup() === 'SONG FULL/64 SECTIONS', 'insert popup: ' + popup());
    S.actionPopupLines = [];
    cc(COPY, 127); note(16, 100); note(16, 0); note(17, 100); note(17, 0); cc(COPY, 0); tick();
    assert(take().length === 0, 'pasted a 65th');
    assert(popup() === 'SONG FULL/64 SECTIONS', 'paste popup: ' + popup());
});

step('⭐⭐ Shift + jog click opens the Song menu; Clear Song asks; Cancel keeps it; OK clears', () => {
    S.song.sec = [{ scene: 1, bars: 0, uniq: 0, cell: new Array(8).fill(-1) }];
    S.song.count = 1; S.song.sel = 0; S.songPage = 0;
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    assert(S.songMenu, 'the menu did not open');
    const l = list();
    assert(l && l.rows[0].label === 'Clear Song', 'row: ' + JSON.stringify(l && l.rows));
    take();
    cc(JOG, 127); cc(JOG, 0); tick();
    assert(!S.songMenu && S.songConfirm && S.songConfirm.kind === 'clear', 'no confirm');
    assert(take().length === 0, 'cleared before the answer');
    cc(BACK, 127); cc(BACK, 0); tick();
    assert(!S.songConfirm && S.song.count === 1, 'Back keeps it');
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    cc(JOG, 127); cc(JOG, 0); tick();
    cc(JOG_TURN, 1); tick();
    cc(JOG, 127); cc(JOG, 0); tick();
    assert(JSON.stringify(take()) === JSON.stringify([['song_clear', '']]), 'key');
    assert(S.song.count === 0, 'mirror');
    assert(popup() === 'SONG/CLEARED', 'popup: ' + popup());
});

step('⭐ Note/Session closes an open Song menu and leaves to Session', () => {
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    assert(S.songMenu, 'setup');
    cc(50, 127); cc(50, 0); tick(2);
    assert(!S.songView && !S.songMenu && S.sessionView, 'flags');
});

step('⭐ outside Song mode a step launches the scene, as it always did', () => {
    rig.writes.length = 0;
    S.pendingDefaultSetParams.length = 0;
    note(16, 100); note(16, 0);
    assert(S.pendingDefaultSetParams.some((p) => p.key === 'launch_scene'), 'no launch: ' + JSON.stringify(S.pendingDefaultSetParams));
});

finish('song S3 — assign, paging, delete, copy, move, insert, clear');
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
