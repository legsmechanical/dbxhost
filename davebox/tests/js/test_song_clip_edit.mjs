/* tests/js/test_song_clip_edit.mjs — Edit region clips (Josh, 2026-12-01),
 * through the real dispatch: the region menu's first row; on a linked track
 * a prompt (Edit linked clip / Make unique first — only the first while the
 * transport runs); a unique region's copy opens at once; a track with no clip
 * in the region says so. Open: Track View (the song screen gone), the engine
 * told (song_aud = the region, song_edit = track + region), the track's clip
 * read back while stopped; Play plays the region from its start (a plain Play
 * while playing is the ordinary Stop); opened while playing it jumps there;
 * another track opens its own clip in the region; Rec overdubs there (stopped:
 * the count-in; playing: a punch-in) while the song screen still says no; Back returns
 * to the song screen (the engine let go, a playing song plays on);
 * Shift + Note/Session returns too, keeping the clip world's view;
 * Note/Session goes to Session View and closes it. */
import { rig, bootSong, step, assert, finish, SHIFT, JOG, JOG_TURN, BACK, NOTE_SESSION, LOOP as LOOP_B } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, tick, chord, frame, list, stepDown, stepUp, take, note, padFor } = r;

let rev = 1, seq = 1;
const digest = (lenSteps, o) => {
    o = o || {};
    rig.dsp.song_digest = [rev, lenSteps, 0, 0, 0, 0, 0, o.err || 0, seq].join(' ') + '|';
};
const ANSWERED = /^song_(link|link_row|len|clr|ins|rm|unique|split|paste|new|blank)$/;
const waiting = [], refuse = [];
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
/* S1: Session row 1 on tracks 1-3, bars 1-2 · U2: unique, tracks 1-2, bars 5-6 */
const SONG = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 1, 3, [N, N, N, N, N, N, N, N]]];
const reset = () => { S.songZoom = 16; S.songPage = 0; regions(SONG); rev++; digest(96); settle(); take(); S.actionPopupLines = []; };
const HOLD = 30, PLAY = 85, REC = 86;
const jog = (n) => { for (let i = 0; i < Math.abs(n); i++) cc(JOG_TURN, n > 0 ? 1 : 127); tick(); };
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
const tap = (c) => { cc(c, 127); cc(c, 0); tick(); };
const headerText = () => { const h = frame().filter((x) => x.fam === 'KitHeader').pop(); return h ? h.d.text : null; };
const labels = () => { const l = list(); return l ? l.rows.map((x) => x.label).join(',') : null; };
const keys = () => take().map(([k, v]) => k + '=' + v);
const popup = () => S.actionPopupLines.join('|');
/* hold a step past the threshold: its region's menu, on its first row */
const menu = (k) => { stepDown(k); tick(HOLD); assert(S.songHeld && S.songHeld.menu && list(), 'setup: no menu'); };
/* back to the song screen, whatever is open */
const home = () => {
    if (S.songClipEd) { tap(BACK); }
    if (!S.songView) chord();
    S.playing = false; S.activeTrack = 0; tick(2);
    reset();
};

for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
regions([]); digest(0);
S.sessionView = false; tick(2);
chord();
assert(S.songView, 'setup: the song world');
reset();

step('⭐⭐ the region menu opens on Edit region clips; on a linked track it asks (Edit linked clip / Make unique first); Back cancels', () => {
    menu(1);
    assert(list().sel === 0 && labels().split(',')[0] === 'Edit region clips', 'first row: ' + labels());
    click(); stepUp(1);
    assert(S.songDlg && S.songDlg.kind === 'editlink', 'no prompt');
    assert(headerText() === 'T1 CLIP IS LINKED', 'header ' + headerText());
    assert(labels() === 'Edit linked clip,Make unique first', 'rows ' + labels());
    jog(3);
    assert(list().sel === 1, 'past the last row: ' + list().sel);
    tap(BACK);
    assert(!S.songDlg && S.songView && !S.songClipEd && !keys().length, 'Back did something');
    reset();
});

/* The engine's clip on track t as both of its answers carry it: its own key
 * and the poll's snapshot (stopped; the region clip editor reads the
 * snapshot, which rides the poll's one read). */
let clipReads = 0;                                  /* single reads of a track's active clip */
{
    const base = globalThis.host_module_get_param;
    globalThis.host_module_get_param = (k) => { if (/^t\d_active_clip$/.test(k)) clipReads++; return base(k); };
}
const engineClip = (t, c) => {
    rig.dsp['t' + t + '_active_clip'] = String(c);
    const v = new Array(65).fill('0');
    for (let i = 0; i < 8; i++) v[9 + i] = String(i === t ? c : S.trackActiveClip[i] | 0);
    rig.dsp.state_snapshot = v.join(' ');
};

step('⭐⭐ Edit linked clip: Track View on the clip, the engine told; stopped, the clip read back off the poll snapshot (no read of its own)', () => {
    rig.dsp.t0_active_clip = '0';
    S.trackActiveClip[0] = 5;
    engineClip(0, 0);
    menu(1); click(); stepUp(1);
    click();                                        /* Edit linked clip */
    assert(S.songClipEd && !S.songView && !S.sessionView, 'not in the editor');
    const k = keys();
    assert(k.includes('song_aud=0 32') && k.includes('song_edit=0 1') && !k.some((x) => /^song_play/.test(x)), 'keys ' + JSON.stringify(k));
    assert(popup() === 'EDIT S1|T1 LINKED', popup());
    clipReads = 0;
    tick(8);
    assert(S.trackActiveClip[0] === 0, 'the clip the engine put the track on was not read: ' + S.trackActiveClip[0]);
    assert(clipReads === 0, clipReads + ' reads of its own (the poll\'s snapshot carries the clip)');
    delete rig.dsp.state_snapshot;
});

step('⭐⭐ Play in the editor: the region from its start; a plain Play while it plays is the ordinary Stop', () => {
    take();
    tap(PLAY);
    assert(keys().includes('song_play=0'), 'Play did not play the region');
    S.playing = true; tick();
    tap(PLAY);
    const k = keys();
    assert(!k.some((x) => /^song_play/.test(x)), 'a Play while playing restarted the region: ' + JSON.stringify(k));
    S.playing = false; tick();
    take();
});

step('⭐⭐ Shift + Play or Loop + Play while it plays: the region from its start again; after a stop the clip is read again', () => {
    S.playing = true; tick(); take();
    cc(SHIFT, 127); tap(PLAY); cc(SHIFT, 0); tick();
    assert(keys().includes('song_play=0'), 'Shift + Play did not restart the region');
    cc(LOOP_B, 127); tap(PLAY); cc(LOOP_B, 0); tick();
    assert(keys().includes('song_play=0'), 'Loop + Play did not restart the region');
    engineClip(0, 2);                               /* where the engine put the track after the stop */
    S.playing = false; tick(8);
    assert(S.trackActiveClip[0] === 2, 'the clip was not read again after the stop: ' + S.trackActiveClip[0]);
    rig.dsp.t0_active_clip = '0'; S.trackActiveClip[0] = 0; delete rig.dsp.state_snapshot;
    take();
});

step('⭐⭐ a held Note/Session ends the editor as a tap does: Session View, kept after the release', () => {
    take();
    cc(NOTE_SESSION, 127); tick(60);                /* held past the tap time */
    assert(S.sessionView && !S.songClipEd && keys().includes('song_aud=-1'), 'the hold did not end the editor');
    cc(NOTE_SESSION, 0); tick(4);
    assert(S.sessionView && !S.songClipEd, 'the release went back to Track View (or reopened the editor)');
    S.sessionView = false; tick(2);
    chord();
    reset();
    menu(1); click(); stepUp(1); click(); tick(8); take();   /* the editor again, for what follows */
    assert(S.songClipEd && S.songClipEd.t === 0, 'setup: the editor did not reopen');
});

step('⭐⭐ another track: a linked clip asks first (Edit linked clip, or Back to the track before); one with no clip there says so', () => {
    S.activeTrack = 2; tick(8);
    assert(S.songDlg && S.songDlg.inEd && !keys().some((x) => /^song_edit/.test(x)), 'a linked track opened without asking');
    assert(headerText() === 'T3 CLIP IS LINKED' && labels() === 'Edit linked clip', 'the prompt over the editor: ' + headerText() + ' / ' + labels());
    click();
    assert(!S.songDlg && keys().includes('song_edit=2 1'), 'Edit linked clip did not open its clip');
    S.activeTrack = 0; tick(8);                     /* back to T1: agreed already, no prompt */
    assert(!S.songDlg && keys().includes('song_edit=0 1'), 'an agreed track asked again');
    S.activeTrack = 1; tick(8);                     /* T2, linked: asked; Back returns to T1 */
    assert(S.songDlg && S.songDlg.t === 1, 'T2 did not ask');
    tap(BACK);
    assert(!S.songDlg && S.activeTrack === 0 && S.songClipEd && !keys().some((x) => x === 'song_edit=1 1'), 'Back did not return to T1: ' + S.activeTrack);
    S.activeTrack = 5; tick(8);
    assert(!keys().some((x) => /^song_edit/.test(x)) && popup() === 'NO CLIP IN REGION', 'a track with no clip: ' + popup());
    S.activeTrack = 0; tick(8); take();
});

step('⭐⭐ Overdub: Rec in the editor — stopped, the count-in for the editor\'s track (the engine starts the region); Rec again cancels it; playing, a punch-in', () => {
    S.actionPopupLines = [];
    rig.writes.length = 0;
    tap(REC);
    let ws = rig.writes.map(([a, b]) => a + '=' + b);
    assert(S.recordArmed && S.recordCountingIn && ws.includes('record_count_in=0'), 'stopped: no count-in: ' + JSON.stringify(ws) + ' ' + popup());
    assert(popup() !== 'CAN NOT RECORD|OPEN A REGION FIRST', 'the song screen\'s refusal in the editor');
    tap(REC);                                       /* Rec again during the count-in: cancelled */
    assert(!S.recordArmed, 'the count-in was not cancelled');
    S.playing = true; tick();
    rig.writes.length = 0;
    const keepNE = S.clipNonEmpty[0][S.trackActiveClip[0]];
    S.clipNonEmpty[0][S.trackActiveClip[0]] = false;     /* (an emptied clip: Track View would grow it) */
    tap(REC);
    S.clipNonEmpty[0][S.trackActiveClip[0]] = keepNE;
    ws = rig.writes.map(([a, b]) => a + '=' + b);
    assert(S.recordArmed && ws.includes('t0_recording=1'), 'playing: no punch-in: ' + JSON.stringify(ws));
    assert(!S.clipAdaptiveMode[0][S.trackActiveClip[0]], 'a punch-in in the editor turned on a growing clip');
    /* (a stop disarms through the transport poll, which this rig does not feed) */
    S.recordArmed = false; S.recordArmedTrack = -1; S.playing = false; tick(4);
    take();
});

step('⭐⭐ Shift + Rec in the editor is Step Record, into the clip it opened; again, or Back, leaves it', () => {
    take(); S.actionPopupLines = []; rig.writes.length = 0;
    const c = S.trackActiveClip[0];
    cc(SHIFT, 127); tap(REC); cc(SHIFT, 0); tick();
    const ws = rig.writes.map(([a, b]) => a + '=' + b);
    assert(S.stepRecActive && popup().startsWith('STEP REC') && !S.mergeNoticePending, 'Shift + Rec: ' + popup());
    assert(ws.includes('t0_c' + c + '_undo_checkpoint=1'), 'not the editor\'s clip (' + c + '): ' + JSON.stringify(ws));
    cc(SHIFT, 127); tap(REC); cc(SHIFT, 0); tick();
    assert(!S.stepRecActive, 'Shift + Rec again did not leave Step Record');
    cc(SHIFT, 127); tap(REC); cc(SHIFT, 0); tick();
    tap(BACK);
    assert(!S.stepRecActive && S.songClipEd, 'Back: leaves Step Record, the editor stays');
    /* Record leaves Step Record even on a track with no clip in the region */
    cc(SHIFT, 127); tap(REC); cc(SHIFT, 0); tick();
    S.activeTrack = 5; tick(8); S.actionPopupLines = [];
    tap(REC);
    assert(!S.stepRecActive && popup() !== 'NO CLIP IN REGION', 'Record on a track with no clip kept Step Record: ' + popup());
    S.activeTrack = 0; tick(8);
    take();
});

step('⭐⭐ Rec in the editor refuses: a track with no clip in the region (Shift + Rec too); Back during a count-in ends it', () => {
    take(); S.actionPopupLines = [];
    S.activeTrack = 5; tick(8); S.actionPopupLines = []; rig.writes.length = 0;
    tap(REC);
    assert(popup() === 'NO CLIP IN REGION' && !S.recordArmed && !rig.writes.some(([k]) => k === 'record_count_in'), 'no clip: ' + popup());
    S.actionPopupLines = [];
    cc(SHIFT, 127); tap(REC); cc(SHIFT, 0); tick();
    assert(popup() === 'NO CLIP IN REGION' && !S.stepRecActive, 'no clip, Shift + Rec: ' + popup());
    S.activeTrack = 0; tick(8); take();
    /* Back while counting in: the take ends with the editor */
    tap(REC);
    assert(S.recordCountingIn, 'setup: counting in');
    rig.writes.length = 0;
    tap(BACK);
    const ws = rig.writes.map(([a, b]) => a + '=' + b);
    assert(!S.recordArmed && !S.recordCountingIn && ws.includes('record_count_in_cancel=1') && S.songView, 'Back during the count-in: ' + JSON.stringify(ws));
    take();
});

step('⭐ Audio on a unique copy: Rec is the input take\'s (ui_audio_rec), not a note take', () => {
    const keep = S.trackPadMode[0];
    menu(4); click(); stepUp(4); take();          /* U2: T1's own copy */
    S.trackPadMode[0] = 3; S.actionPopupLines = []; rig.writes.length = 0;
    const c = S.trackActiveClip[0], dir = rig.dsp.t0_au_dir;
    rig.dsp['t0_au_rec_ask_' + c] = '0 1 768'; rig.dsp.t0_au_dir = '/p'; rig.dsp.t0_au_rec = '1 0 ' + c + ' 0 0 0 0 0';
    globalThis.host_speaker_active = () => false; globalThis.host_line_in_connected = () => true;
    tap(REC); tick();
    assert(rig.writes.some(([k, v]) => k === 't0_au_rec_arm' && v.startsWith(c + ' ')) && rig.writes.some(([k]) => k === 'record_count_in') && !rig.writes.some(([k]) => k === 't0_recording'), 'Audio on a copy: ' + popup() + JSON.stringify(rig.writes));
    tap(REC); S.auRec = null; tick();
    delete rig.dsp['t0_au_rec_ask_' + c]; delete rig.dsp.t0_au_rec; rig.dsp.t0_au_dir = dir;
    S.trackPadMode[0] = keep;
    tap(BACK); take();
    reset();
    menu(1); click(); stepUp(1); click(); take();   /* back into S1 for the next step, as before */
});

step('⭐⭐ Back: the song screen again, the engine let go', () => {
    take();
    tap(BACK);
    assert(!S.songClipEd && S.songView, 'Back did not return to the song');
    const k = keys();
    assert(k.includes('song_edit=0 0') && k.includes('song_aud=-1'), 'keys ' + JSON.stringify(k));
    reset();
});

step('⭐⭐ a region whose id is not in yet (an edit unanswered) is not opened: TAP AGAIN', () => {
    S.song.sr[0].id = -1;
    menu(1); click(); stepUp(1);
    assert(!S.songClipEd && !S.songDlg && popup() === 'CAN NOT EDIT|TAP AGAIN', popup());
    assert(!keys().some((x) => /^song_(edit|aud)/.test(x)), 'it told the engine');
    reset();
});

step('⭐⭐ a unique region opens its copy at once (no prompt); Back while playing keeps playing', () => {
    menu(4); click(); stepUp(4);
    assert(S.songClipEd && !S.songDlg, 'a unique region asked');
    let k = keys();
    assert(k.includes('song_aud=64 96') && k.includes('song_edit=0 2'), 'keys ' + JSON.stringify(k));
    assert(popup() === 'EDIT U2|T1', popup());
    S.playing = true; tick();
    rig.writes.length = 0;
    tap(BACK);
    const ws = rig.writes.map(([a, b]) => a + '=' + b);
    assert(!ws.some((x) => /^transport=/.test(x)) && ws.includes('song_edit=0 0'), 'leaving the editor stopped the song: ' + JSON.stringify(ws));
    k = keys();
    assert(S.songView && S.playing && k.includes('song_aud=-1'), 'Back while playing: ' + JSON.stringify(k));
    home();
});

step('⭐⭐ a track with no clip in the region: a card, no editor', () => {
    S.activeTrack = 4; tick();
    menu(1); click(); stepUp(1);
    assert(!S.songClipEd && !S.songDlg && popup() === 'NO CLIP IN REGION', popup());
    assert(!keys().some((x) => /^song_(edit|aud)/.test(x)), 'it told the engine');
    S.activeTrack = 0; tick();
    reset();
});

step('⭐⭐ while the transport runs: only Edit linked clip, and opening jumps the song to the region', () => {
    S.playing = true; tick();
    menu(1); click(); stepUp(1);
    assert(S.songDlg && labels() === 'Edit linked clip', 'playing rows ' + labels());
    click();
    const k = keys();
    assert(S.songClipEd && k.includes('song_aud=0 32') && k.includes('song_play=0'), 'it did not jump: ' + JSON.stringify(k));
    home();
});

step('⭐⭐ the prompt answers for the track it asked about; Make unique first refused: no editor', () => {
    S.activeTrack = 1; tick(8);
    menu(1); click(); stepUp(1);
    S.activeTrack = 0;                             /* (the track changed under the prompt) */
    click();
    assert(S.songClipEd && keys().includes('song_edit=1 1'), 'not the prompt\'s track');
    home();
    refuse.push(4);
    menu(1); click(); stepUp(1);
    jog(1); click(); tick(8);
    assert(!S.songClipEd && S.songView, 'a refused Make unique opened the editor');
    reset();
});

step('⭐⭐ Make unique first: the region made unique, then its copy opens', () => {
    defer = true;
    menu(1); click(); stepUp(1);
    jog(1); click();                                /* Make unique first */
    assert(!S.songClipEd && keys().includes('song_unique=0'), 'not made unique first');
    defer = false;
    answer(); tick(8);
    const k = keys();
    assert(S.songClipEd && S.songClipEd.id === 1 && k.includes('song_edit=0 1'), 'the copy did not open after: ' + JSON.stringify(k));
    home();
});

step('⭐ Shift + Note/Session in the editor: back to the song, the clip world\'s view kept; Note/Session: Session View, closed', () => {
    const keep = S.clipWorldSession;
    menu(4); click(); stepUp(4); take();
    chord();
    assert(S.songView && !S.songClipEd && S.clipWorldSession === keep, 'Shift + Note/Session: ' + [S.songView, !!S.songClipEd, S.clipWorldSession]);
    assert(keys().includes('song_edit=0 0'), 'the engine was not let go');
    menu(4); click(); stepUp(4); take();
    tap(NOTE_SESSION); tick(4);
    assert(S.sessionView && !S.songView && !S.songClipEd && keys().includes('song_aud=-1'), 'Note/Session');
    S.sessionView = false; tick(2);
    chord();
    reset();
});

/* a side button in Track View is Session row S.sceneRow + (3 - idx), CC 40 + idx */
const side = (row) => { S.sceneRow = 0; tap(40 + 3 - row); tick(9); };   /* (the send waits for a fresh answer count: two polls) */
/* a switch: asked, then the same button again */
const sw = (row) => { side(row); assert(S.songDlg && S.songDlg.kind === 'assign' && S.songDlg.row === row, 'no prompt for row ' + row); side(row); };
const promptLines = () => { const h = frame().filter((x) => x.fam === 'KitPrompt').pop(); return h ? h.d.lines.join('|') : null; };

step('⭐⭐ a side button in the editor asks first: what the switch means, nothing written; Back cancels; another button asks about its clip; a modified press or a click is no answer', () => {
    menu(1); click(); stepUp(1); click(); take();   /* S1, T1 linked to A */
    side(2);
    assert(S.songDlg && S.songDlg.kind === 'assign' && !keys().length, 'the first press wrote or did not ask');
    assert(headerText() === 'T1 -> CLIP C' && promptLines() === 'SHARED WITH SESSION|PRESS AGAIN TO SWITCH', 'prompt: ' + headerText() + ' / ' + promptLines());
    const seen = new Set(), realNow = Date.now, keepFollow = S.clockFollowTicks;
    S.clockFollowTicks = false;
    for (const ms of [0, 220, 440, 660]) { Date.now = () => 1e6 + ms; tick(4); seen.add(rig.btn.get(40 + 3 - 2)); }
    Date.now = realNow; S.clockFollowTicks = keepFollow;
    assert(seen.size === 2, 'the asked-about button does not blink: ' + [...seen]);
    tap(BACK);
    assert(!S.songDlg && S.songClipEd && !keys().length && S.songClipEd.t === 0, 'Back did not just cancel');
    side(2); side(1);                               /* another button: asked about clip B */
    assert(S.songDlg && S.songDlg.row === 1 && !keys().length && headerText() === 'T1 -> CLIP B', 'another button: ' + headerText());
    click();                                        /* the jog click is no answer (nor a Delete) */
    assert(S.songDlg && S.songDlg.kind === 'assign' && !keys().length && S.song.sr.length === 2, 'a click acted: ' + JSON.stringify(keys()));
    cc(119, 127); side(1); cc(119, 0); tick();     /* Delete held */
    assert(!S.songDlg && !keys().some((x) => /^song_link/.test(x)), 'Delete + the button switched');
    take();
    home();
});

step('⭐⭐ under the prompt: a Loop held across it is let go; Mute + the button cancels; Shift + top or bottom scrolls; the button already on does nothing', () => {
    menu(1); click(); stepUp(1); click(); take();   /* S1, T1 linked to A */
    cc(LOOP_B, 127); tick();
    side(2);
    cc(LOOP_B, 0); tick();
    assert(!S.loopHeld, 'Loop stayed held under the prompt');
    tap(BACK);
    assert(!S.songDlg && !S.loopHeld, 'after Back: ' + S.loopHeld);
    side(2);
    cc(88, 127); side(2); cc(88, 0); tick();
    assert(!S.songDlg && !keys().some((x) => /^song_link/.test(x)), 'Mute + the button switched');
    side(2);
    cc(SHIFT, 127); S.sceneRow = 0; tap(40); cc(SHIFT, 0); tick();
    assert(!S.songDlg && S.sceneRow === 1 && !keys().some((x) => /^song_link/.test(x)), 'Shift + bottom: row ' + S.sceneRow);
    S.sceneRow = 0;
    side(2); S.actionPopupLines = []; side(0);     /* another button onto the clip it has: nothing at all */
    assert(!S.songDlg && popup() === '' && !keys().length, 'onto the clip it has: ' + popup());
    take();
    home();
});

step('⭐⭐ the same button again switches: linked, the link (no Session launch), then the editor on it', () => {
    menu(1); click(); stepUp(1); click(); take();   /* S1, T1 linked to A */
    S.actionPopupLines = [];
    defer = true;
    sw(1);                                          /* clip B */
    let k = keys();
    assert(k.includes('song_link=0 0 1 1') && !k.some((x) => /launch_clip/.test(x)), 'not the link: ' + JSON.stringify(k));
    assert(!k.some((x) => /^song_edit/.test(x)), 'the editor moved before the link was in');
    side(2);                                        /* one edit at a time: the input waits */
    assert(!keys().length && !S.songDlg, 'a press while switching wrote or asked');
    defer = false; answer(); tick(8);
    k = keys();
    assert(k.includes('song_edit=0 1'), 'the editor was not put on the new clip: ' + JSON.stringify(k));
    assert(popup() === 'T1 -> CLIP B|IN REGION S1', popup());
    { const v = rig.btn.get(40 + 3 - 1); tick(30); assert(rig.btn.get(40 + 3 - 1) === v, 'the button still blinks after the switch'); }
    assert(S.song.sr[0].slot[0] === 1 && S.songClipEd.ok.includes(0), 'the mirror: ' + S.song.sr[0].slot);
    S.actionPopupLines = [];
    side(1);
    assert(!keys().length && !S.songDlg && popup() === '', 'the clip it has: ' + popup());
    S.clipNonEmpty[0][3] = false; S.sceneRow = 0;   /* an empty clip: asked, then switched — one to fill */
    side(3);
    assert(S.songDlg && S.songDlg.row === 3 && headerText() === 'T1 -> CLIP D' && !keys().length, 'an empty clip: ' + popup());
    side(3); tick(8);
    k = keys();
    assert(k.includes('song_link=0 0 3 1') && k.includes('song_edit=0 1') && S.song.sr[0].slot[0] === 3, 'an empty clip: ' + JSON.stringify(k));
    S.clipNonEmpty[0][3] = true;
    refuse.push(1);
    sw(2); tick(8);
    k = keys();
    assert(popup() === 'CAN NOT SWITCH|SONG FULL|NO MEMORY' && !k.some((x) => /^song_edit/.test(x)), 'a refusal: ' + popup() + ' ' + JSON.stringify(k));
    assert(S.song.sr[0].slot[0] === 3, 'a refusal moved the mirror');
    home();
});

step('⭐⭐ a track with no clip in the region takes one from a side button; a unique region takes none (its buttons dark)', () => {
    S.activeTrack = 5; tick();
    menu(1); click(); stepUp(1);
    assert(!S.songClipEd, 'setup: T6 has no clip in S1');
    S.activeTrack = 0; tick();
    menu(1); click(); stepUp(1); click(); take();
    S.activeTrack = 5; tick(8); take(); S.actionPopupLines = [];
    side(0);
    assert(headerText() === 'T6 -> CLIP A' && promptLines().startsWith('SHARED WITH SESSION'), 'T6 prompt: ' + promptLines());
    side(0); tick(8);
    let k = keys();
    assert(k.includes('song_link=0 5 0 1') && k.includes('song_edit=5 1') && (S.song.sr[0].tracks >> 5) & 1, 'T6: ' + JSON.stringify(k));
    assert(S.songClipEd.ok.includes(5) && !S.songDlg, 'T6 is asked about the clip it chose');
    S.activeTrack = 0; tick(8);
    home();
    menu(4); click(); stepUp(4); take(); S.actionPopupLines = [];   /* U2, T1's own copy */
    tick(4);
    assert([40, 41, 42, 43].every((c) => !rig.btn.get(c)), 'a unique region\'s side buttons are lit: ' + [40, 41, 42, 43].map((c) => rig.btn.get(c)));
    side(2);
    assert(!S.songDlg && !keys().length && !popup(), 'a unique region took a Session clip: ' + JSON.stringify([S.songDlg, keys(), popup()]));
    S.activeTrack = 4; tick(8); take();            /* T5: no copy in U2 */
    side(1);
    assert(!S.songDlg && !keys().length, 'a unique region took a Session clip for a track not in it');
    S.activeTrack = 0; tick(8);
    /* with a modifier held too, or a take armed: still nothing, and no popup */
    const quiet = (what) => {
        S.actionPopupLines = [];
        const ws = rig.writes.length;
        side(2);
        assert(!S.songDlg && !S.copySrc && rig.writes.length === ws && !popup(),
               what + ': ' + JSON.stringify([S.songDlg, S.copySrc, rig.writes.slice(ws), popup()]));
    };
    S.deleteHeld = true; quiet('Delete + a dark button'); S.deleteHeld = false;
    S.shiftHeld = true; S.deleteHeld = true; quiet('Shift+Delete + a dark button'); S.shiftHeld = false; S.deleteHeld = false;
    S.copyHeld = true; quiet('Copy + a dark button'); S.copyHeld = false;
    S.recordArmed = true; quiet('armed + a dark button'); S.recordArmed = false;
    tick(4);
    home();
});

step('⭐⭐ an answer count that moved while the editor was not reading is not taken for the assign\'s answer', () => {
    menu(1); click(); stepUp(1); click(); take();   /* S1, T1 */
    seq++; digest(96);                              /* a job finished, unread by the editor */
    defer = true;
    sw(2); tick(8);
    let k = keys();
    assert(k.includes('song_link=0 0 2 1') && !k.some((x) => /^song_edit/.test(x)), 'an old count was taken as the answer: ' + JSON.stringify(k));
    assert(S.song.sr[0].slot[0] !== 2, 'the mirror moved before the answer');
    defer = false; answer(); tick(8);
    assert(keys().includes('song_edit=0 1') && S.song.sr[0].slot[0] === 2, 'the real answer was not read');
    home();
});

step('⭐⭐ while it plays: the link, then the editor on it; a track change meanwhile is not moved back; recording refuses', () => {
    menu(1); click(); stepUp(1); click(); take();
    S.playing = true; tick(); take();
    sw(1); tick(8);
    let k = keys();
    assert(k.includes('song_link=0 0 1 1') && k.includes('song_edit=0 1') && !k.some((x) => /launch_clip/.test(x)), 'playing: ' + JSON.stringify(k));
    S.playing = false; tick(8); take();
    defer = true;
    sw(0);
    S.activeTrack = 2; tick(8); take();             /* T3 (linked: the prompt) while it is in flight */
    defer = false; answer(); tick(8);
    k = keys();
    assert(!k.includes('song_edit=0 1') && S.songClipEd.t === 2, 'the answer moved the editor back to T1: ' + JSON.stringify(k));
    if (S.songDlg) tap(BACK);
    S.activeTrack = 0; tick(8); take();
    tap(REC);
    assert(S.recordArmed, 'setup: armed');
    S.actionPopupLines = [];
    side(2);
    assert(popup() === 'NOT WHILE RECORDING' && !S.songDlg && !keys().some((x) => /^song_link/.test(x)), 'armed: ' + popup());
    tap(REC);
    home();
});

step('⭐ the editor closed while its assign is in flight: the answer is still read (no NO ANSWER)', () => {
    menu(1); click(); stepUp(1); click(); take();
    defer = true;
    sw(2);
    S.sessionView = true; tick(4);                  /* Note/Session: the editor ends */
    assert(!S.songClipEd, 'setup: closed');
    defer = false; answer(); tick(8);
    S.actionPopupLines = [];
    tick(200);
    assert(popup() !== 'CAN NOT SWITCH|NO ANSWER', 'the answer went unread');
    S.sessionView = false; tick(2);
    chord();
    reset();
});

/* ---- empty unique regions (Josh, 2026-12-02) ---- */
const srAt = (p) => S.song.sr.find((w) => w.start === p);

step('⭐⭐ hold an empty step + tap a later one: an empty unique region to where that step ends; the hold is then its own', () => {
    home(); take(); S.actionPopupLines = [];
    assert(S.songZoom === 16 && !srAt(32), 'setup: steps are bars, 32 is empty');
    stepDown(2); tick(2);
    stepDown(3); stepUp(3);
    let k = keys();
    assert(k.includes('song_new=32 32'), 'not made: ' + JSON.stringify(k));
    const w = srAt(32);
    assert(w && w.len === 32 && w.flags === 5 && w.tracks === 0, 'the mirror: ' + JSON.stringify(w));
    assert(popup() === 'EMPTY REGION|2 BARS', popup());
    assert(S.songHeld && S.songHeld.rs === 32, 'the hold is not the new region\'s');
    stepDown(2 + 0); stepUp(3);                     /* (a second tap on the same step: nothing new) */
    assert(!keys().some((x) => /^song_new/.test(x)), 'a second region from one hold');
    stepUp(2); tick(2);
    reset();
});

step('⭐⭐ an empty region stops at the next one; none once a clip went in with the hold; none from a step before', () => {
    home(); take(); S.actionPopupLines = [];
    stepDown(2); tick(2);
    stepDown(5); stepUp(5);                         /* to the end of bar 6, past U2's start at bar 5 */
    { const kk = keys(); assert(kk.includes('song_new=32 32') && popup() === 'EMPTY TO NEXT|2 BARS', 'cut: ' + popup() + ' ' + JSON.stringify(kk) + ' held ' + JSON.stringify(S.songHeld && { rs: S.songHeld.rs, isNew: S.songHeld.isNew, b: S.songHeld.b })); }
    stepUp(2); tick(2);
    reset(); take();
    stepDown(6); tick(2);                           /* a clip first: that hold makes a linked region */
    note(padFor(0, 0), 100); note(padFor(0, 0), 0); tick(2);
    take();
    stepDown(7); stepUp(7);
    assert(!keys().some((x) => /^song_new/.test(x)), 'an empty region after a clip went in');
    stepUp(6); tick(2);
    reset(); take();
    defer = true;                                   /* an edit still on its way: no empty region meanwhile */
    stepDown(2); tick(2); stepDown(3); stepUp(3); stepUp(2); tick(2);
    take();
    stepDown(6); tick(2); stepDown(7); stepUp(7);
    assert(!keys().some((x) => /^song_new/.test(x)) && !srAt(96), 'an empty region while an edit was on its way');
    stepUp(6); tick(2);
    defer = false; answer(); tick(9);
    reset(); take();
    stepDown(3); tick(2);
    stepDown(2); stepUp(2);                         /* a step before the held one */
    assert(!keys().some((x) => /^song_new/.test(x)), 'an empty region from a step before');
    stepUp(3); tick(2);
    reset();
});

step('⭐⭐ Edit region clips on a track with no clip in a unique region: an empty clip of its own, then the editor on it; an Audio track and a Slicer too', () => {
    home(); take();
    S.activeTrack = 4; tick();                      /* T5: no clip in U2 */
    defer = true;
    menu(4); click(); stepUp(4); tick(9);          /* (the send waits for a fresh answer count) */
    let k = keys();
    assert(k.includes('song_blank=64 4') && !S.songClipEd, 'no blank asked for: ' + JSON.stringify(k));
    defer = false; answer(); tick(9);
    k = keys();
    assert(S.songClipEd && S.songClipEd.t === 4 && k.includes('song_edit=4 2'), 'the editor did not open on it: ' + JSON.stringify(k));
    home();
    for (const pm of [3, 4]) {
        S.activeTrack = 5; S.trackPadMode[5] = pm; tick(); take(); S.actionPopupLines = [];
        refuse.push(19);                            /* (the song stays as it is for the next one) */
        menu(4); click(); stepUp(4); tick(9);
        assert(keys().includes('song_blank=64 5'), 'pad mode ' + pm + ': ' + popup());
        home();
    }
    S.trackPadMode[5] = 0; S.activeTrack = 0; tick();
    home();
});

step('⭐⭐ a track change in a unique region\'s editor onto a track with no clip there: an empty clip of its own, the editor onto it; Audio too', () => {
    home(); take();
    S.activeTrack = 0; tick();
    menu(4); click(); stepUp(4); tick(9); take();   /* U2, T1's copy */
    assert(S.songClipEd && S.songClipEd.t === 0, 'setup: the editor on U2 T1');
    const u = S.song.sr.find((x) => x.start === 64);
    const free = [1, 2, 3, 5, 6, 7].filter((x) => !((u.tracks >> x) & 1));
    assert(free.length >= 2, 'setup: two tracks not in U2 ' + u.tracks);
    const [t, ta] = free;
    defer = true;
    S.activeTrack = t; tick(9);
    let k = keys();
    assert(k.includes('song_blank=64 ' + t) && S.songClipEd && popup() !== 'NO CLIP IN REGION', 'no blank asked for: ' + JSON.stringify(k) + ' ' + popup());
    defer = false; answer(); tick(9);
    k = keys();
    assert(S.songClipEd && S.songClipEd.t === t && k.includes('song_edit=' + t + ' ' + u.id) && ((S.song.sr.find((x) => x.start === 64).tracks >> t) & 1),
           'the editor did not go onto it: ' + JSON.stringify(k));
    take(); S.actionPopupLines = [];
    S.trackPadMode[ta] = 3; S.activeTrack = ta; tick(9);
    assert(keys().includes('song_blank=64 ' + ta) && popup() !== 'NO CLIP IN REGION', 'Audio: ' + popup());
    S.trackPadMode[ta] = 0; S.activeTrack = 0; tick(8);
    home();
});

finish('test_song_clip_edit');
}
main();
