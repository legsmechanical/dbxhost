/* tests/js/test_song_mode_screen.mjs — the SONG screen: it must paint on a
 * CLEARED frame, the JOG CLICK must reach it, k1 must pick the track on the
 * TRACK row, and the PADS must be the arrangement's.
 *
 * ⚠ Three defects this pins, the first two found ON THE DEVICE on 2026-12-02 by
 * reading the OLED over the test bus (SNAPSHOT_DISPLAY) after a deploy the
 * suite had called done. No test drew the screen or pressed anything on it.
 *
 * 1. NO CLEAR. ui_song draws with the kit primitives, and none of them clears:
 *    drawKitHeaderParamPages writes glyphs over whatever is in the band (a
 *    shorter title leaves the tail of the longer one), drawKitList rows the
 *    same. Every rebuilt screen opens with clear_screen() — drawKitPrompt does
 *    it for itself — so the screen inherited the one it was opened from: the
 *    band read `PROJECT SETTINGS` with SONG's four letters over the first four.
 *
 * 2. THE CLICK WAS SWALLOWED. The screen's own modal guard, `_songConsumesCC`,
 *    swallows every button "it does not own" — and it did not list the JOG, so
 *    the jog click was eaten before `_onCC_jog` could hand it to songClick().
 *    Jog TURNS worked (the knob CC is exempt) and the click did nothing: MODE,
 *    LOOP, TRACK, + ADD STEP and CLEAR TRACK were all unreachable on hardware.
 *
 * 3. k1 on the TRACK row was dead (the row's own value is a track number, and
 *    the knob beside it should turn it), and the pads did nothing at all.
 *
 * Every step performs the gesture through onMidiMessageInternal. */
import './_bulk_get_stub.mjs';

let failed = 0;
const ok = (l) => console.log(`  ok   — ${l}`);
const bad = (l, e) => { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; };
function step(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }
const assert = (c, m) => { if (!c) throw new Error(m); };

const W = 128, H = 64;
const fb = new Uint8Array(W * H);
globalThis.set_pixel = (x, y, v) => { x |= 0; y |= 0; if (x >= 0 && x < W && y >= 0 && y < H) fb[y * W + x] = v ? 1 : 0; };
globalThis.fill_rect = (x, y, w, h, v) => { for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) globalThis.set_pixel(x + i, y + j, v); };
globalThis.draw_rect = (x, y, w, h, v) => { globalThis.fill_rect(x, y, w, 1, v); globalThis.fill_rect(x, y + h - 1, w, 1, v);
    globalThis.fill_rect(x, y, 1, h, v); globalThis.fill_rect(x + w - 1, y, 1, h, v); };
globalThis.stipple_rect = (x, y, w, h, v, phase) => {
    for (let j = y; j < y + h; j++) for (let i = x + ((((x + j) & 1) === (phase & 1)) ? 0 : 1); i < x + w; i += 2) globalThis.set_pixel(i, j, v); };
let clears = 0;
globalThis.clear_screen = () => { clears++; fb.fill(0); };
globalThis.print = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);

globalThis.host_write_file = () => true;
globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = () => '';
globalThis.host_file_exists = () => false;
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
const sentParams = [];
globalThis.host_module_set_param = (k, v) => { sentParams.push([String(k), String(v)]); };
globalThis.host_module_get_param = () => '';
globalThis.shadow_get_param = () => ''; globalThis.host_module_get_params = () => null;
globalThis.shadow_set_param = () => 1; globalThis.host_vol_block = () => {};
globalThis.host_edit_cc_block = () => {};
const led = {};
globalThis.move_midi_internal_send = (pkt) => { if ((pkt[1] & 0xF0) === 0x90) led[pkt[2]] = pkt[3]; return true; };
globalThis.move_midi_external_send = () => {};
globalThis.set_led = () => {}; globalThis.move_midi_inject_to_move = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};

async function main() {
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const fonts = await import('../../ui/ui_fonts_pp.mjs');
const song = await import('../../ui/ui_song.mjs');
const leds = await import('../../ui/ui_leds.mjs');
const K = await import('/data/UserData/schwung/shared/constants.mjs');

S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0;
S.awaitingProjectSelect = false; S.sessionView = false; S.currentSetUuid = 'song-uuid';
S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: 16 }, () => new Array(8).fill(0)));

const midi = (a, b, c) => globalThis.onMidiMessageInternal(new Uint8Array([a, b, c]));
const press = () => midi(0xB0, 3, 127);
const release = () => midi(0xB0, 3, 0);
const jog = (d) => midi(0xB0, 14, d > 0 ? d : 128 + d);
const k1 = (d) => midi(0xB0, 71, d > 0 ? d : 128 + d);
const pad = (note) => { midi(0x90, note, 100); midi(0x80, note, 0); };
/* Walk the cursor to a row by jog detents — the real gesture, no shortcuts. */
const toRow = (row) => {
    let guard = 0;
    while (S.song.sel !== row) {
        if (++guard > 64) throw new Error('cannot reach row ' + row + ' from ' + S.song.sel);
        jog(S.song.sel > row ? -1 : 1);
    }
};

step('setup: the screen opens', () => {
    song.songEnter();
    assert(song.songOpen(), 'the screen did not open');
});

step('it CLEARS the frame before painting (the menu it came from must not show through)', () => {
    fb.fill(1);                    /* the previous screen's ink, as on the device */
    clears = 0;
    song.drawSong();
    assert(clears >= 1, 'drawSong painted without clearing the frame');
});

step('it paints its OWN header, not the one it was opened from', () => {
    const text = [];
    fonts.setKitTextTrace((t) => text.push(String(t)));
    try { song.drawSong(); } finally { fonts.setKitTextTrace(null); }
    /* The pads' page rides BESIDE the title (drawKitHeaderParamPages fits the
     * right text to 60% of the band, so `T1 P1 2/2 1/2` lost the bar on the
     * device): `SONG P1`, not `SONG`. */
    assert(text.indexOf('SONG P1') >= 0, 'no SONG P1 header: ' + JSON.stringify(text.slice(0, 6)));
    assert(text.indexOf('PROJECT SETTINGS') < 0, 'the Project Settings header is still being drawn');
});

step('⭐ the JOG CLICK reaches the screen: + ADD STEP writes a step', () => {
    toRow(4);                      /* MODE, LOOP, SUSPEND, TRACK, then + ADD STEP (no steps yet) */
    sentParams.length = 0;
    press(); release();
    const set = sentParams.filter(([k]) => k === 'song_set');
    assert(set.length > 0, 'the jog click never reached songClick() — sent: ' + JSON.stringify(sentParams));
    assert(set[0][1] === '0 0 0 1', 'the wrong step was written: ' + set[0][1]);
});

step('the PARAM readback is what the screen believes', () => {
    const raw = '0 1 0|1 0 0 0 0:1' + '|0 0 0 0'.repeat(7);
    globalThis.host_module_get_param = (k) => (k === 'song_state' ? raw : '');
    song.songRead();
    assert(S.song.len[0] === 1, 'the screen did not read the step back: len=' + S.song.len[0]);
    assert(S.song.clips[0][0] === 0 && S.song.bars[0][0] === 1,
        'wrong step read: clip ' + S.song.clips[0][0] + ' bars ' + S.song.bars[0][0]);
});

step('⭐ on the TRACK row, k1 PICKS the track (and wraps), and writes nothing', () => {
    toRow(3);
    sentParams.length = 0;
    k1(1);
    assert(S.song.track === 1, 'k1 did not move the track: ' + S.song.track);
    assert(sentParams.length === 0, 'k1 on the TRACK row wrote a param: ' + JSON.stringify(sentParams));
    for (let i = 0; i < 7; i++) k1(1);
    assert(S.song.track === 0, 'it did not wrap forward past T8: ' + S.song.track);
    k1(-1);
    assert(S.song.track === 7, 'it did not wrap back past T1: ' + S.song.track);
});

step('k1 on a STEP row still sets that step’s clip', () => {
    k1(1);                         /* T7 -> T1 */
    assert(S.song.track === 0, 'rig: not back on T1: ' + S.song.track);
    toRow(4);
    sentParams.length = 0;
    k1(1);
    assert(sentParams.some(([k, v]) => k === 'song_set' && v === '0 0 1 1'),
        'the clip was not written: ' + JSON.stringify(sentParams));
});

step('⭐⭐ a PAD sets the clip on the selected step of ITS OWN column', () => {
    song.songRead();               /* clip 0 back, from the stub */
    toRow(4);
    sentParams.length = 0;
    pad(84);                       /* column T1, row 1 = clip 2 (0-based 1) */
    assert(sentParams.some(([k, v]) => k === 'song_set' && v === '0 0 1 1'),
        'the pad did not write the clip: ' + JSON.stringify(sentParams));
});

step('⭐ a pad in ANOTHER track’s column writes THAT track’s step', () => {
    /* The rig is the readback the screen believes: T2 has one step, clip 4, two
     * bars. The cursor is on T1’s step 1 — the same INDEX into T2’s chain. */
    S.song.len[1] = 1; S.song.clips[1][0] = 3; S.song.bars[1][0] = 2;
    toRow(4);
    sentParams.length = 0;
    pad(85);                       /* column T2, row 1 = clip 2 */
    assert(sentParams.some(([k, v]) => k === 'song_set' && v === '1 0 1 2'),
        'the pad did not write T2’s step: ' + JSON.stringify(sentParams));
    assert(!sentParams.some(([k, v]) => k === 'song_set' && v.startsWith('0 ')),
        'it also touched the edited track: ' + JSON.stringify(sentParams));
});

step('a column whose chain stops before this step is dark and dead', () => {
    S.song.len[2] = 0;             /* T3 has no step at index 0 */
    toRow(4);
    sentParams.length = 0;
    pad(86);                       /* column T3, row 1 */
    assert(sentParams.length === 0, 'a pad past the end of a chain wrote: ' + JSON.stringify(sentParams));
});

step('⭐ Up/Down page the pads through clips 5-8, 9-12, 13-16', () => {
    toRow(4);
    midi(0xB0, K.MoveDown, 127); midi(0xB0, K.MoveDown, 0);
    assert(S.song.page === 1, 'Down did not page the pads: ' + S.song.page);
    sentParams.length = 0;
    pad(84);                       /* column T1, row 1 of page 2 = clip 6 */
    assert(sentParams.some(([k, v]) => k === 'song_set' && v === '0 0 5 1'),
        'the paged pad did not write clip 6: ' + JSON.stringify(sentParams));
    midi(0xB0, K.MoveUp, 127); midi(0xB0, K.MoveUp, 0);
    assert(S.song.page === 0, 'Up did not page back: ' + S.song.page);
    midi(0xB0, K.MoveUp, 127); midi(0xB0, K.MoveUp, 0);
    assert(S.song.page === 3, 'it did not wrap back past page 1: ' + S.song.page);
});

step('the PADS are the ARRANGEMENT’s cross-section (LEDs)', () => {
    /* Column = track, row = clip of the page; at the selected step each column
     * lights the clip that track plays. */
    S.song.page = 0; S.song.track = 0; S.song.sel = 4;
    S.song.clips[0][0] = 1;        /* T1 plays clip 2 */
    S.song.len[1] = 1; S.song.clips[1][0] = 3;   /* T2 plays clip 4 */
    S.song.len[2] = 0;                           /* T3 has nothing on this step */
    const col = leds.songPadColors();            /* index = note - 68 */
    assert(col[84 - 68] === K.White, 'T1’s clip 2 pad is not White: ' + col[84 - 68]);
    assert(col[92 - 68] === K.DarkGrey, 'T1’s other clips are not dim: ' + col[92 - 68]);
    assert(col[76 - 68] === K.DarkGrey && col[68 - 68] === K.DarkGrey,
        'a clip of the page is not dim: ' + col[76 - 68] + '/' + col[68 - 68]);
    assert(col[69 - 68] !== K.DarkGrey && (col[69 - 68] | 0) !== 0,
        'T2’s clip 4 pad is not lit in its own colour: ' + col[69 - 68]);
    assert(col[85 - 68] === K.DarkGrey, 'T2’s other clips are not dim: ' + col[85 - 68]);
    for (const n of [86, 94, 78, 70])              /* T3’s whole column */
        assert((col[n - 68] | 0) === 0, 'T3’s column is lit with no step: ' + n);
    assert((col[99 - 68] | 0) === 0, 'T8’s column is lit with no step');
});

step('⭐ SUSPEND holds the chains, and clicking again resumes them', () => {
    toRow(2);                      /* the SUSPEND row, under LOOP */
    sentParams.length = 0;
    press(); release();
    assert(sentParams.some(([k, v]) => k === 'song_suspend' && v === '1'),
        'suspend was not written: ' + JSON.stringify(sentParams));
    const raw = '1 1 0 1|1 0 0 0 0:1' + '|0 0 0 0'.repeat(7);
    globalThis.host_module_get_param = (k) => (k === 'song_state' ? raw : '');
    song.songRead();
    assert(S.song.suspend === true, 'the screen did not read the suspend back');
    sentParams.length = 0;
    press(); release();
    assert(sentParams.some(([k, v]) => k === 'song_suspend' && v === '0'),
        'resume was not written: ' + JSON.stringify(sentParams));
    globalThis.host_module_get_param = (k) =>
        (k === 'song_state' ? '0 1 0|1 0 0 0 0:1' + '|0 0 0 0'.repeat(7) : '');
    song.songRead();
    toRow(4);
});

step('⭐⭐ the pads FOLLOW the song: each column reads its OWN playhead', () => {
    S.playing = true; S.song.on = true;          /* the song IS armed and running */
    S.song.track = 0; S.song.page = 0; S.song.sel = 4;
    S.song.len[0] = 2; S.song.clips[0][0] = 0; S.song.clips[0][1] = 1;
    S.song.pos[0] = 1;                           /* T1 is on its second step */
    S.song.len[1] = 1; S.song.clips[1][0] = 3; S.song.pos[1] = 0;
    let col = leds.songPadColors();
    assert(col[84 - 68] === K.White, 'T1 is not showing its PLAYING clip: ' + col[84 - 68]);
    assert(col[92 - 68] === K.DarkGrey, 'T1 is still showing the cursor step: ' + col[92 - 68]);
    assert(col[69 - 68] !== K.DarkGrey, 'T2 is not showing its playing clip: ' + col[69 - 68]);
    S.playing = false;
    col = leds.songPadColors();
    assert(col[92 - 68] === K.White, 'stopped, T1 must show the cursor step: ' + col[92 - 68]);
    S.song.on = false;                           /* leave the rig as it was found */
});

step('⭐⭐ the TICK paints the pads from TRACK VIEW (where the screen lives)', () => {
    /* Found on the device (2026-12-02): the grid stayed dark because every pad
     * painter sat on Session View's and the bank map's paths, and SONG is
     * opened from Track View — paintSongPads() ran only when something else
     * called it. A green colour test said nothing about reachability. */
    S.ledInitComplete = true; S.sessionView = false; S.tickCount = 0;
    S.song.page = 0; S.song.track = 0; S.song.sel = 4;
    S.song.len[0] = 1; S.song.clips[0][0] = 1;   /* T1 plays clip 2 */
    S.song.len[1] = 1; S.song.clips[1][0] = 3;   /* T2 plays clip 4 */
    for (const n of Object.keys(led)) delete led[n];
    leds.updateTrackLEDs();
    const pads = Object.keys(led).map(Number).filter((n) => n >= 68 && n <= 99);
    assert(pads.length >= 32, 'the pads are not painted from track view: ' + pads.length + ' written');
    assert(led[84] === K.White, 'T1’s clip 2 pad is not White: ' + led[84]);
    assert(led[92] === K.DarkGrey, 'T1’s other clips are not dim: ' + led[92]);
    assert(led[69] !== K.DarkGrey && led[69] !== undefined, 'T2’s clip 4 pad is not lit: ' + led[69]);
});

step('Back leaves for the row it was opened from', () => {
    S.pendingMenuAt = null;
    midi(0xB0, K.MoveBack, 127); midi(0xB0, K.MoveBack, 0);
    assert(S.pendingMenuAt === 'Song Mode', 'Back did not return to the Song Mode row: ' + S.pendingMenuAt);
});

process.exit(failed);
}
main();
