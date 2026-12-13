/* ui_resample.mjs — the SAMPLE MENU and SCENE RESAMPLE (Josh, 2026-10-25).
 *
 * A Sample tap opens one short menu — "pick what you want to do and select
 * how". Session View: Bake scene / Resample scene / Resample clip / Live
 * merge. Track View: Bake clip / Resample clip / Live merge track. The old ways in (tap Sample then a row = bake
 * scene, Shift+Sample = Live Merge) are gone. Bake and Resample go on to the
 * scene picker (pendingSceneBakePicker, `scenePickFor` says which), then that
 * action's options. Back steps back a level; Note/Session tears it all down.
 *
 * RESAMPLE records the scene's audio to a WAV through the engine's
 * `resample_scene` (seq8_resample.c): from a STOPPED transport, the row
 * launches and the take runs bar-exact for Bars (+ Tail) bars. The file lands
 * in the library, so Move's sampler can browse it, never inside the project.
 * It looks and holds the surface as a Post-module PRINT does (ui_print.mjs):
 * the same notices (RESAMPLING / RESAMPLED / RESAMPLE CANCELLED / STOP TO
 * RESAMPLE), Back cancels, every other button is swallowed. The engine's
 * outcome arrives in state_snapshot (S.resampleState / Done / Frames); the
 * file is complete only once the host's sampler stops recording.
 *
 * Input is wired in ui_input_cc.mjs (jog, Back, the picker); this module holds
 * the state transitions and the drawing. */
import * as os from 'os';
import { S } from './ui_state.mjs';
import { showActionPopupFor } from './ui_persistence.mjs';
import { CLIP_HID0, SCENE_LETTERS, clipLetter, PAD_MODE_AUDIO, rtLines } from './ui_constants.mjs';
import { auPick, auUndoClips, dspAnswer } from './ui_audio.mjs';
/* a cycle through ui_sound: used only inside function bodies */
import { flattenStart } from './ui_audio_convert.mjs';
import { songBakeClip } from './ui_song_bake.mjs';
import { songClipEdLabel, songClipEdRegionId } from './ui_song.mjs';
import { hardResetClip } from './ui_editops.mjs';
import { sanitizeName } from './ui_export.mjs';
import { nowMs } from './ui_clock.mjs';
import { drawKitHeader, drawKitList } from './ui_movy.mjs';
import { MoveBack, MoveShift } from '/data/UserData/schwung/shared/constants.mjs';

export const RESAMPLE_DIR = '/data/UserData/UserLibrary/Samples/dAVEBOx/Resample';

/* The engine's states (seq8_resample.c RS_*) */
const RS_IDLE = 0, RS_ARMED = 1, RS_STARTING = 2, RS_RECORDING = 3,
      RS_DONE = 4, RS_CANCELLED = 5, RS_FAILED = 6;

/* Why a take did not run (resample_err), as RESAMPLE FAILED's second line. */
export const RS_ERR_TEXT = {
    1: 'Stop playback first',
    2: 'Clock Follow is on',
    4: 'A merge or bake is running',
    5: 'Could not start',
    6: 'The sampler is busy',
    7: 'The track plays no instrument',
    8: 'The track is muted',
    9: 'No clip is that long',
    10: 'Audio still loading',
};

const TAIL_MAX = 8;
const BARS_MAX = 64;

/* ---- the menu ---------------------------------------------------------- */

/* The row marks (Josh, 2026-12-03; UI_LANGUAGE §5.0): every row here but
 * Live merge asks before it acts — a scene or clip picker, the options, the
 * bake dialog — so it ends in "..."; Live merge arms a notice, no mark. */
const SESSION_ITEMS = [
    { id: 'bake',          label: 'Bake scene...' },       /* the scene picker */
    { id: 'resample',      label: 'Resample scene...' },
    { id: 'resample_clip', label: 'Resample clip...' },    /* the clip picker */
    { id: 'merge',         label: 'Live merge' },
];
const TRACK_ITEMS = [
    { id: 'bake',          label: 'Bake clip...' },        /* the bake dialog */
    { id: 'resample_clip', label: 'Resample clip...' },    /* the active clip's options */
    { id: 'merge',         label: 'Live merge track' },
];

export function resampleRunning() { return S.resampleTake !== null; }

/* Every layer of the Sample flow, for the modal lists. */
export function sampleFlowUp() {
    return S.sampleMenu !== null || S.confirmResample !== null;
}

export function openSampleMenu() {
    S.sampleMenu = { items: S.sessionView ? SESSION_ITEMS : TRACK_ITEMS, sel: 0 };
    S.screenDirty = true;
}

export function closeSampleFlow() {
    S.sampleMenu = null;
    S.confirmResample = null;
    S.scenePickFor = 'bake';
    S.sampleFlow = false;
}

export function sampleMenuRotate(delta) {
    const m = S.sampleMenu;
    if (!m || !delta) return;
    m.sel = Math.max(0, Math.min(m.items.length - 1, m.sel + (delta > 0 ? 1 : -1)));
    S.screenDirty = true;
}

/* The picked item's id; the caller (ui_input_cc) acts on it. */
export function sampleMenuPick() {
    const m = S.sampleMenu;
    if (!m) return null;
    const id = m.items[m.sel].id;
    S.sampleMenu = null;
    S.sampleFlow = true;
    S.screenDirty = true;
    return id;
}

/* Back from the scene picker or a bake dialog that the menu opened. */
export function reopenSampleMenu(sel) {
    const items = S.sessionView ? SESSION_ITEMS : TRACK_ITEMS;
    S.sampleMenu = { items, sel: Math.max(0, Math.min(items.length - 1, sel | 0)) };
    S.screenDirty = true;
}

export function menuIndexOf(id) {
    const items = S.sessionView ? SESSION_ITEMS : TRACK_ITEMS;
    for (let i = 0; i < items.length; i++) if (items[i].id === id) return i;
    return 0;
}

export function drawSampleMenu() {
    clear_screen();
    const m = S.sampleMenu;
    drawKitHeader('SAMPLE', false);
    drawKitList(m.items.map((it) => ({ label: it.label, chevron: !!it.chevron })), m.sel);
}

/* ---- the options ------------------------------------------------------- */

/* A scene's rows: Length, Warm-up, Tail, Start. A clip's add Source (Wet /
 * Dry) after Length, and an Audio clip's In place after that. A unique
 * region's own copy (the region clip editor's; `region`: U2) has no Length:
 * the take is the region. `rows(r)` names them in order. */
function rows(r) {
    if (r.flatten) return ['fx', 'warm', 'start'];   /* Flatten track's (ui_audio_convert) */
    if (r.track < 0) return ['bars', 'warm', 'tail', 'start'];
    return (r.region ? [] : ['bars']).concat(r.audio ? ['src', 'place', 'warm', 'tail', 'start'] : ['src', 'warm', 'tail', 'start']);
}
const rowAt = (r) => rows(r)[r.sel];

/* The picker chose row `c`. A take starts from stopped, so the refusal is up
 * front, before the options. */
export function notPlayingForResample() {
    if (!S.playing) return true;
    showActionPopupFor(2500, 'STOP TO RESAMPLE', 'It plays from the top');
    return false;
}

export function openResampleOptions(c) {
    if (!notPlayingForResample()) { closeSampleFlow(); return; }
    if (S.clockFollowOn) { closeSampleFlow(); showActionPopupFor(2500, 'RESAMPLE FAILED', RS_ERR_TEXT[2]); return; }
    const barsRaw = dspAnswer('resample_bars_' + c);
    if (barsRaw === null) { closeSampleFlow(); showActionPopupFor(2500, 'RESAMPLE FAILED', 'No response', 'Try again'); return; }
    const bars = parseInt(barsRaw, 10) | 0;
    if (bars <= 0) { closeSampleFlow(); showActionPopupFor(2500, 'NOTHING TO', 'RESAMPLE', 'Scene ' + clipLetter(c) + ' is empty'); return; }
    S.confirmResample = { track: -1, clip: c, bars, warm: false, tail: 0, src: 0, dryOk: false,
                          sel: 3, editing: false };
    S.screenDirty = true;
}

/* What track t's notes play: 'schwung', 'move', or null (MIDI out / none). A
 * MIDI track that follows another plays THAT track's instrument. */
function clipInstrument(t) {
    let r = S.trackRoute[t] | 0;
    const to = S.trackMidiTo[t] | 0;
    if (r === 2 && to > 0) r = S.trackRoute[to - 1] | 0;
    return r === 0 ? 'schwung' : r === 1 ? 'move' : null;
}

/* 3B; a unique region's copy by its region, 3 U2 (only the region clip
 * editor has one up) */
function clipName(t, c) { return (t + 1) + (c >= CLIP_HID0 ? ' ' + (songClipEdLabel() || 'U') : clipLetter(c)); }

/* Track t's clip c, from Track View (its active clip) or the Session View clip
 * picker (`from`: 'menu' / 'picker' — where Back returns). Refusals up front. */
export function openClipResampleOptions(t, c, from) {
    if (!notPlayingForResample()) { closeSampleFlow(); return; }
    if (S.clockFollowOn) { closeSampleFlow(); showActionPopupFor(2500, 'RESAMPLE FAILED', RS_ERR_TEXT[2]); return; }
    const inst = clipInstrument(t);
    if (!inst) { closeSampleFlow(); showActionPopupFor(2500, 'NOTHING TO', 'RESAMPLE', 'Track ' + (t + 1) + ' plays MIDI out'); return; }
    const anySolo = S.trackSoloed.some((v) => v);
    if (S.trackMuted[t] || (anySolo && !S.trackSoloed[t])) {
        closeSampleFlow(); showActionPopupFor(2500, 'NOTHING TO', 'RESAMPLE', 'Track ' + (t + 1) + ' is muted'); return;
    }
    /* a region's own copy: the song steps its region covers, "a b" */
    const copy = c >= CLIP_HID0;
    const barsRaw = dspAnswer((copy ? 'resample_span_t' : 'resample_bars_t') + t + '_c' + c);
    if (barsRaw === null) { closeSampleFlow(); showActionPopupFor(2500, 'RESAMPLE FAILED', 'No response', 'Try again'); return; }
    const span = copy ? barsRaw.split(' ').map((v) => parseInt(v, 10) | 0) : [0, 0];
    const steps = span[1] - span[0];
    const bars = copy ? Math.ceil(steps / 16) : parseInt(barsRaw, 10) | 0;
    if (bars <= 0) { closeSampleFlow(); showActionPopupFor(2500, 'NOTHING TO', 'RESAMPLE', 'Clip ' + clipName(t, c) + ' is empty'); return; }
    /* A Move instrument comes back late (it plays out to Move and returns), so
     * its takes start with Warm-up on: the late tail wraps into the loop. */
    /* An Audio clip can be resampled IN PLACE (Josh, 2026-10-30: "audio track
     * clip resample should offer "resample in place" resamples and replaces
     * the current clip with the new sample at default settings"). */
    const audio = S.trackPadMode[t] === PAD_MODE_AUDIO;
    S.confirmResample = { track: t, clip: c, bars, warm: inst === 'move', tail: 0, src: 0,
                          dryOk: inst !== null, from: from || 'menu', audio, inPlace: false, editing: false };
    if (copy) Object.assign(S.confirmResample, { region: songClipEdLabel() || 'U', id: songClipEdRegionId(),
                                                 start: span[0], steps });
    S.confirmResample.sel = rows(S.confirmResample).length - 1;
    S.screenDirty = true;
}

export function resampleOptionsRotate(delta) {
    const r = S.confirmResample;
    if (!r || !delta) return;
    const d = delta > 0 ? 1 : -1;
    if (r.editing) {
        if (rowAt(r) === 'bars') r.bars = Math.max(1, Math.min(BARS_MAX, r.bars + d));
        else if (rowAt(r) === 'tail') r.tail = Math.max(0, Math.min(TAIL_MAX, r.tail + d));
    } else {
        r.sel = Math.max(0, Math.min(rows(r).length - 1, r.sel + d));
    }
    S.screenDirty = true;
}

/* Jog click. Returns true when the take was started. */
export function resampleOptionsClick() {
    const r = S.confirmResample;
    if (!r) return false;
    const row = rowAt(r);
    if (row === 'warm') { r.warm = !r.warm; S.screenDirty = true; return false; }
    /* Source flips like a toggle; In place has none (it records the clip
     * before the track's effects — see startResample). */
    if (row === 'src') { if (r.dryOk && !r.inPlace) r.src = r.src ? 0 : 1; S.screenDirty = true; return false; }
    if (row === 'place') { r.inPlace = !r.inPlace; S.screenDirty = true; return false; }
    if (row === 'fx') { r.post = !r.post; S.screenDirty = true; return false; }
    if (r.flatten) { S.confirmResample = null; flattenStart(r); S.screenDirty = true; return true; }
    if (row === 'tail' && r.region && r.inPlace) return false;      /* (the clip stays as long as its region) */
    if (row === 'bars' || row === 'tail') { r.editing = !r.editing; S.screenDirty = true; return false; }
    return startResample();
}

/* Back: an edit first, then the options themselves — back to the picker they
 * came from, or to the menu (Track View's clip). */
export function resampleOptionsBack() {
    const r = S.confirmResample;
    if (!r) return;
    if (r.editing) { r.editing = false; S.screenDirty = true; return; }
    S.confirmResample = null;
    if (r.flatten) { S.screenDirty = true; return; }      /* back to TRACK CONFIG */
    if (r.track >= 0 && r.from === 'menu') {
        reopenSampleMenu(menuIndexOf('resample_clip'));
        return;
    }
    S.pendingSceneBakePicker = true;
    S.scenePickFor = r.track >= 0 ? 'resample_clip' : 'resample';
    S.screenDirty = true;
}

function barsLabel(n) { return n + (n === 1 ? ' bar' : ' bars'); }
/* "Clip 3B, 4 bars", on a card: 19 characters fit, so a region's copy with a
 * long name or length goes without the word ("3 U12, 200 steps") */
function cardLine(what, tail) {
    const s = what + ', ' + tail;
    return s.length > 19 && what.startsWith('Clip ') ? s.slice(5) : s;
}
/* a region's length: whole bars, or steps */
function stepsLabel(n) { return n % 16 ? n + (n === 1 ? ' step' : ' steps') : barsLabel(n / 16); }

export function drawResampleOptions() {
    clear_screen();
    const r = S.confirmResample;
    const editing = (name) => r.editing && rowAt(r) === name;
    const all = {
        bars:  { label: 'Length',  value: barsLabel(r.bars), editing: editing('bars') },
        /* Dry: the track's own output — a Schwung chain's slot, a Move
         * instrument's Move FX bus — after its effects, at its fader, without
         * the sends and Master FX. Always available on a clip (the '-' is a
         * scene's: UI_LANGUAGE §6, unavailable is said in the value). */
        src:   { label: 'Source',  value: r.dryOk && !r.inPlace ? (r.src ? 'Dry' : 'Wet') : '-' },
        place: { label: 'In place', value: r.inPlace ? 'On' : 'Off' },
        fx:    { label: 'Effects', value: r.post ? 'Post' : 'Pre' },
        warm:  { label: 'Warm-up', value: r.warm ? 'On' : 'Off' },
        tail:  { label: 'Tail',    value: r.region && r.inPlace ? '-' : r.tail ? barsLabel(r.tail) : 'Off', editing: editing('tail') },
        start: { label: r.flatten ? 'Flatten' : 'Start', hdr: true },
    };
    drawKitHeader(r.flatten ? 'FLATTEN TRACK ' + (r.track + 1)
                : r.track >= 0 ? (r.bake ? 'BAKE CLIP ' : 'RESAMPLE CLIP ') + clipName(r.track, r.clip)
                : 'RESAMPLE SCENE ' + clipLetter(r.clip), false);
    drawKitList(rows(r).map((n) => all[n]), r.sel);
}

/* ---- the take ---------------------------------------------------------- */

/* A free name in the folder (the library's Resample folder unless given):
 * the base, then " 2" … " 99". */
function freePath(base, dir) {
    for (let n = 1; n <= 99; n++) {
        const p = (dir || RESAMPLE_DIR) + '/' + base + (n > 1 ? ' ' + n : '') + '.wav';
        const [st] = os.stat(p);
        if (!st) return p;
    }
    return null;
}

/* Clip c of Audio track t starts over (its sample, steps and every setting
 * go, as Shift + Delete takes them), then picks `path`: one undo. */
function takeIntoClip(t, c, path) {
    auUndoClips(t, [c]);
    hardResetClip(t, c, true);
    S.auPicks.push({ t, c, path });
}

/* ---- Live merge on Audio tracks (Josh, 2026-11-02: "live merge for audio
 * tracks should be audio, not sequences (so live recording the track), pre
 * fx.") ----
 *
 * Each Audio track the merge takes in records its sound before its effects to
 * a file of its own in the project's samples folder (the engine's
 * merge_stem / merge_audio). Placement loads each into the clip picked; a
 * track that made no sound keeps its clip, and its file goes. */

/* Before merge_arm: a file for each Audio track in the merge (`solo` = the
 * one track of a Track View merge, -1 = all). */
export function mergeStemsArm(solo) {
    S.mergeStems = [];
    const bpm = (S.bpmMirror > 0 && isFinite(S.bpmMirror)) ? S.bpmMirror : 120;
    for (let t = 0; t < 8; t++) {
        if ((solo >= 0 && t !== solo) || S.trackPadMode[t] !== PAD_MODE_AUDIO) continue;
        const dir = dspAnswer('t' + t + '_au_dir') || '';
        if (!dir) continue;
        /* the tempo in the name: the clip plays it at the tempo it was made at */
        const path = freePath(sanitizeName(S.currentSetName) + ' T' + (t + 1) + ' merge ' + Math.round(bpm) + 'bpm', dir);
        if (!path) continue;
        S.mergeStems.push({ t, path });
        S.pendingDefaultSetParams.push({ key: 'merge_stem', val: t + ' |' + path });
    }
}

/* The merge is over (placed, cancelled, or thrown away by a project load):
 * its files are loaded or removed once the take is written. */
export function mergeStemsSettle() {
    if (!S.mergeStems.length) return;
    S.mergeStemsSettle = { stems: S.mergeStems, at: nowMs() };
    S.mergeStems = [];
}

/* Is the engine holding the transport for the take's last frames? */
export function mergeStemsWriting() {
    const ph = parseInt((dspAnswer('merge_audio') || '0').split(' ')[0], 10) | 0;
    return ph === MS_RECORDING || ph === MS_ENDING;
}

const MS_RECORDING = 3, MS_ENDING = 4, MS_DONE = 5, MS_FAILED = 6;

function removeFile(p) { try { os.remove(p); } catch (e) { /* never written */ } }

function mergeStemsTick() {
    const st = S.mergeStemsSettle;
    if (!st) return;
    const a = (dspAnswer('merge_audio') || '').split(' ').map((v) => parseInt(v, 10) | 0);
    const ph = a[0], mask = a[2], row = a[3];
    /* the file is still being written: wait (a stuck take, not forever) */
    if ((ph === MS_RECORDING || ph === MS_ENDING) && nowMs() - st.at < 10000) return;
    S.mergeStemsSettle = null;
    let placed = 0;
    for (const s of st.stems) {
        const [f] = os.stat(s.path);
        if (ph === MS_DONE && (mask & (1 << s.t)) && row >= 0 && f) {
            takeIntoClip(s.t, row, s.path);
            placed++;
        } else {
            removeFile(s.path);
        }
    }
    if (ph === MS_FAILED) showActionPopupFor(2500, 'LIVE MERGE', 'Audio not recorded');
    else if (placed) showActionPopupFor(2500, 'LIVE MERGE', placed > 1 ? 'Audio recorded to clips' : 'Audio recorded to clip');
}

function startResample() {
    const r = S.confirmResample;
    if (!notPlayingForResample()) { closeSampleFlow(); return false; }
    const bpm = (S.bpmMirror > 0 && isFinite(S.bpmMirror)) ? S.bpmMirror : 120;
    const clip = r.track >= 0;
    /* A clip is named as the MIDI export names it (`mngk 3B`); a scene says so. */
    const what = clip ? clipName(r.track, r.clip) : 'Scene ' + clipLetter(r.clip);
    const len = r.region ? stepsLabel(r.steps) : barsLabel(r.bars);
    const base = sanitizeName(S.currentSetName) + ' ' + what + ' ' +
                 (r.region && r.steps % 16 ? r.steps + 'step ' : r.bars + 'bar ') + Math.round(bpm) + 'bpm';
    /* The directory is the HOST's to create: it hands every level it makes to
     * the user Move runs as. Made here, it would be root's. */
    /* In place: into the project's samples/, where the clip's own sample lives */
    const inPlace = clip && r.audio && r.inPlace;
    const dir = inPlace ? (dspAnswer('t' + r.track + '_au_dir') || '') : '';
    if (inPlace && !dir) { closeSampleFlow(); showActionPopupFor(2500, 'RESAMPLE FAILED', 'No project'); return false; }
    const path = freePath(base, dir);
    if (!path) { closeSampleFlow(); showActionPopupFor(2500, 'RESAMPLE FAILED', 'No free file name'); return false; }
    if (inPlace && r.region) {
        /* the region's clip takes the file only once it is in (song_au_bake),
         * which needs the region the options were opened on */
        closeSampleFlow();
        if (!(r.id > 0)) { showActionPopupFor(2500, 'RESAMPLE FAILED', 'No region'); return false; }
        songBakeClip({ t: r.track, c: r.clip, id: r.id, start: r.start, span: r.steps, path, warm: r.warm,
                       what: cardLine('Clip ' + what, len), bake: !!r.bake });
        return true;
    }
    const common = r.bars + ' ' + (r.warm ? 1 : 0) + ' ' + r.tail;
    /* IN PLACE records the clip BEFORE the track's effects (resample_clip src
     * 2), as Flatten's Pre does: the clip goes on playing through those same
     * effects and the track's fader, so a take that held them would hear them
     * twice (Josh, 2026-11-02: "yes" — In place records without the track's
     * effects, so they apply once). Wet and Dry are for a take kept apart. */
    const src = inPlace ? 2 : (r.dryOk && r.src ? 1 : 0);
    if (clip)
        S.pendingDefaultSetParams.push({ key: 'resample_clip',
            val: r.track + ' ' + r.clip + ' ' + common + ' ' + src + ' |' + path });
    else
        S.pendingDefaultSetParams.push({ key: 'resample_scene', val: r.clip + ' ' + common + ' |' + path });
    S.resampleTake = { path, file: path.slice(RESAMPLE_DIR.length + 1),
                       what: clip ? 'Clip ' + what : what,
                       bars: r.bars + r.tail, len, warm: r.warm, at: nowMs(), seen: false,
                       stopSent: false, shownBar: -1,
                       inPlace: inPlace ? { t: r.track, c: r.clip } : null };
    closeSampleFlow();
    showRunning(S.resampleTake, r.warm ? 'warm-up' : 'starting');
    return true;
}

/* The running notice, as PRINTING's: held until the next one replaces it. */
function showRunning(t, where) {
    t.where = where;
    t.shownWhy = S.resampleRtWhy | 0;
    showActionPopupFor(60000, 'RESAMPLING', cardLine(t.what, where), ...rtLines(t.shownWhy), 'Back cancels');
}

/* Back while a take runs: the transport stop is the cancel. */
export function cancelResample() {
    if (!S.resampleTake) return;
    S.resampleTake.cancel = true;          /* (between two takes nothing runs: a series reads it) */
    S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' });
}

/* The surface while a take runs, as a print holds it: Back cancels; Shift
 * passes; every other button press and release is swallowed. Returns true if
 * it took the event. */
export function resampleModalCC(d1, d2) {
    if (!S.resampleTake) return false;
    if (d1 === MoveShift) return false;
    if (d1 === MoveBack) { if (d2 === 127) cancelResample(); return true; }
    /* knobs, touches and the jog are not buttons; leave them be */
    if ((d1 >= 71 && d1 <= 79) || (d1 >= 102 && d1 <= 109) || d1 === 14 || d1 === 8 || d1 === 9) return false;
    return true;
}

function finish(ms, ...lines) {
    S.pendingDefaultSetParams.push({ key: 'resample_clear', val: '1' });
    S.resampleTake = null;
    showActionPopupFor(ms, ...lines);
}

function sampling() {
    try { return !!host_sampler_is_recording(); } catch (e) { return false; }
}

/* Every tick while a take is up. */
export function resampleTick() {
    /* A take for a clip: the pick goes straight to the engine, the reset
     * through the queue, so the pick waits until the reset has gone */
    for (let i = 0; i < S.auPicks.length; i++) {
        const ip = S.auPicks[i];
        if (S.clearDrainHold ||
                S.pendingDefaultSetParams.some((e) => e.key === 't' + ip.t + '_c' + ip.c + '_hard_reset')) continue;
        S.auPicks.splice(i--, 1);
        auPick(ip.t, ip.c, ip.path, true);
        S.screenDirty = true;
    }
    mergeStemsTick();
    const t = S.resampleTake;
    /* a conversion's takes are auConvertTick's (ui_audio_convert), the
     * export's are pollExportFlatten's (ui_export): this one would put
     * "undefined, bar NaN" on its notice and end it early */
    if (!t || t.convert) return;
    const st = S.resampleState | 0;
    if (st === RS_IDLE) {
        /* The engine has not taken the command yet — it lands within a frame
         * or two. Not at all means it never arrived. */
        if (!t.seen && nowMs() - t.at > 3000) finish(2500, 'RESAMPLE FAILED', 'No response');
        return;
    }
    t.seen = true;
    /* the reason it records in real time, once the engine has said it */
    if (t.where && (S.resampleRtWhy | 0) !== (t.shownWhy | 0) && st >= RS_ARMED && st <= RS_RECORDING) showRunning(t, t.where);
    if (st === RS_ARMED || st === RS_STARTING) return;
    if (st === RS_RECORDING) {
        const frames = S.resampleFrames >>> 0, done = S.resampleDone >>> 0;
        if (!frames) return;
        const bar = Math.min(t.bars, Math.floor(done * t.bars / frames) + 1);
        if (bar !== t.shownBar) { t.shownBar = bar; showRunning(t, 'bar ' + bar + '/' + t.bars); }
        return;
    }
    if (st === RS_DONE) {
        if (!t.stopSent) { t.stopSent = true; S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' }); }
        if (sampling()) return;                    /* the file is still being written */
        const [s] = os.stat(t.path);
        /* What and where, not the file name: the card fits ~18 characters and
         * the name's distinguishing part (scene, length) is at its END — on the
         * device it read "Polite Gate Scene~". BAKED's card shape. */
        if (s && t.inPlace) {
            /* In place: the clip starts over (its sample, steps and every
             * setting go, as Shift + Delete takes them), then picks the take */
            takeIntoClip(t.inPlace.t, t.inPlace.c, t.path);
            finish(2500, 'RESAMPLED', cardLine(t.what, t.len), 'In place');
        }
        else if (s) finish(2500, 'RESAMPLED', cardLine(t.what, t.len), 'In Samples/dAVEBOx');
        else   finish(2500, 'RESAMPLE FAILED', 'Not saved');
        return;
    }
    if (st === RS_CANCELLED) {
        if (sampling()) return;
        try { os.remove(t.path); } catch (e) { /* never written */ }
        finish(1500, 'RESAMPLE CANCELLED');
        return;
    }
    if (st === RS_FAILED) {
        const err = parseInt(host_module_get_param('resample_err'), 10) | 0;
        /* A sampler that refused at the start leaves the scene playing: the
         * take this started is over, so is the playback. */
        if (err === 6 && S.playing) S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' });
        finish(2500, 'RESAMPLE FAILED', RS_ERR_TEXT[err] || 'Could not start');
    }
}
