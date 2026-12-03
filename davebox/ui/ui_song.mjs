/* ui_song.mjs — SONG MODE.
 *
 * A SONG IS ONE CLIP CHAIN PER TRACK: each track gets its own ordered list of
 * clips, each for a number of bars, and with song mode ON the transport plays
 * them all at once. The chains are independent — a different number of steps,
 * and each track hands over to its own next clip on its own bar count — so the
 * song is the tracks' arrangement, not a list of scenes.
 *
 * ⭑ WHY NOT SCENES (Josh, 2026-12-02: "there would only be 16 permutations of
 * clips per song which is likely not enough and would limit creativity"). A
 * scene step moves every track to the same row at once, so a song could only
 * ever play the 16 combinations the scene grid already holds. A chain per track
 * makes the song's vocabulary every clip of every track, for as long as that
 * track wants it, and lets the tracks drift in and out of phase.
 *
 * ⭑ THE MODEL LIVES IN THE DSP (dsp/seq8_song.c), because the bar line is its
 * business and the arrangement is project state, not a screen preference. This
 * file is the EDITOR: it reads `song_state` when it opens and after each edit,
 * writes `song_set` / `song_del` / `song_clear` / `song_mode` / `song_loop`,
 * and follows every chain's playhead from `state_snapshot` [69..86] — which is
 * polled anyway, so watching the song play costs no extra round trip.
 *
 * SUSPEND (the screen's own row): the chains freeze where they stand, so the
 * player can launch clips by hand and come back to the song where it was. It
 * is transient — a saved project opens with its song live.
 *
 * Reach: PROJECT SETTINGS ▸ Song Mode opens it. The screen is modal for the
 * pads and the track/scene buttons (a song step is not a clip launch), but the
 * transport is NOT: Play starts the song from this screen, exactly as it
 * starts a clip from the others. That is the point of a song — you press Play
 * and it plays.
 *
 * Gestures (on the footer, as everywhere else):
 *   jog      move down the rows (Mode, Loop, Track, the steps, Add, Clear)
 *   click    toggle Mode / Loop, move to the next TRACK, add a step, clear
 *            this track's chain (it asks first)
 *   k1       the selected step's CLIP — on the TRACK row, which track is
 *            being edited (the row's own value, so the knob beside it drives
 *            it; the click still steps forward one track)
 *   k2       the selected step's BARS
 *   pads     the grid FOLLOWS THE SONG: eight columns = the eight tracks, and
 *            each pad shows the clip that track plays at the step under the
 *            cursor. Press one to put that clip on that track's step; with no
 *            step selected it appends to the current track's chain.
 *   up/down  page the pads through the sixteen clips, four per page
 *   Delete   with a step selected, click deletes it
 *   Back     leave
 */
import { S } from './ui_state.mjs';
import { SONG_MAX, SONG_BARS_MAX, NUM_CLIPS, NUM_TRACKS } from './ui_constants.mjs';
import { songPadCell, songPageClip, songSelectedStepIndex, SONG_STEP_ROW, SONG_PAGES } from './ui_pure.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { forceRedraw, invalidateLEDCache, paintSongPads } from './ui_leds.mjs';
import { drawKitHeaderParamPages, drawKitList, drawKitHintRow, drawKitPrompt, MV_FOOTER_Y } from './ui_movy.mjs';

export function songOpen() { return !!(S.song && S.song.open); }
export function songState() { return S.song; }

function pad2(n) { return (n < 10 ? '0' : '') + n; }
function int(v, dflt) { const n = parseInt(v, 10); return isNaN(n) ? dflt : n; }

export function songEnter() {
    if (S.song) return;
    S.song = { open: true, sel: 0, confirmClear: false, track: 0, page: 0, suspend: false,
               on: false, loop: true, end: false,
               len:    new Array(NUM_TRACKS).fill(0),
               pos:    new Array(NUM_TRACKS).fill(0),
               bar:    new Array(NUM_TRACKS).fill(0),
               parked: new Array(NUM_TRACKS).fill(false),
               clips:  Array.from({ length: NUM_TRACKS }, function() { return []; }),
               bars:   Array.from({ length: NUM_TRACKS }, function() { return []; }) };
    songRead();
    S.screenDirty = true;
    invalidateLEDCache();
    forceRedraw();
    paintSongPads();       /* the pads are this screen's surface from the first frame */
}

/* Leave the screen. `toMenu !== false` returns to Project Settings with the
 * cursor on the row it was opened from — the law every other screen entered
 * from that menu follows. The escape (Note/Session) passes false: it goes to
 * the overview, not back into a menu. */
export function songLeave(toMenu) {
    if (!S.song) return;
    S.song = null;
    if (toMenu !== false) S.pendingMenuAt = 'Song Mode';
    S.screenDirty = true;
    forceRedraw();
}

/* The project's song, straight from the engine. Called on open and after every
 * edit — never per tick: the playheads arrive on the state snapshot.
 *   "<on> <loop> <end>|<len> <pos> <bar> <parked> clip:bars …" per track. */
export function songRead() {
    const m = S.song;
    if (!m) return;
    const raw = host_module_get_param('song_state');
    if (!raw) return;
    const groups = String(raw).trim().split('|');
    const head = (groups[0] || '').trim().split(/\s+/);
    if (head.length < 3) return;
    m.on      = (head[0] === '1');
    m.loop    = (head[1] === '1');
    m.end     = (head[2] === '1');
    m.suspend = (head[3] === '1');
    for (let t = 0; t < NUM_TRACKS; t++) {
        const g = (groups[1 + t] || '0 0 0 0').trim().split(/\s+/);
        m.len[t]    = Math.max(0, Math.min(SONG_MAX, int(g[0], 0)));
        m.pos[t]    = Math.max(0, int(g[1], 0));
        m.bar[t]    = Math.max(0, int(g[2], 0));
        m.parked[t] = (g[3] === '1');
        m.clips[t].length = 0;
        m.bars[t].length = 0;
        for (let i = 0; i < m.len[t]; i++) {
            const pair = String(g[4 + i] || '0:1').split(':');
            m.clips[t].push(Math.max(0, Math.min(NUM_CLIPS - 1, int(pair[0], 0))));
            m.bars[t].push(Math.max(1, Math.min(SONG_BARS_MAX, int(pair[1], 1))));
        }
    }
    m.page = ((m.page | 0) % SONG_PAGES + SONG_PAGES) % SONG_PAGES;
    clampSel();
    /* Every edit and every open ends here, so the pads are repainted from the
     * state that just landed — the arrangement grid IS this screen's surface. */
    paintSongPads();
}

/* The live half, from state_snapshot in pollDSP: every chain's playhead, so the
 * screen follows the song without a read of its own, and a redraw only happens
 * when something moved. */
export function songApplyLive(on, end, pos, bar) {
    const m = S.song;
    if (!m) return;
    let moved = (m.on !== on || m.end !== end);
    for (let t = 0; t < NUM_TRACKS; t++) {
        const p = (pos && pos[t]) | 0;
        const b = (bar && bar[t]) | 0;
        if (m.pos[t] !== p || m.bar[t] !== b) { m.pos[t] = p; m.bar[t] = b; moved = true; }
    }
    if (!moved) return;
    m.on = on;
    m.end = end;
    S.screenDirty = true;
    paintSongPads();       /* the pads follow the track/step the song is on */
}

/* Rows: Mode, Loop, Track, one per step of the track being edited, Add step,
 * and Clear (only once that track has something to clear). Keeping this in one
 * place is what lets the cursor, the knobs and the painter agree without three
 * copies of the layout. */
function trackLen() { const m = S.song; return m ? m.len[m.track] : 0; }
function rowCount() {
    const n = trackLen();
    return SONG_STEP_ROW + n + 1 + (n > 0 ? 1 : 0);
}
function rowKind(i) {
    const m = S.song;
    if (!m) return 'none';
    if (i === 0) return 'mode';
    if (i === 1) return 'loop';
    if (i === 2) return 'suspend';
    if (i === 3) return 'track';
    if (i < SONG_STEP_ROW + trackLen()) return 'step';
    if (i === SONG_STEP_ROW + trackLen()) return 'add';
    return 'clear';
}
function clampSel() {
    const m = S.song;
    if (!m) return;
    const n = rowCount();
    if (m.sel > n - 1) m.sel = n - 1;
    if (m.sel < 0) m.sel = 0;
}
function selectedStep() {
    const m = S.song;
    if (!m) return -1;
    return songSelectedStepIndex(m.sel, m.len[m.track]);   /* ui_pure: one rule */
}
/* A track whose chain has played out with Loop off: the engine parks it on its
 * last step with the step's bars counted, and its clip keeps playing. */
function trackParked(t) {
    const m = S.song;
    if (!m || m.len[t] === 0) return false;
    const last = m.len[t] - 1;
    return m.pos[t] >= last && m.bar[t] >= m.bars[t][last];
}

export function songRotate(delta) {
    const m = S.song;
    if (!m || !delta) return;
    const n = rowCount();
    m.sel = Math.max(0, Math.min(n - 1, m.sel + (delta > 0 ? 1 : -1)));
    S.screenDirty = true;
}

/* Knobs: k1 = the selected step's clip, k2 = its bars. Any other knob is
 * swallowed (the screen is modal) so a turn cannot edit a bank underneath it. */
export function songKnob(knob, delta) {
    const m = S.song;
    if (!m || !delta) return;
    if (m.confirmClear) return;
    /* THE TRACK ROW: k1 picks the track. The row's value IS a track number, so
     * the knob beside it turns it — a click steps forward one at a time, which
     * is the wrong gesture for going from T1 to T7. Editing another track's
     * chain is the reason to be on this row, and the knob is how the app changes
     * a row's own value everywhere else. */
    if (rowKind(m.sel) === 'track') {
        if (knob !== 0) return;
        m.track = ((m.track + delta) % NUM_TRACKS + NUM_TRACKS) % NUM_TRACKS;
        clampSel();                 /* the row list is this track's steps */
        S.screenDirty = true;
        paintSongPads();            /* the pads show THAT track's clips */
        return;
    }
    const t = m.track;
    const i = selectedStep();
    if (i < 0) return;
    if (knob === 0) {
        m.clips[t][i] = ((m.clips[t][i] + delta) % NUM_CLIPS + NUM_CLIPS) % NUM_CLIPS;
    } else if (knob === 1) {
        m.bars[t][i] = Math.max(1, Math.min(SONG_BARS_MAX, m.bars[t][i] + delta));
    } else {
        return;
    }
    host_module_set_param('song_set', t + ' ' + i + ' ' + m.clips[t][i] + ' ' + m.bars[t][i]);
    songRead();
    S.screenDirty = true;
}

/* A step is added with the previous step's clip and one bar: building a chain
 * is mostly repeating a clip or moving to a neighbour, and starting from an
 * existing step is the answer to both most of the time. A PAD press passes the
 * clip it pressed instead — that is the arrangement gesture (see songPadPress). */
function addStep(clipOverride) {
    const m = S.song;
    if (!m) return;
    const t = m.track, n = m.len[t];
    if (n >= SONG_MAX) { showActionPopup('SONG FULL', SONG_MAX + ' STEPS'); return; }
    const clip = (clipOverride == null) ? (n > 0 ? m.clips[t][n - 1] : 0) : clipOverride;
    host_module_set_param('song_set', t + ' ' + n + ' ' + clip + ' 1');
    songRead();
    m.sel = SONG_STEP_ROW + m.len[t] - 1;   /* land on the step that was just added */
    S.screenDirty = true;
}

/* ---- THE ARRANGEMENT GRID ------------------------------------------------
 * While this screen is open the pads are the ARRANGEMENT's, not the clip
 * matrix's: eight COLUMNS = the eight tracks, four ROWS = the clips of the
 * current page (Up/Down step through clips 1-4, 5-8, 9-12, 13-16 — Session
 * View's own paging idiom). At the step under the cursor the grid is a
 * CROSS-SECTION of the song: each column lights the pad of the clip that track
 * plays on THAT step, so a step can be read at a glance instead of track by
 * track. Rows the track does not use on this step are dim — pressing one moves
 * that track onto that clip here. The geometry lives in ui_pure (songPadCell /
 * songPageClip) so the LED painter and this press handler cannot disagree
 * about which pad is which (track, clip). */
export function songPage(delta) {
    const m = S.song;
    if (!m || !delta) return;
    m.page = ((m.page + (delta > 0 ? 1 : -1)) % SONG_PAGES + SONG_PAGES) % SONG_PAGES;
    const first = m.page * 4 + 1;
    showActionPopup('PADS', 'CLIPS ' + first + '-' + (first + 3));
    S.screenDirty = true;
    paintSongPads();
}
export function songPadPress(note) {
    const m = S.song;
    if (!m) return false;
    const cell = songPadCell(note);
    if (!cell) return false;                 /* notes outside the 4x8 grid */
    if (m.confirmClear) return true;          /* the clear prompt owns the screen */
    const t = cell.track;
    const clip = songPageClip(m.page, cell.row);
    const i = selectedStep();
    if (i >= 0) {
        /* The step under the cursor, in THIS track's chain. A track whose chain
         * stops earlier has nothing on this step — its column stays dark and
         * the press is swallowed rather than writing a step that did not
         * exist. */
        if (i >= (m.len[t] | 0)) return true;
        if (m.clips[t][i] === clip) return true;
        host_module_set_param('song_set', t + ' ' + i + ' ' + clip + ' ' + m.bars[t][i]);
        songRead();
    } else if (t === m.track) {
        /* No step selected: the current track's own column starts a chain. */
        addStep(clip);
    } else {
        return true;
    }
    S.screenDirty = true;
    paintSongPads();
    return true;
}

export function songDeleteSelected() {
    const m = S.song;
    if (!m) return false;
    const i = selectedStep();
    if (i < 0) return false;
    host_module_set_param('song_del', m.track + ' ' + i);
    songRead();
    clampSel();
    S.screenDirty = true;
    return true;
}

export function songClick() {
    const m = S.song;
    if (!m) return;
    if (m.confirmClear) {          /* the prompt's one answer */
        host_module_set_param('song_clear', String(m.track));
        songRead();
        m.confirmClear = false;
        showActionPopup('SONG', 'TRACK CLEARED');
        S.screenDirty = true;
        return;
    }
    switch (rowKind(m.sel)) {
        case 'mode':
            host_module_set_param('song_mode', m.on ? '0' : '1');
            songRead();
            break;
        case 'loop':
            host_module_set_param('song_loop', m.loop ? '0' : '1');
            songRead();
            break;
        /* SUSPEND: the chains hold their step so clips can be played by hand;
         * clicking again puts every track back on that step at the next bar. */
        case 'suspend':
            host_module_set_param('song_suspend', m.suspend ? '0' : '1');
            songRead();
            showActionPopup('SONG', m.suspend ? 'SUSPENDED' : 'RESUMED');
            break;
        case 'track':
            m.track = (m.track + 1) % NUM_TRACKS;
            clampSel();
            paintSongPads();      /* the pads re-read the whole grid's steps */
            break;
        case 'step':
            /* Selecting a step is the jog's job and editing it is the knobs'.
             * A click on a step row therefore does nothing: adding a second
             * meaning here would have to guess which one the player meant. */
            break;
        case 'add':
            addStep();
            break;
        case 'clear':
            m.confirmClear = true;
            break;
        default:
            break;
    }
    S.screenDirty = true;
}

/* Back: peel the clear prompt, else leave. false = nothing left to peel, so the
 * caller closes the screen. */
export function songBack() {
    const m = S.song;
    if (!m) return false;
    if (m.confirmClear) { m.confirmClear = false; S.screenDirty = true; return true; }
    return false;
}

export function songHints() {
    if (!S.song) return [];
    /* The hints say what the knobs do HERE: on the TRACK row k1 is the track
     * selector, and there is no step for k2 to count bars on. */
    if (rowKind(S.song.sel) === 'track') return [['jog', 'step'], ['k1', 'trk']];
    return [['jog', 'step'], ['k1', 'clip'], ['k2', 'bars']];
}

function stepLabel(i) {
    const m = S.song;
    return pad2(i + 1) + '  CLIP ' + pad2(m.clips[m.track][i] + 1);
}

export function drawSong() {
    const m = S.song;
    if (!m) return;
    /* ⚠ THE FRAME IS CLEARED HERE, and it has to be: the kit primitives PAINT,
     * they do not clear. drawKitHeaderParamPages writes glyphs over whatever is
     * in the band (a shorter title leaves the tail of the longer one), and
     * drawKitList / drawKitHintRow do the same to their rows. Every rebuilt
     * screen opens with clear_screen() for this reason — drawKitPrompt does it
     * inside itself.
     *
     * Without it the screen showed the one it was opened from: on the device
     * (2026-12-02) the band read `PROJECT SETTINGS` with SONG's four letters
     * over the first four, and the menu's `Song Mode` / `Projects...` rows came
     * through the song list. Pinned by tests/js/test_song_screen_clears.mjs. */
    clear_screen();
    const t = m.track, n = m.len[t];
    if (m.confirmClear) {
        drawKitPrompt('Clear track',
                      ['Delete all ' + n + ' step' + (n === 1 ? '' : 's') + '?',
                       'The clips stay.'],
                      [['jog', 'clear'], ['back', 'keep']]);
        return;
    }
    /* The header carries the live half — which track, which step of how many,
     * and the bar inside it — so the list below stays a list and the playhead
     * is read off the band, where the eye already is when Play is pressed. */
    /* `P<n>` is which four clips the pads address (Up/Down pages them), and it
     * sits BESIDE THE TITLE rather than on the right: drawKitHeaderParamPages
     * fits the right text to 60% of the band (76px), and `T1 P1 2/2 1/2` is
     * wider than that — on the device the step's bar was cut off (2026-12-03).
     * The title has the room.
     * ⚠ The suspended state is NOT marked here either: a `SUSP` marker pushed
     * the step and bar off the end the same way. It reads on the MODE row. */
    const page = ((m.page | 0) % SONG_PAGES + SONG_PAGES) % SONG_PAGES;
    let right = 'T' + (t + 1);
    if (n) {
        const pos = Math.max(0, Math.min(n - 1, m.pos[t]));
        const bars = m.bars[t][pos] || 1;
        right += ' ' + (pos + 1) + '/' + n;
        /* `END` REPLACES the bar pair, it does not join it: the step has
         * finished its bars, so `1/1` beside `END` says nothing — and the band
         * cuts the last word (on the device it read `T1 1/2 1/1 E`). */
        if (m.end || trackParked(t)) right += ' END';
        else right += ' ' + Math.min(m.bar[t] + 1, bars) + '/' + bars;
    } else {
        right += ' EMPTY';
    }
    drawKitHeaderParamPages('SONG P' + (page + 1), right);
    const rows = [];
    rows.push({ label: 'MODE', hdr: true,
                value: m.suspend ? 'SUSP' : (m.on ? 'SONG' : 'OFF') });
    rows.push({ label: 'LOOP', hdr: true, value: m.loop ? 'ON' : 'OFF' });
    /* No chevron: a chevron row draws no value, and this row's value IS the
     * state (ON holds the chains, OFF puts every track back on its step). */
    rows.push({ label: 'SUSPEND', hdr: true, value: m.suspend ? 'ON' : 'OFF' });
    rows.push({ label: 'TRACK', hdr: true,
                value: 'T' + (t + 1) + '  ' + n + ' STEP' + (n === 1 ? '' : 'S') });
    for (let i = 0; i < n; i++) {
        /* The playing step is marked in the gutter, so the arrangement reads
         * as a list and the playhead as a pointer into it. */
        const playing = m.on && (i === m.pos[t]);
        rows.push({ label: stepLabel(i), hdr: true,
                    value: m.bars[t][i] + (m.bars[t][i] === 1 ? ' BAR' : ' BARS'),
                    mark: playing ? '>' : '' });
    }
    rows.push({ label: '+ ADD STEP', hdr: true, chevron: true });
    if (n > 0) rows.push({ label: 'CLEAR TRACK', hdr: true });
    drawKitList(rows, m.confirmClear ? -1 : m.sel, { topY: 11, h: MV_FOOTER_Y - 1 - 11 });
    drawKitHintRow(MV_FOOTER_Y, songHints());
}
