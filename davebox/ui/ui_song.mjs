/* ui_song.mjs — SONG MODE: its input, LEDs and screen.
 *
 * A song is a timeline of song-wide REGIONS (dsp/seq8_song.h, sr[]): each one
 * spans every track and holds at most one clip per track. A LINKED region
 * plays Session clips (editing the clip changes every region that links it);
 * a UNIQUE region holds its own copies. Song mode is a world beside the clips:
 *
 *   Shift + Note/Session   between the clip world and the song world
 *   Note/Session           (in the song world) Session View, as everywhere
 *
 * The song world is one view, drawn over Track View: the screen is the whole
 * song (every track), the steps are the timeline, the pads play the active
 * track's instrument. A step is S.songZoom song steps (1/16 notes), on a fixed
 * ladder from a quarter note to 8 bars; 16 steps to a page (< >; Shift + < >
 * zooms, keeping the place).
 *
 * Hold a step: the pads show the Session grid. Tap clips (or a scene's side
 * button) to link them into the region at that step — a new region on an
 * empty step, the same region's track replaced on a step inside one. The step
 * released ends the gesture. Hold a step + Play plays from there; Play alone
 * from the loop start (loop on) or the song start. The song loop: hold Loop,
 * tap the first step, then the last — the loop spans both (more taps move
 * the end; < > page between them); one step tapped and Loop let go — that
 * step alone. A step held first, then Loop: that region at once. A quick tap
 * of Loop toggles it (a hold let go with nothing set does nothing), Delete +
 * Loop clears it. While Loop is on its button blinks; while it is held the
 * steps show the loop in its regions' colors.
 *
 * Editing a region: hold a step inside it past the tap/hold threshold (Track
 * View's, STEP_HOLD_MS) with nothing else pressed and its menu comes up (jog
 * to choose, click to do it): Split here (a linked region's halves both linked), Insert...
 * opens a length on the jog in steps of the zoom, Merge previous / Merge
 * next (stopped only: the region and its neighbor, with any gap between,
 * made one unique region, its play effects still live), Delete removes it,
 * Make unique (a linked region: every track a copy of its own), Color
 * (click, the jog runs the palette with the steps following, click again).
 * Hold a region's step + tap another step: the region now ends where that
 * step ends (never into the next region). Delete + a step in a region deletes it; with a region
 * after it, a prompt asks whether to close the gap (everything after moves
 * left) or leave it.
 *
 * Copy, as everywhere in dAVEBOx: hold Copy, tap a region's step (with Shift:
 * cut), then — Copy still held — tap the step to paste at. Where the paste
 * would land on or run into a region a prompt asks: Overwrite (the paste
 * replaces what is there) or Extend (everything from there moves right).
 * A cut region moves: its source goes, the gap left. A clip tapped into a
 * unique region becomes that track's copy; the region stays unique.
 *
 * The store is the DSP's; S.song is its mirror (song_digest + song_sr).
 * Positions here, as on the wire, are song steps (16 to a bar).
 *
 * Imports from the input and render families are cycled: referenced inside
 * function bodies only.
 *
 * THE FILES. This one is the front: what the rest of the UI calls, re-exported
 * from the parts, which are
 *   ui_song_model     the timeline: positions, regions, names, text, colors
 *   ui_song_queue     edits to the engine: the queue, the answers, the locks
 *   ui_song_poll      the mirror read back: digest, regions, position, mutes
 *   ui_song_dialog    the song's dialogs and menu
 *   ui_song_draw      the song screen
 *   ui_song_leds      the steps, the pads under a hold, the side buttons
 *   ui_song_edit      region edits, copy / paste, links, take-out, the loop
 *   ui_song_input     steps, pads, buttons, entering and leaving
 *   ui_song_clipedit  the region clip editor
 *   ui_song_session   Session edits of clips the song plays
 *   ui_song_sq        recording Session into the song: its prompt, LED, answer
 * (ui_song_bake and ui_song_frame stand on their own.) */
export { SONG_BAR, SONG_MAX_BARS, SONG_ZOOMS, parseSongRegions, songStepPos, songRegionAt, songRegionName, songOwnClipsOn,
         songLenText, SONG_LINKED_GREEN, SONG_COLORS, songColorName, songRegionColor, songDimColor, songTitle,
         songRecording, songLaneRecording } from './ui_song_model.mjs';
export { songUndoRefused, songPrefetchKeys, songPoll, songPollMs, songSnapClips, songPollPos,
         songPollAll } from './ui_song_poll.mjs';
export { songFullCard, songJobLocked, songJobLock, songFlush, songEditsOut,
         songDropQueue } from './ui_song_queue.mjs';
export { songEmptyMirror } from './ui_state.mjs';
export { songSqPress, songSqRecLed } from './ui_song_sq.mjs';
export { songEnter, songReturn, songLeave, songCloseOpen, songOnStepPress, songOnStepRelease, songOnPlay,
         songBackChord, songOnRec, songOnPadPress, songOnPadRelease, songPadsTaken, songOnCC,
         songProjectReset } from './ui_song_input.mjs';
export { songStepColor, songLoopButtonColor, songStepsOwned, paintSongSteps, songGridUp, songHeldGrid,
         songSideColor, paintSongPads } from './ui_song_leds.mjs';
export { songModalUp, songOwnsClick, drawSongModal, songDlgShown, songAnyViewInput } from './ui_song_dialog.mjs';
export { SONG_STRIP_Y, SONG_LANE_Y, SONG_LANE_H, drawSongScreen, songScreenOver } from './ui_song_draw.mjs';
export { songLockLines } from './ui_song_queue.mjs';
export { remoteSong } from './ui_song_remote.mjs';
export { songRegionMenuRows } from './ui_song_edit.mjs';
export { songClipEdUp, songClipEdLabel, songClipEdRegionId, songClipEdTrackMark, songClipEdSidesOff,
         songClipEdExit, songClipEdPlay, songClipEdAssign, songAssignRow } from './ui_song_clipedit.mjs';
export { songSessionAsk, rowSlots, pasteSlots, songPasteAsk } from './ui_song_session.mjs';
