/* tests/js/test_song_sq_waits.mjs — while a recording into the song is on,
 * the song screen's writes the engine does not take wait: the engine answers
 * an edit BUSY but drops Play, the loop, Clear Song and the rest unanswered
 * (seq8_song_verbs.c), so the screen must not send them and show them done.
 * Each says CAN NOT ... and why — RECORDING TO SONG, or, once it has ended
 * and waits for the transport to stop, UNTIL STOPPED (never a bare TRY
 * AGAIN) — nothing is sent, and the mirror stays the song the engine holds.
 * An edit the engine answers BUSY meanwhile says the same. Control: once the
 * recording is in, the same gestures go out. */
import { rig, bootSong, step, assert, finish, SHIFT, JOG, JOG_TURN, LOOP } from './_song_rig.mjs';

const REC = 86;

async function main() {
const r = await bootSong();
const { S, hc, cc, tick, stepDown, stepUp } = r;
const sqm = await import('../../ui/ui_song_sq.mjs');
const songQueue = await import('../../ui/ui_song_queue.mjs');
const sent = (re) => rig.writes.filter(([k]) => re.test(k));
const popup = () => (S.actionPopupLines || []).join(' / ');
/* one region [0,16) on track 1; a loop [0,16) set and off */
let jseq = 1, jerr = 0;
const digest = () => `1 16 1 0 0 16 0 ${jerr} ${jseq} 1 2|`;
rig.dsp.song_sq = '0 0 0 0 0';
rig.dsp.song_sr = '1|1:0:16:0:2:-1.1.-1.-1.-1.-1.-1.-1:0;';
rig.dsp.song_digest = digest();
rig.dsp.song_pos = '1 5 0';
tick(16);

/* Session View: [Shift]+[Record], Overwrite (jog), click: recording */
cc(SHIFT, 127); cc(REC, 127); cc(REC, 0); cc(SHIFT, 0); tick();
cc(JOG_TURN, 1); tick();
cc(JOG, 127); cc(JOG, 0); tick(3);
rig.dsp.song_sq = '4 1 4 0 0';
tick(16);
step('setup: recording', () => assert(sqm.songSqOn() && sqm.songSqRecLed() === 'rec', String(sqm.songSqRecLed())));
r.chord(); tick(8);
step('setup: the song screen, one region, the loop set and off', () =>
    assert(S.songView && S.song.sr.length === 1 && S.song.loopSet && !S.song.loopOn, JSON.stringify(S.song)));

step('Loop tapped (toggle): it waits, nothing sent, the loop still off', () => {
    rig.writes.length = 0; S.actionPopupLines = [];
    cc(LOOP, 127); tick(); cc(LOOP, 0); tick();
    assert(!sent(/^song_loop/).length, JSON.stringify(rig.writes));
    assert(!S.song.loopOn, 'the mirror shows the loop on');
    assert(popup() === 'CAN NOT LOOP / RECORDING TO SONG', popup());
});

step('Loop + two steps: it waits, the loop where it was', () => {
    rig.writes.length = 0; S.actionPopupLines = [];
    cc(LOOP, 127); stepDown(2); stepUp(2); stepDown(3); stepUp(3); cc(LOOP, 0); tick(8);
    assert(!sent(/^song_loop/).length, JSON.stringify(rig.writes));
    assert(S.song.loopA === 0 && S.song.loopB === 16 && !S.song.loopOn, JSON.stringify([S.song.loopA, S.song.loopB, S.song.loopOn]));
    assert(popup() === 'CAN NOT LOOP / RECORDING TO SONG', popup());
});

step('[Shift]+[Play]: the song does not start, it waits', () => {
    rig.writes.length = 0; S.actionPopupLines = [];
    cc(SHIFT, 127); cc(hc.MovePlay, 127); cc(hc.MovePlay, 0); cc(SHIFT, 0); tick();
    assert(!sent(/^song_(play|jump)$/).length, JSON.stringify(rig.writes));
    assert(popup() === 'CAN NOT PLAY SONG / RECORDING TO SONG', popup());
});

step('Clear Song, Yes: it waits, the song still shown', () => {
    S.actionPopupLines = [];
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    cc(JOG_TURN, 1); cc(JOG_TURN, 1); tick();
    cc(JOG, 127); cc(JOG, 0); tick();
    cc(JOG_TURN, 127); tick();
    rig.writes.length = 0;
    cc(JOG, 127); cc(JOG, 0); tick(8);
    assert(!sent(/^song_clear$/).length, JSON.stringify(rig.writes));
    assert(S.song.sr.length === 1 && S.song.len === 16, 'the mirror shows ' + S.song.sr.length + ' regions');
    assert(popup() === 'CAN NOT CLEAR SONG / RECORDING TO SONG', popup());
});

step('an edit the engine answers BUSY meanwhile says why, not TRY AGAIN', () => {
    S.songDlg = null; S.actionPopupLines = [];
    songQueue.songEdit('CAN NOT COLOR', 'song_color', '0 3');
    tick(8);
    jseq++; jerr = 19; rig.dsp.song_digest = digest();
    tick(8);
    assert(popup() === 'CAN NOT COLOR / RECORDING TO SONG', popup());
    jerr = 0; rig.dsp.song_digest = digest(); tick(8);
});

/* ended, its copies waiting for the transport to stop */
rig.dsp.song_sq = '5 1 4 0 0';
tick(16);
step('ended, waiting for the stop: a Loop tap says UNTIL STOPPED', () => {
    S.actionPopupLines = []; rig.writes.length = 0;
    cc(LOOP, 127); tick(); cc(LOOP, 0); tick();
    assert(!sent(/^song_loop/).length, JSON.stringify(rig.writes));
    assert(popup() === 'CAN NOT LOOP / UNTIL STOPPED', popup());
});

/* the recording in: the same gestures go out */
rig.dsp.song_sq = '0 1 4 1 0';
tick(40);
step('control: the recording in, Loop tapped goes out', () => {
    S.songDlg = null;
    assert(!sqm.songSqOn(), 'still on');
    rig.writes.length = 0;
    cc(LOOP, 127); tick(); cc(LOOP, 0); tick();
    assert(sent(/^song_loop_on$/).length === 1 && S.song.loopOn, JSON.stringify(rig.writes));
});

finish('test_song_sq_waits');
}
main();
