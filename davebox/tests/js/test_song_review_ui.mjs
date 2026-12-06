/* tests/js/test_song_review_ui.mjs — the song screen's answers to the
 * adversarial review of 2026-12-04, through the real dispatch:
 *   - while it plays the page stays put under a held Copy or Delete, so
 *     Copy / paste / Delete land where the steps show; Follow is Track View's
 *     Seq Follow by its rules (the one switch, [<] [>] + Play, a page chosen
 *     while it plays pausing it until a real stop, the glyph); an Undo of a
 *     Merge / Make unique / Flatten step waits for the transport;
 *   - Shift + Record does not start Step Record on the song screen;
 *   - a Loop pressed into Track View (Arp Steps open) is let go there;
 *   - at 2-bar zoom a step acts on the region its LED shows;
 *   - a song Undo pressed in Session View is answered there; nothing later
 *     says CAN NOT ASSIGN;
 *   - an edit never answered says NO ANSWER and the song is read again; a
 *     queued locking job with an unreadable digest is given up;
 *   - refusals that said nothing say something; engine codes 6 and 8 read;
 *   - the copy source step blinks White / off;
 *   - stopped, a track on a hidden row costs no read of its own per poll;
 *   - a fired Loop hold whose loop went draws NO LOOP (it threw);
 *   - Bake clip / Resample clip on a unique region's copy say they can not;
 *   - the engine's word on a take or Capture (TAKE ENDED, CAN NOT RECORD /
 *     CAPTURE) is shown, and Record left off. */
import { rig, bootSong, step, assert, finish, SHIFT, DELETE, COPY, LEFT, RIGHT, JOG, JOG_TURN, LOOP, BACK, NOTE_SESSION } from './_song_rig.mjs';

const UNDO = 56, REC = 86, PLAY = 85, SAMPLE = 118;

async function main() {
const r = await bootSong();
const { S, hc, cc, note, tick, chord, frame, prompt, list, stepDown, stepUp, padFor, take, menuTo } = r;

let rev = 1, seq = 1, ud = 0, dLen = 96, dLoop = null;
const digest = (o) => {
    o = o || {};
    const l = dLoop || { set: 0, on: 0, a: 0, b: 0 };
    rig.dsp.song_digest = [rev, dLen, l.set, l.on, l.a, l.b, 0, o.err || 0, seq, ud].join(' ') + '|';
};
const ANSWERED = /^song_(link|link_row|len|clr|ins|rm|new|split|paste|unique|blank|color|undo|redo)$/;
const refuse = [], waiting = [];
let defer = false, mute = false;
const answer = () => { const err = waiting.shift(); seq++; digest({ err }); };
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (!ANSWERED.test(k) || mute) return;
        waiting.push(refuse.length ? refuse.shift() : 0);
        if (!defer) answer();
    };
}
/* every single read of a track's active clip, counted */
let clipReads = 0;
{
    const base = globalThis.host_module_get_param;
    globalThis.host_module_get_param = (k) => { if (/^t\d_active_clip$/.test(k)) clipReads++; return base(k); };
}
const regions = (l) => {
    rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ';').join('');
};
const N = -1;
const settle = () => { S.songEditMs = -1e9; tick(8); };
/* S1: Session row 1 on tracks 1-3, bars 1-2 · S2: row 2 on tracks 1-2, bars 5-6 */
const TWO = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]];
const reset = (l) => {
    S.songZoom = 16; S.songPage = 0; regions(l || TWO); rev++; dLen = 96; dLoop = null; digest(); settle(); take();
    S.actionPopupLines = [];
};
const HOLD = 30;
const tap = (c) => { cc(c, 127); cc(c, 0); tick(); };
const jog = (n) => { for (let i = 0; i < Math.abs(n); i++) cc(JOG_TURN, n > 0 ? 1 : 127); tick(); };
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
const keys = () => take().map(([k, v]) => k + '=' + v);
const popup = () => (S.actionPopupLines || []).join('|');
const playing = (on) => { S.playing = on; rig.dsp.song_pos = on ? '1 0 0' : '0 0 0'; tick(8); take(); S.actionPopupLines = []; };
/* a step held into its region's menu */
const menu = (k) => { stepDown(k); tick(HOLD); assert(S.songHeld && S.songHeld.menu, 'setup: no menu on step ' + k); };

/* Each step from the same rest, so one failing does not take the rest with it. */
const clean = () => {
    S.playing = false; rig.dsp.song_pos = '0 0 0';
    delete rig.dsp.state_snapshot; r.song.songSnapClips([]);   /* (no snapshot: as at boot) */
    S.seqFollowOn = true; S.followPaused = false;
    defer = false; mute = false; refuse.length = 0; waiting.length = 0;
    S.songHeld = null; S.songStepsDown.clear(); S.songPadsDown.clear(); S.songLoopHold = null;
    S.songDlg = null;
    S.copyHeld = false; S.copySrc = null; S.deleteHeld = false; S.shiftHeld = false; S.loopHeld = false;
    S.stepIntervalMode = false; S.stepRecActive = false;
    r.song.songDropQueue();
    if (S.songClipEd) r.song.songClipEdExit(true);
    if (!S.songView) { S.sessionView = false; chord(); }
    tick(8);
    reset();
};
const st = (label, fn) => step(label, () => { clean(); fn(); });
for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
regions([]); digest();
S.sessionView = false; tick(2);
chord();
assert(S.songView, 'setup: the song world');
reset();

/* ---- edits while the transport plays ----------------------------------- */

st('⭐⭐ playing, Copy held: the playhead crossing to the next page does not move the steps; the paste lands where they show', () => {
    S.playing = true; rig.dsp.song_pos = '1 0 0'; tick(8);
    cc(COPY, 127); stepDown(0); stepUp(0);
    assert(S.copySrc && S.copySrc.start === 0, 'setup: S1 copied');
    rig.dsp.song_pos = '1 260 0'; tick(8);          /* the playhead on page 2 (1 bar a step) */
    assert(S.songPage === 0, 'the page followed under a held Copy: ' + S.songPage);
    stepDown(8); stepUp(8);                         /* bar 9: a gap */
    const k = keys();
    assert(k.includes('song_paste=0 128 0 0'), 'the paste: ' + JSON.stringify(k));
    cc(COPY, 0); tick();
});

st('⭐⭐ playing, Delete held: the page stays; Delete + the step shown deletes that region', () => {
    S.playing = true; rig.dsp.song_pos = '1 0 0'; tick(8);
    cc(DELETE, 127); tick();
    rig.dsp.song_pos = '1 260 0'; tick(8);
    assert(S.songPage === 0, 'the page followed under a held Delete: ' + S.songPage);
    stepDown(4); stepUp(4); cc(DELETE, 0); tick();
    assert(keys().includes('song_clr=-1 64 96'), 'S2 not deleted');
});

st('⭐⭐ playing, the review\'s case: Copy, a step, [>], a step pastes on the page chosen (bar 21)', () => {
    S.playing = true; rig.dsp.song_pos = '1 0 0'; tick(8);
    cc(COPY, 127); stepDown(0); stepUp(0);
    tap(RIGHT);
    for (const p of [1, 2, 3]) { rig.dsp.song_pos = '1 ' + p + ' 0'; tick(8); }
    stepDown(4); stepUp(4);
    const k = keys();
    assert(k.includes('song_paste=0 320 0 0'), 'the paste: ' + JSON.stringify([k, S.songDlg]));
    cc(COPY, 0); tick();
});

st('⭐⭐ playing: an Undo of a Make unique step is refused before the button turns; an Undo of a resize goes, and the engine\'s refusal reads', () => {
    defer = true;
    menu(0); menuTo('unique'); click(); stepUp(0);
    tick(4); ud++; answer(); tick(12);              /* answered; its step on the button */
    defer = false;
    assert(S.undoJs && S.undoJs.kind === 'song', 'setup: a song step');
    S.playing = true; tick(); take(); S.actionPopupLines = [];
    tap(UNDO); tick(4);
    assert(!keys().includes('song_undo=') && popup() === 'CAN NOT UNDO|TRANSPORT RUNNING', 'undo: ' + popup());
    assert(S.undoJs && S.undoJs.kind === 'song' && !S.redoJs, 'the button turned');
    S.playing = false; tick();
    reset();
    stepDown(0); stepDown(2); stepUp(2); stepUp(0); tick(4); ud++; digest(); tick(12);   /* a resize: its step */
    S.playing = true; tick(); take(); S.actionPopupLines = [];
    refuse.push(18);
    tap(UNDO); tick(12);
    assert(keys().includes('song_undo='), 'a resize\'s Undo held back');
    assert(popup() === 'CAN NOT UNDO|TRANSPORT RUNNING', 'the engine\'s refusal: ' + popup());
});

st('⭐ playing: Make unique and Merge are not offered; Color turns', () => {
    S.playing = true; tick();
    menu(1);
    const ids = r.song.songRegionMenuRows().ids;
    assert(!ids.includes('unique') && !ids.includes('mergenext'), 'offered while playing: ' + ids);
    menuTo('color'); click(); jog(1);
    assert(keys().some((x) => /^song_color=0 /.test(x)), 'Color did not turn while playing');
    click(); stepUp(1);
});

/* ---- Follow: Track View's Seq Follow and its rules -------------------- */

/* the transport as the poll's snapshot says it (the bridge's stop edge) */
const transport = (on) => {
    const v = new Array(65).fill('0');
    v[0] = on ? '1' : '0';
    for (let t = 0; t < 8; t++) v[9 + t] = String(S.trackActiveClip[t] | 0);
    rig.dsp.state_snapshot = v.join(' ');
    tick(8);
};

st('⭐⭐ playing, Follow on: [>] pauses it — the page stays, back on the playhead\'s page too, through a restart; a real stop ends the pause', () => {
    S.seqFollowOn = true; S.followPaused = false;
    transport(true); rig.dsp.song_pos = '1 0 0'; tick(8);
    assert(S.playing && S.songPage === 0, 'setup: page 0');
    tap(RIGHT);
    assert(S.songPage === 1 && S.followPaused, 'paged, paused: ' + [S.songPage, S.followPaused]);
    for (const p of [1, 2, 3, 5]) { rig.dsp.song_pos = '1 ' + p + ' 0'; tick(8); }
    assert(S.songPage === 1, 'Follow undid the page the player chose: ' + S.songPage);
    tap(LEFT);                                       /* back to the playhead's page: still paused */
    rig.dsp.song_pos = '1 260 0'; tick(8);           /* (page 1 at 1 bar a step) */
    assert(S.songPage === 0 && S.followPaused, 'paging back resumed Follow: ' + [S.songPage, S.followPaused]);
    rig.dsp.song_pos = '0 260 0'; tick(8);           /* the song's own stop + start, the transport running on */
    rig.dsp.song_pos = '1 270 0'; tick(8);
    assert(S.songPage === 0 && S.followPaused, 'a restart resumed Follow: ' + [S.songPage, S.followPaused]);
    transport(false); rig.dsp.song_pos = '0 270 0'; tick(8);
    assert(!S.followPaused, 'a real stop kept the pause');
    transport(true); rig.dsp.song_pos = '1 270 0'; tick(8);
    assert(S.songPage === 1, 'Follow did not take the page after the stop: ' + S.songPage);
    transport(false); delete rig.dsp.state_snapshot;
});

st('⭐⭐ Follow off (the shared switch): the page stays while it plays', () => {
    S.seqFollowOn = false; S.followPaused = false;
    S.playing = true; rig.dsp.song_pos = '1 260 0'; tick(8);
    assert(S.songPage === 0, 'followed with Follow off: ' + S.songPage);
    S.seqFollowOn = true; rig.dsp.song_pos = '1 262 0'; tick(8);
    assert(S.songPage === 1, 'did not follow with it on: ' + S.songPage);
});

st('⭐⭐ [>] held + [Play] toggles Follow on the song screen: FOLLOW OFF / ON, the song not started', () => {
    S.seqFollowOn = true; S.followPaused = true;
    rig.writes.length = 0;
    cc(RIGHT, 127); cc(PLAY, 127); cc(PLAY, 0); cc(RIGHT, 0); tick();
    assert(S.seqFollowOn === false && !S.followPaused, 'not toggled off: ' + [S.seqFollowOn, S.followPaused]);
    assert(popup() === 'FOLLOW|OFF', 'popup: ' + popup());
    cc(LEFT, 127); cc(PLAY, 127); cc(PLAY, 0); cc(LEFT, 0); tick();
    assert(S.seqFollowOn === true && popup() === 'FOLLOW|ON', 'not toggled on: ' + popup());
    const w = rig.writes.map(([k, v]) => k + '=' + v).filter((x) => /^(song_play|transport)/.test(x));
    assert(!w.length && !S.playing, 'Play went on: ' + JSON.stringify(w));
    assert(S.songView, 'left the song screen');
});

st('⭐⭐ the Song menu\'s Follow row is the same switch, and turning it ends a pause', () => {
    S.seqFollowOn = true; S.followPaused = true;
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    const l = list();
    assert((S.songDlg && S.songDlg.kind === 'menu') && l && l.rows[0].label === 'Follow' && l.rows[0].value === 'On', 'the row: ' + JSON.stringify(l && l.rows[0]));
    click();
    assert(S.seqFollowOn === false && !S.followPaused, 'not toggled: ' + [S.seqFollowOn, S.followPaused]);
    assert(list().rows[0].value === 'Off', 'the row: ' + JSON.stringify(list().rows[0]));
    click();
    assert(S.seqFollowOn === true, 'not toggled back');
    tap(BACK);
});

st('⭐⭐ the follow glyph in the song header: on, blinking while paused, none when off', () => {
    const hud = () => { const h = frame().filter((x) => x.fam === 'SongOverview').pop(); return h ? h.d.follow : '?'; };
    /* the glyph's pixels: 5 px dark on the filled header, left of its right-hand text */
    const lit = () => {
        const on = [];
        const base = globalThis.set_pixel;
        globalThis.set_pixel = (x, y, v) => { if (y >= 1 && y <= 5 && v === 0) on.push(x); return base(x, y, v); };
        try { frame(); } finally { globalThis.set_pixel = base; }
        return on.length;
    };
    S.seqFollowOn = true; S.followPaused = false; S.flashEighth = false;
    assert(hud() === 'on' && lit() > 0, 'on: ' + hud() + ' ' + lit());
    S.followPaused = true;
    S.flashEighth = false;
    assert(hud() === 'paused' && lit() === 0, 'paused, dark beat: ' + lit());
    S.flashEighth = true;
    assert(lit() > 0, 'paused, lit beat: ' + lit());
    S.seqFollowOn = false;
    assert(hud() === 'off' && lit() === 0, 'off: ' + hud() + ' ' + lit());
    S.seqFollowOn = true; S.followPaused = false;
});

st('⭐⭐ Shift + Record on the song screen does not start Step Record', () => {
    cc(SHIFT, 127); cc(REC, 127); cc(REC, 0); cc(SHIFT, 0); tick(2);
    assert(!S.stepRecActive, 'Step Record started under the song');
    assert(popup() === 'STEP RECORD|NOT IN SONG MODE', popup());
    S.actionPopupLines = [];
});

/* ---- Loop pressed into Track View -------------------------------------- */

st('⭐⭐ Loop held over the Arp Steps page, Back, Loop let go: not left held; Play is the song\'s', () => {
    const bank = S.activeBank;
    S.activeBank = 4;                               /* SEQ ARP */
    cc(JOG_TURN, 1); tick();
    assert(S.stepIntervalMode, 'setup: the jog did not open Arp Steps');
    cc(LOOP, 127); tick();
    tap(BACK);
    assert(!S.stepIntervalMode, 'setup: Back did not close Arp Steps');
    cc(LOOP, 0); tick();
    assert(!S.loopHeld, 'Loop stuck down');
    take();
    tap(PLAY); tick(2);
    const k = rig.writes.length ? keys() : keys();
    assert(k.some((x) => /^song_play=/.test(x)) && !k.some((x) => /restart_at/.test(x)), 'Play: ' + JSON.stringify(k));
    S.activeBank = bank;
    rig.dsp.song_pos = '0 0 0'; tick(8); take();
});

/* ---- 2-bar zoom: the LED and the gesture agree ------------------------- */

st('⭐⭐ 2-bar zoom: Delete + the step whose LED shows B\'s start deletes B, not A', () => {
    reset([[1, 0, 48, 0, 1, [0, N, N, N, N, N, N, N]], [2, 48, 48, 0, 1, [1, N, N, N, N, N, N, N]]]);
    S.songZoom = 32; tick(4);
    const b = r.song.songRegionColor(S.song.sr[1]), led = r.song.songStepColor(1);
    assert(led === b, 'setup: step 2\'s LED is not B\'s start: ' + led);
    S.song.sr[1].color = 17; tick(2);
    cc(DELETE, 127); stepDown(1); stepUp(1); cc(DELETE, 0); tick();
    const k = keys();
    assert(!S.songDlg && k.includes('song_clr=-1 48 96'), 'Delete acted on another region: ' + JSON.stringify([k, S.songDlg]));
    reset();
});

/* ---- a song Undo from Session View ------------------------------------- */

st('⭐⭐ a song Undo pressed in Session View is answered there; back in Song mode nothing says CAN NOT ASSIGN', () => {
    ud++; digest(); tick(8);
    assert(S.undoJs && S.undoJs.kind === 'song', 'setup: a song step');
    tap(NOTE_SESSION); tick(4);
    assert(!S.songView && S.sessionView, 'setup: Session View');
    defer = true; refuse.push(21);
    tap(UNDO); tick(4);
    assert(keys().includes('song_undo='), 'not sent');
    S.actionPopupLines = [];
    answer(); tick(12);
    assert(popup() === 'CAN NOT UNDO|SONG CHANGED', 'the refusal: ' + popup());
    defer = false;
    S.actionPopupLines = [];
    tick(200);
    chord(); tick(12);
    assert(S.songView, 'setup: back in the song');
    assert(!/CAN NOT ASSIGN/.test(popup()), 'a late popup: ' + popup());
    reset();
});

/* ---- an edit with no answer -------------------------------------------- */

st('⭐⭐ an edit never answered says NO ANSWER, and the song is read again; its refusal arriving later says nothing', () => {
    defer = true; refuse.push(21);
    stepDown(0); stepDown(2); stepUp(2); stepUp(0);       /* S1 to 3 bars: no answer comes */
    assert(S.song.sr[0].len === 48, 'setup: resized ' + S.song.sr[0].len);
    S.actionPopupLines = [];
    tick(200);
    assert(popup() === 'CAN NOT RESIZE|NO ANSWER', 'silent: ' + popup());
    assert(S.song.sr[0].len === 32, 'the mirror stayed ahead of the engine: ' + S.song.sr[0].len);
    S.actionPopupLines = [];
    answer(); tick(12);                             /* a refusal, after it was given up on */
    assert(!/CAN NOT ASSIGN/.test(popup()), 'under a title not its own: ' + popup());
    defer = false;
    reset();
});

st('⭐⭐ a locking job queued while no answer can be told apart (the digest unreadable) is given up, and the input let go', () => {
    menu(1); menuTo('unique');
    const d = rig.dsp.song_digest;
    rig.dsp.song_digest = '';                       /* unreadable from here */
    S.song.jseq = -1;                               /* (as after a project switch) */
    click(); stepUp(1);
    assert(r.song.songJobLocked(), 'setup: Make unique holds the input');
    S.actionPopupLines = [];
    tick(200);
    assert(!r.song.songJobLocked(), 'the input stayed held');
    assert(popup() === 'CAN NOT MAKE UNIQUE|NO ANSWER', popup());
    rig.dsp.song_digest = d;
    reset();
});

/* ---- refusals that said nothing ---------------------------------------- */

st('⭐⭐ Delete + a step behind an unanswered edit says TAP AGAIN', () => {
    defer = true;
    stepDown(0); stepDown(2); stepUp(2); stepUp(0); take();
    S.actionPopupLines = [];
    cc(DELETE, 127); stepDown(4); stepUp(4); cc(DELETE, 0); tick();
    assert(popup() === 'CAN NOT DELETE|TAP AGAIN', popup());
    defer = false; while (waiting.length) answer();
    reset();
});

st('⭐⭐ hold an empty step, tap a clip, tap a later step: says how to set its length', () => {
    stepDown(8); note(padFor(0, 0), 100); note(padFor(0, 0), 0); tick(8);
    S.actionPopupLines = [];
    stepDown(10); stepUp(10);
    assert(popup() === 'CAN NOT RESIZE|HOLD THE STEP AGAIN', popup());
    stepUp(8); take();
    reset();
});

st('⭐⭐ a Color turn behind another edit says so', () => {
    defer = true;
    stepDown(0); stepDown(2); stepUp(2); stepUp(0); take();
    menu(4); menuTo('color'); click();
    S.actionPopupLines = [];
    jog(1);
    assert(popup() === 'CAN NOT COLOR|TURN AGAIN', popup());
    click(); stepUp(4);
    defer = false; while (waiting.length) answer();
    reset();
});

st('⭐ engine codes 6 and 8 read (8: the region is linked)', () => {
    refuse.push(6);
    stepDown(0); stepDown(2); stepUp(2); stepUp(0); tick(8);
    assert(popup() === 'CAN NOT RESIZE|PATTERN TOO LONG', '6: ' + popup());
    reset();
    refuse.push(8);
    stepDown(0); stepDown(2); stepUp(2); stepUp(0); tick(8);
    assert(popup() === 'CAN NOT RESIZE|REGION IS LINKED', '8: ' + popup());
    reset();
});

/* ---- the copy source blinks -------------------------------------------- */

st('⭐⭐ the copy source step blinks White and off while Copy is held', () => {
    cc(COPY, 127); stepDown(4); stepUp(4);
    assert(S.copySrc && S.copySrc.start === 64, 'setup: S2 copied');
    const seen = new Set();
    for (let i = 0; i < 60; i++) { tick(); seen.add(r.song.songStepColor(4)); }
    assert(seen.has(hc.White) && seen.has(0) && seen.size === 2, 'not White / off: ' + [...seen]);
    cc(COPY, 0); tick();
});

/* ---- a fired Loop hold whose loop went --------------------------------- */

st('⭐⭐ a fired Loop hold whose loop the engine dropped draws NO LOOP, no throw', () => {
    cc(LOOP, 127); stepDown(0); stepUp(0); stepDown(2); stepUp(2); tick();
    assert(S.songLoopHold && S.songLoopHold.fired, 'setup: fired');
    rev++; dLoop = null; digest(); S.songEditMs = -1e9; tick(8);  /* the engine has no loop */
    assert(!S.song.loopSet, 'setup: the loop went');
    rig.jsErr = '';
    const p = prompt();
    assert(!rig.jsErr, 'threw: ' + rig.jsErr.split('\n')[0]);
    assert(p && p.lines[0] === 'NO LOOP', JSON.stringify(p));
    cc(LOOP, 0); tick(); take();
    reset();
});

/* The engine's clip on track t as both of its answers carry it: its own key
 * and the poll's snapshot (stopped; the region clip editor reads the
 * snapshot, which rides the poll's one read). */
const engineClip = (t, c) => {
    rig.dsp['t' + t + '_active_clip'] = String(c);
    const v = new Array(65).fill('0');
    for (let i = 0; i < 8; i++) v[9 + i] = String(i === t ? c : S.trackActiveClip[i] | 0);
    rig.dsp.state_snapshot = v.join(' ');
};

/* ---- Bake and Resample on a region's copy ------------------------------ */

st('⭐⭐ the region clip editor on a unique region\'s copy: Bake clip... and Resample clip... say they can not', () => {
    reset([[1, 0, 32, 1, 1, [N, N, N, N, N, N, N, N]]]);
    S.song.sr[0].id = 1;
    engineClip(0, 17);
    menu(0); menuTo('edit'); click(); stepUp(0); tick(12);
    assert(S.songClipEd && S.trackActiveClip[0] === 17, 'setup: the editor on the copy ' + S.trackActiveClip[0]);
    for (const [at, verb] of [[0, 'BAKE'], [1, 'RESAMPLE']]) {
        tap(SAMPLE); tick();
        assert(S.sampleMenu, 'setup: the Sample menu');
        jog(at); S.actionPopupLines = [];
        click();
        assert(!S.confirmBake && !S.confirmResample && !S.sampleMenu, verb + ': opened ' + JSON.stringify([S.confirmBake, S.confirmResample]));
        assert(popup() === 'CAN NOT ' + verb + '|IN A UNIQUE REGION', verb + ': ' + popup());
    }
    tap(BACK); tick(4);
    if (!S.songView) chord();
    delete rig.dsp.t0_active_clip; delete rig.dsp.state_snapshot;
    reset();
});

/* ---- a hidden row, stopped: no read per track per poll ----------------- */

st('⭐⭐ stopped, tracks on hidden rows: no tN_active_clip read per poll; the poll\'s snapshot moves them', () => {
    for (let t = 0; t < 8; t++) S.trackActiveClip[t] = 17;
    clipReads = 0;
    tick(40);
    assert(clipReads === 0, clipReads + ' reads in 10 polls');
    const v = new Array(65).fill('0');
    for (let t = 0; t < 8; t++) v[9 + t] = '17';
    v[9 + 3] = '2';                                 /* track 4 let go of its row */
    rig.dsp.state_snapshot = v.join(' ');
    tick(12);
    assert(S.trackActiveClip[3] === 2 && S.trackActiveClip[0] === 17, 'not followed: ' + S.trackActiveClip.slice(0, 8));
    assert(clipReads === 0, clipReads + ' reads');
    delete rig.dsp.state_snapshot;
    for (let t = 0; t < 8; t++) S.trackActiveClip[t] = 0;
    tick(4);
});

/* ---- a take's and a Capture's answers (song_ms: rec_seq, rec_err) ------ */

{
    let rseq = 7;
    const ms = (err) => { rseq++; rig.dsp.song_ms = '0 0 0 1 ' + rseq + ' ' + err; tick(8); };
    S.actionPopupLines = [];
    rig.dsp.song_ms = '0 0 0 1 ' + rseq + ' 24'; tick(8);
    const firstRead = popup();
    const armed = () => {
        chord(); assert(!S.songView, 'setup: Track View');
        S.playing = true; tick(); rig.writes.length = 0; S.actionPopupLines = [];
        tap(REC);
        assert(S.recordArmed && rig.writes.some(([k, v]) => k === 't0_recording' && v === '1'), 'setup: Record armed');
        rig.writes.length = 0;
    };
    const after = () => { S.playing = false; tick(); };

    st('⭐⭐ the first song_ms read says nothing of a take ended before', () => {
        assert(firstRead === '', 'popup: ' + firstRead);
    });

    st('⭐⭐ the song ended the take at its region\'s edge: Record off here too, TAKE ENDED', () => {
        armed();
        ms(24);
        assert(!S.recordArmed, 'still armed');
        assert(popup() === 'TAKE ENDED|END OF REGION', 'popup: ' + popup());
        after();
    });

    st('⭐⭐ Record on a linked region refused: disarmed, CAN NOT RECORD / REGION IS LINKED', () => {
        armed();
        ms(8);
        assert(!S.recordArmed, 'still armed');
        assert(popup() === 'CAN NOT RECORD|REGION IS LINKED', 'popup: ' + popup());
        after();
    });

    st('⭐⭐ a Capture refused: on a copy not playing, and on a linked region', () => {
        S.actionPopupLines = [];
        ms(25);
        assert(popup() === 'CAN NOT CAPTURE|REGION NOT PLAYING', 'idle copy: ' + popup());
        S.actionPopupLines = [];
        ms(8);
        assert(popup() === 'CAN NOT CAPTURE|REGION IS LINKED', 'linked: ' + popup());
        S.actionPopupLines = [];
        tick(8);
        assert(popup() === '', 'said again with rec_seq unmoved: ' + popup());
    });
}

finish('test_song_review_ui');
}
main();
