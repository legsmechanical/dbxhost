/* tests/js/test_song_session_ask.mjs — Session edits of clips the song plays
 * ask first (Josh, 2026-12-03), through the real dispatch: Delete + a clip pad,
 * Shift + Delete, Copy + a paste over it, a cut to another track, Delete +
 * a scene row, Capture + a side button, Delete + an Audio clip (after its
 * sample question). The first press says IN SONG: N REGIONS and does nothing; the
 * same press again within the confirm window does it. A clip no linked
 * region plays, a unique region's track, and a cut on its own track (the
 * engine moves the links) go at once. The regions are read from the engine
 * at the press (song_sr), not from the song screen's mirror. */
import { rig, bootSong, step, assert, finish, DELETE, COPY, SHIFT, JOG, JOG_TURN } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, note, tick } = r;
const N = -1;

/* S1 [0,16) and S3 [32,48) link track 1 clip A (row 0); S2 [16,32) links
 * track 1 clip B and track 2 clip A; U4 is unique on track 3. The mirror is
 * left empty: the press must read the engine. */
const regions = (list) => {
    rig.dsp.song_sr = list.length + '|' + list.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ';').join('');
};
regions([[1, 0, 16, 0, 1, [0, N, N, N, N, N, N, N]],
         [2, 16, 16, 0, 3, [1, 0, N, N, N, N, N, N]],
         [3, 32, 16, 0, 1, [0, N, N, N, N, N, N, N]],
         [4, 48, 16, 1, 4, [N, N, N, N, N, N, N, N]]]);
S.song.sr = [];
for (let t = 0; t < 8; t++) for (let rw = 0; rw < 4; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
S.songView = false; S.sessionView = true; S.sceneRow = 0;
tick(2);

const pad = (t, row) => 92 - row * 8 + t;
const press = (n) => { note(n, 100); note(n, 0); tick(); };
const popup = () => (S.actionPopupLines || []).join('|');
const sent = () => S.pendingDefaultSetParams.map((x) => x.key).concat(rig.writes.map(([k]) => k));
const clearSent = () => { S.pendingDefaultSetParams.length = 0; rig.writes.length = 0; };

step('⭐⭐ Delete + a clip two regions play: asked, nothing cleared; again: cleared', () => {
    clearSent();
    cc(DELETE, 127);
    press(pad(0, 0));
    assert(popup() === 'IN SONG: 2 REGIONS|TAP AGAIN TO CLEAR', popup());
    assert(S.clipNonEmpty[0][0] && !sent().length, 'cleared on the first press: ' + JSON.stringify(sent()));
    press(pad(0, 0));
    cc(DELETE, 0); tick();
    assert(!S.clipNonEmpty[0][0], 'the second press did not clear it');
    S.clipNonEmpty[0][0] = true;
});

step('⭐ a clip no linked region plays (track 4, or the unique region\'s track 3): at once', () => {
    clearSent();
    cc(DELETE, 127);
    press(pad(3, 0));
    press(pad(2, 1));
    cc(DELETE, 0); tick();
    assert(!S.clipNonEmpty[3][0] && !S.clipNonEmpty[2][1], 'asked for a clip the song does not link');
    S.clipNonEmpty[3][0] = S.clipNonEmpty[2][1] = true;
});

step('⭐ the ask runs out: a press after the window asks again', () => {
    cc(DELETE, 127);
    press(pad(1, 0));
    assert(popup() === 'IN SONG: 1 REGION|TAP AGAIN TO CLEAR', popup());
    clearSent();
    const f = S.clockFollowTicks; S.clockFollowTicks = true;
    const t0 = S.clockMs;
    while (S.clockMs - t0 < 1600) tick(1);
    S.clockFollowTicks = f;
    press(pad(1, 0));
    cc(DELETE, 0); tick();
    assert(S.clipNonEmpty[1][0], 'cleared after the window');
});

step('⭐⭐ Copy + a paste over a clip the song plays: asked; again: pasted', () => {
    clearSent();
    cc(COPY, 127);
    press(pad(3, 2));                               /* the source: track 4 clip C */
    press(pad(1, 0));                               /* over S2's track 2 clip A */
    assert(popup() === 'IN SONG: 1 REGION|TAP AGAIN TO PASTE', popup());
    assert(!sent().includes('clip_copy'), 'pasted on the first press');
    press(pad(1, 0));
    cc(COPY, 0); tick();
    assert(sent().includes('clip_copy'), 'the second press did not paste: ' + JSON.stringify(sent()));
    clearSent();
});

step('⭐⭐ a cut on its own track: no ask (the links follow); to another track: asked', () => {
    cc(COPY, 127); cc(SHIFT, 127);
    press(pad(0, 1));                               /* cut track 1 clip B (S2) */
    cc(SHIFT, 0);
    press(pad(0, 3));                               /* to track 1 clip D: its own track */
    cc(COPY, 0); tick();
    assert(sent().includes('clip_cut'), 'a cut on its own track asked: ' + popup());
    clearSent();
    S.clipNonEmpty[0][1] = true;
    cc(COPY, 127); cc(SHIFT, 127);
    press(pad(0, 1));
    cc(SHIFT, 0);
    press(pad(4, 3));                               /* to track 5: the link cannot follow */
    assert(popup() === 'IN SONG: 1 REGION|TAP AGAIN TO PASTE' && !sent().includes('clip_cut'), popup());
    press(pad(4, 3));
    cc(COPY, 0); tick();
    assert(sent().includes('clip_cut'), 'the second press did not cut');
    clearSent();
});

step('⭐⭐ Capture + a side button: copies what a track plays, a region\'s copy included; over a linked clip asked first', () => {
    const CAPTURE = 52, HID = 19;                   /* hidden row 19: a region's copy */
    for (let t = 0; t < 8; t++) { S.trackClipPlaying[t] = false; S.trackQueuedClip[t] = -1; }
    S.trackClipPlaying[0] = true; S.trackActiveClip[0] = HID; S.clipNonEmpty[0][HID] = true;
    S.clipSteps[0][HID][4] = 1;
    clearSent();
    cc(CAPTURE, 127);
    cc(42, 127); cc(42, 0); tick();                 /* row 1: track 1's clip B, which S2 links */
    assert(popup() === 'IN SONG: 1 REGION|TAP AGAIN TO CAPTURE', popup());
    assert(!sent().includes('row_capture'), 'captured on the first press');
    cc(42, 127); cc(42, 0); tick();
    cc(CAPTURE, 0); tick();
    const all = S.pendingDefaultSetParams.concat(rig.writes.map(([k, v]) => ({ key: k, val: v })));
    const cp = all.filter((x) => x.key === 'row_capture');
    /* ONE write for the row (one Undo step): track 1 the region's copy, the others their own row */
    assert(cp.length === 1 && cp[0].val === '1 ' + HID + ' 1 1 1 1 1 1 1', 'not the region\'s copy into row 1, as one edit: ' + JSON.stringify(cp));
    assert(!all.some((x) => x.key === 'clip_copy' || x.key === 'drum_clip_copy'), 'copied clip by clip (an Undo step each)');
    assert(Array.isArray(S.clipSteps[0][1]) && S.clipSteps[0][1][4] === 1, 'the row\'s mirror is not the copy\'s steps (as a plain array)');
    assert(popup() === 'CAPTURED|TO ROW 2', popup());
    clearSent();
    /* a row no region links: at once */
    cc(CAPTURE, 127);
    cc(40, 127); cc(40, 0); tick();                 /* row 3 */
    cc(CAPTURE, 0); tick();
    assert(sent().includes('row_capture') && popup() === 'CAPTURED|TO ROW 4', 'a row no region links asked: ' + popup());
    clearSent();
    S.trackClipPlaying[0] = false; S.trackActiveClip[0] = 0;
});

step('⭐⭐ Delete + an Audio clip the song plays: the sample question, then IN SONG; Yes again clears', () => {
    const AUDIO = 3, JOG_CLICK = JOG;
    const pm0 = S.trackPadMode[0], pm3 = S.trackPadMode[3];
    S.trackPadMode[0] = AUDIO; S.trackPadMode[3] = AUDIO;
    S.auInfo[0][0] = { name: 'kick.wav', state: 1 };
    S.auInfo[3][0] = { name: 'hat.wav', state: 1 };
    const yes = () => { cc(JOG_TURN, 1); tick(); cc(JOG_CLICK, 127); cc(JOG_CLICK, 0); tick(); };
    clearSent();
    cc(DELETE, 127); press(pad(0, 0)); cc(DELETE, 0); tick();
    assert(S.auChooser && S.auChooser.askNone && S.auChooser.askNone.only, 'the sample question first');
    yes();
    assert(popup() === 'IN SONG: 2 REGIONS|TAP AGAIN TO CLEAR', popup());
    assert(S.auInfo[0][0].name === 'kick.wav' && S.auChooser && S.auChooser.askNone, 'cleared, or the question closed, on the first Yes');
    cc(JOG_CLICK, 127); cc(JOG_CLICK, 0); tick();
    assert(S.auInfo[0][0].name === '' && !S.auChooser, 'Yes again did not clear the sample');
    /* No on a linked clip: the question closes, nothing asked, nothing cleared */
    S.auInfo[0][0] = { name: 'kick.wav', state: 1 };
    S.actionPopupLines = [];
    cc(DELETE, 127); press(pad(0, 0)); cc(DELETE, 0); tick();
    cc(JOG_CLICK, 127); cc(JOG_CLICK, 0); tick();          /* No is the default */
    assert(S.auInfo[0][0].name === 'kick.wav' && !S.auChooser && !/IN SONG/.test(popup()), 'No asked IN SONG or cleared: ' + popup());
    /* an Audio clip no linked region plays: at once */
    cc(DELETE, 127); press(pad(3, 0)); cc(DELETE, 0); tick();
    yes();
    assert(S.auInfo[3][0].name === '' && !S.auChooser, 'asked for an Audio clip the song does not link');
    S.trackPadMode[0] = pm0; S.trackPadMode[3] = pm3;
    clearSent();
});

step('⭐⭐ song_sr unanswered: unknown is asked (IN SONG?), never taken for no links; answered again: the count', () => {
    const keep = rig.dsp.song_sr;
    let reads = 0;
    const base = globalThis.host_module_get_param;
    globalThis.host_module_get_param = (k) => { if (k === 'song_sr') { reads++; return ''; } return base(k); };
    try {
        clearSent(); S.actionPopupLines = [];
        cc(DELETE, 127);
        press(pad(3, 0));                            /* (a clip no region plays: would go at once) */
        assert(popup() === 'IN SONG?|TAP AGAIN TO CLEAR', 'no answer: ' + popup());
        assert(S.clipNonEmpty[3][0], 'cleared on an unanswered read');
        assert(reads >= 3, 'not read again: ' + reads);
        cc(DELETE, 0); tick();
    } finally { globalThis.host_module_get_param = base; rig.dsp.song_sr = keep; }
    tick(200);                                       /* (the ask's window runs out) */
    clearSent(); S.actionPopupLines = [];
    cc(DELETE, 127);
    press(pad(0, 0));
    assert(popup() === 'IN SONG: 2 REGIONS|TAP AGAIN TO CLEAR', 'answered: ' + popup());
    cc(DELETE, 0); tick();
});

finish('song_session_ask');
}
main();
