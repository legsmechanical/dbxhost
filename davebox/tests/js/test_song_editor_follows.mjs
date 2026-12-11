/* tests/js/test_song_editor_follows.mjs — the region clip editor follows its
 * region when an edit lands while it is open.
 *
 * The gesture: a Split (or Make unique, or Delete) from the region menu whose
 * answer the song screen gives up on (NO ANSWER — the engine was slow), then
 * Edit region clips on that region, then the engine's answer lands. The
 * editor names its region by id; it must follow what the region now is:
 *   - Split: the region (the first half, keeping its id) is shorter — the
 *     editor's loop becomes its span, and the track's clip is read back (the
 *     engine moved it onto the half's rewritten copy);
 *   - Make unique: the linked clip became a copy — the track's clip is read
 *     back (the copy's hidden row), the header drops LINKED, the side
 *     buttons go dark;
 *   - Delete: the region is gone — the editor closes back to the song screen.
 * Before, the editor read nothing of the song and kept the old clip. */
import { rig, bootSong, step, assert, finish, BACK } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, song, cc, tick, chord, stepDown, stepUp, menuTo, take, JOG } = { ...r, JOG: 3 };
const ce = await import('../../ui/ui_song_clipedit.mjs');
const CLIP_HID0 = 17;
S.clockFollowTicks = true;                           /* the clock follows the ticks */
const ms = (n) => tick(Math.ceil(n / 10.6) + 1);

let rev = 1, seq = 1;
const digest = () => { rig.dsp.song_digest = [rev, 32, 0, 0, 0, 0, 0, 0, seq].join(' ') + '|'; };
/* [id, start, len, flags, tracks, slots[8]] */
const regions = (l) => {
    rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ':0;').join('');
};
/* the engine's clip on each track, as the poll's snapshot carries it */
const engineClip = (t, c) => {
    const v = new Array(65).fill('0');
    for (let i = 0; i < 8; i++) v[9 + i] = String(i === t ? c : S.trackActiveClip[i] | 0);
    rig.dsp.state_snapshot = v.join(' ');
};
/* the answer lands — long after the editor's own read-back of its clip is over */
const land = (l, clip) => { ms(800); regions(l); engineClip(0, clip); rev++; seq++; digest(); ms(400); };
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
const popup = () => S.actionPopupLines.join('|');
const keys = () => take().map(([k, v]) => k + '=' + v);
const N = -1;
/* the engine never answers the menu's edit in time: NO ANSWER */
const giveUp = (title) => {
    ms(1700);
    assert(popup() === title + '|NO ANSWER', 'setup: not given up on: ' + popup());
    ms(300);
};
const home = () => {
    if (S.songClipEd) { cc(BACK, 127); cc(BACK, 0); tick(4); }
    if (!S.songView) chord();
    tick(4);
};
const openEditor = (k) => {
    stepDown(k); ms(600);
    menuTo('edit');
    click(); stepUp(k); tick(2);
};

for (let t = 0; t < 8; t++) { S.clipNonEmpty[t][0] = true; S.clipLength[t][0] = 16; }
rig.dsp.song_pos = '0 0 0'; rig.dsp.song_sq = '0 0 0 0 0';
S.songZoom = 16;

/* ---- Split, answered after the editor opened ---- */
regions([[1, 0, 32, 1, 1, [N, N, N, N, N, N, N, N]]]);
digest(); engineClip(0, 0);
S.sessionView = false; tick(2);
chord(); ms(400);
step('setup: one unique region U1, two bars, on track 1', () => assert(S.songView && S.song.sr.length === 1 && S.song.sr[0].len === 32, JSON.stringify(S.song.sr)));

step('⭐ Split here, never answered in time: NO ANSWER; the region as the engine still has it', () => {
    stepDown(1); ms(600);
    menuTo('split');
    click(); stepUp(1);
    assert(keys().includes('song_split=16'), 'no song_split');
    giveUp('CAN NOT SPLIT');
    assert(S.song.sr.length === 1 && S.song.sr[0].len === 32, 'the mirror was not read back: ' + JSON.stringify(S.song.sr));
});

step('⭐ Edit region clips on it: the editor on U1, its loop the two bars', () => {
    engineClip(0, CLIP_HID0 + 3);
    openEditor(0);
    assert(S.songClipEd && S.songClipEd.id === 1 && !S.songView, 'not in the editor: ' + JSON.stringify(S.songClipEd));
    assert(keys().includes('song_aud=0 32'), 'the loop');
    ms(200);
    assert(S.trackActiveClip[0] === CLIP_HID0 + 3, 'setup: the clip read back: ' + S.trackActiveClip[0]);
});

step('⭐⭐ the Split lands: the editor follows U1 — its loop the first bar, the track on its rewritten copy', () => {
    land([[1, 0, 16, 1, 1, [N, N, N, N, N, N, N, N]], [2, 16, 16, 1, 1, [N, N, N, N, N, N, N, N]]], CLIP_HID0 + 5);
    assert(S.songClipEd && S.songClipEd.id === 1 && !S.songView, 'the editor closed');
    assert(S.songClipEd.len === 16, 'the editor kept the old span: ' + S.songClipEd.len);
    assert(keys().includes('song_aud=0 16'), 'the editor\'s loop is still both halves');
    assert(S.trackActiveClip[0] === CLIP_HID0 + 5, 'the editor still edits the old copy: ' + S.trackActiveClip[0]);
});

/* ---- Make unique, answered after the editor opened on the linked clip ---- */
home();
regions([[1, 0, 32, 0, 1, [0, N, N, N, N, N, N, N]]]);
engineClip(0, 0); rev++; digest(); ms(400); take();
step('⭐ Make unique, never answered in time; then Edit linked clip', () => {
    assert(S.song.sr.length === 1 && S.song.sr[0].flags === 0, 'setup: ' + JSON.stringify(S.song.sr));
    stepDown(0); ms(600);
    menuTo('unique');
    click(); stepUp(0);
    assert(keys().includes('song_unique=0'), 'no song_unique');
    giveUp('CAN NOT MAKE UNIQUE');
    openEditor(0);
    assert(S.songDlg && S.songDlg.kind === 'editlink', 'no linked prompt');
    click(); ms(200);                                /* Edit linked clip */
    assert(S.songClipEd && S.trackActiveClip[0] === 0 && !ce.songClipEdSidesOff(), 'setup: the editor on the linked clip');
    assert(/LINKED/.test(ce.songClipEdLabel()), 'setup: ' + ce.songClipEdLabel());
});

step('⭐⭐ the Make unique lands: the editor on the region\'s copy, not LINKED, its side buttons dark', () => {
    land([[1, 0, 32, 1, 1, [N, N, N, N, N, N, N, N]]], CLIP_HID0 + 2);
    assert(S.songClipEd && S.songClipEd.id === 1, 'the editor closed');
    assert(S.trackActiveClip[0] === CLIP_HID0 + 2, 'the editor still edits the Session clip: ' + S.trackActiveClip[0]);
    assert(!/LINKED/.test(ce.songClipEdLabel()), 'still says LINKED: ' + ce.songClipEdLabel());
    assert(ce.songClipEdSidesOff(), 'the side buttons still switch Session clips');
});

/* ---- Delete, answered after the editor opened ---- */
home();
regions([[1, 0, 16, 1, 1, [N, N, N, N, N, N, N, N]]]);
engineClip(0, 0); rev++; digest(); ms(400); take();
step('⭐⭐ a Delete that lands with the editor open on its region: back to the song screen', () => {
    cc(119, 127); stepDown(0); tick(2); stepUp(0); cc(119, 0); tick(2);
    assert(keys().some((k) => /^song_clr=/.test(k)), 'no delete sent');
    giveUp('CAN NOT DELETE');
    engineClip(0, CLIP_HID0 + 1);
    openEditor(0);
    assert(S.songClipEd && S.songClipEd.id === 1, 'setup: not in the editor');
    take();
    land([], 0);
    assert(!S.songClipEd && S.songView, 'the editor stayed open on a region that is gone');
    assert(keys().includes('song_aud=-1'), 'the engine not told');
    assert(popup() === 'EDIT U1|REGION CHANGED', popup());
});

finish('test_song_editor_follows');
}
main();
