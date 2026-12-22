/* ui_project_convert.mjs — Convert to Move...: give a native project the Move
 * layer, for Move's own instruments.
 *
 * One way only (Josh, 2026-12-22): a Move project has no such row. The tag
 * changes and the session starts again on the same project; no track, clip or
 * sound is touched. A tag that does not take restarts nothing. */

import { S } from './ui_state.mjs';
import { projectIdOfEntry, showActionPopupFor } from './ui_persistence.mjs';
import { reopenInMode, showMenuInfo } from './ui_dialogs.mjs';
import { engineSaveState } from './ui_engine.mjs';

export const CONVERT_ROW = 'Convert to Move...';

function busy() {
    if (S.playing || S.recordArmed || S.recordCountingIn) { showMenuInfo('Stop playback', 'to convert the', 'project.'); return true; }
    if (S.resampleTake || S.pendingTrackConvert || S.auApply || S.exportFlatten) { showMenuInfo('Something is still', 'recording.'); return true; }
    return false;
}

/* The menu row (native projects only). */
export function requestProjectConvert() {
    if (S.projectConvert || busy()) return;
    S.menuAsk = { title: 'CONVERT TO MOVE', lines: ['Run this project with Move?', 'dAVEBOx restarts.'], yes: () => {
        if (busy()) return;                  /* the question can stay up while the project moves on */
        S.globalMenuOpen = false;
        S.projectConvert = projectIdOfEntry(S.currentSetUuid);
    } };
    S.menuAskSel = 1;                        /* opens on No */
    S.screenDirty = true;
}

/* Tick context: reads the project list. */
export function projectConvertTick() {
    const project = S.projectConvert;
    if (!project) return;
    S.projectConvert = null;
    /* another project may have opened since the Yes */
    if (S.awaitingProjectSelect || projectIdOfEntry(S.currentSetUuid) !== project) return;
    engineSaveState();                       /* a sound just tweaked: the restart would lose it */
    if (!reopenInMode('move')) showActionPopupFor(4000, 'NOT CONVERTED', 'Could not restart it.', 'It still opens as before.');
}
