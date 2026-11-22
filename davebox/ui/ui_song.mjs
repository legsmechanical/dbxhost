/* ui_song.mjs — SONG MODE: its input, LEDs and screen.
 *
 * Entered with Shift + Note/Session; a plain Note/Session leaves to Session
 * View. S.sessionView stays true underneath, so the mixer banks and Up/Down
 * work as they do in Session; this module takes the steps, the pads, the side
 * buttons and the arrows while nothing else is on the screen.
 *
 *   OLED   the section list: number, scene, length; the position in the header
 *   pads   the selected section, one lit cell per track
 *   steps  sections 1-16 of the page
 *   sides  the scene rows
 *
 * Imports from the input and render families are cycled: referenced inside
 * function bodies only. */
import { S } from './ui_state.mjs';
import { LED_OFF, MoveLoop } from './ui_constants.mjs';
import { Blue, MoveLeft, MoveRight } from '/data/UserData/schwung/shared/constants.mjs';
import { setLED } from '/data/UserData/schwung/shared/input_filter.mjs';
import { drawKitHeaderParamPages, drawKitList } from './ui_movy.mjs';
import { atRestUnderSong } from './ui_input_cc.mjs';

export const SONG_PAGE_SECTIONS = 16;

export function songEmptyMirror() {
    return { rev: -1, count: 0, sel: 0, loopSet: false, loopOn: false, loopA: 0, loopB: 0,
             sec: [], sceneLen: new Array(16).fill(1) };
}

export function songEnter() {
    S.songView = true;
    S.songHeld = null;
    S.songMenu = false;
    S.songConfirm = null;
}

export function songLeave() {
    S.songView = false;
    S.songHeld = null;
    S.songMenu = false;
    S.songConfirm = null;
}

/* Song mode lives on top of Session View. Anything that moved the view away
 * without passing through Note/Session ends it. */
function songLive() {
    if (!S.songView) return false;
    if (!S.sessionView) { songLeave(); return false; }
    return true;
}
function songAtRest() {
    return atRestUnderSong() && !S.bankMapUp;
}

/* A step's state. Playing, unique, outside-the-loop and "where an ended song
 * would be" join this list with their slices; the colour comes from the table. */
export function songStepState(i) {
    return i < S.song.count ? 'linked' : 'empty';
}
export const SONG_STEP_COLORS = { empty: LED_OFF, linked: Blue };
export function songStepColor(i) { return SONG_STEP_COLORS[songStepState(i)]; }

export function paintSongSteps() {
    const base = S.songPage * SONG_PAGE_SECTIONS;
    for (let k = 0; k < SONG_PAGE_SECTIONS; k++) setLED(16 + k, songStepColor(base + k));
}
export function paintSongPads() {
    for (let row = 0; row < 4; row++)
        for (let t = 0; t < 8; t++) setLED(92 - row * 8 + t, LED_OFF);
}
export function songSideColor() { return LED_OFF; }

export function songModalUp() { return false; }
export function drawSongModal() {}

export function drawSongScreen() {
    const first = S.songPage * SONG_PAGE_SECTIONS;
    drawKitHeaderParamPages('SECTIONS ' + (first + 1) + '-' + (first + SONG_PAGE_SECTIONS), 'EMPTY', true);
    drawKitList([], -1, { emptyMsg: 'HOLD A STEP + SCENE' });
}

export function songOnStepPress() {
    if (!songLive()) return false;
    return songAtRest();
}
export function songOnStepRelease() {
    if (!songLive()) return false;
    return songAtRest();
}
export function songOnPadPress(d1) {
    if (d1 < 68 || d1 > 99 || !songLive()) return false;
    if (!songAtRest()) return false;
    S.songPadsDown.add(d1);
    return true;
}
export function songOnPadRelease(d1) {
    return S.songPadsDown.delete(d1);
}

/* Returns true when the CC is Song mode's. */
export function songOnCC(d1, d2) {
    if (!songLive()) return false;
    /* Performance Mode is Session View's. */
    if (d1 === MoveLoop && !S.loopHeld) return true;
    if (!songAtRest()) return false;
    if (d1 >= 40 && d1 <= 43) return true;
    if (d1 === MoveLeft || d1 === MoveRight) return true;
    return false;
}
