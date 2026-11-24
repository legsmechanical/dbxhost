/* tests/js/test_song_s8_hidden_active.mjs — the UI survives a track whose active
 * clip is a hidden row, in Track View and Session View, through ticks and saves. */
import { rig, bootSong, step, assert, finish } from './_song_rig.mjs';

const NOTE_SESSION = 50;

async function main() {
const { S, cc, note, tick, tap } = await bootSong();
const { sidecarObject } = await import('../../ui/ui_persistence.mjs');
const { CLIP_SLOTS, CLIP_HID0, NUM_CLIPS } = await import('../../ui/ui_constants.mjs');
const C = CLIP_HID0 + 5;

step('⭐ every per-clip mirror has a place for a hidden row', () => {
    for (const k of ['clipSteps', 'clipNonEmpty', 'clipLength', 'clipLoopStart', 'clipTPS', 'clipPlaybackDir',
                     'clipPlaybackAudioReverse', 'drumClipNonEmpty', 'clipAtHas', 'clipAdaptiveMode',
                     'clipLengthManuallySet', 'auInfo', 'seqArpStepVel', 'seqArpStepInt', 'seqArpStepLoopLen', 'clipProgram'])
        for (let t = 0; t < 8; t++)
            assert(S[k][t].length === CLIP_SLOTS, k + ' has ' + S[k][t].length);
    assert(S.clipSteps[2][C].length === 256 && S.clipLength[2][C] === 16 && S.clipTPS[2][C] === 24, 'defaults');
});

step('⭐ the Session rows are unchanged', () => {
    assert(Array.isArray(S.clipSteps[0][15]) && S.clipSteps[0][15].length === 256, 'row 15');
    assert(NUM_CLIPS === 16, 'NUM_CLIPS');
});

step('⭐⭐ Track View draws and ticks on a hidden clip', () => {
    S.activeTrack = 2;
    S.sessionView = false;
    S.trackActiveClip[2] = C;
    S.clipSteps[2][C][3] = 1;
    S.clipNonEmpty[2][C] = true;
    S.screenDirty = true;
    tick(20);
    note(16 + 3, 100); note(16 + 3, 0);
    tick(30);
    assert(!rig.jsErr, rig.jsErr);
});

step('⭐ Session View draws with a track on a hidden clip', () => {
    cc(NOTE_SESSION, 127); cc(NOTE_SESSION, 0);
    S.sessionView = true;
    S.screenDirty = true;
    tick(20);
    assert(!rig.jsErr, rig.jsErr);
});

step('⭐⭐ the sidecar names the source row, never a hidden one', () => {
    rig.dsp['song_src_2_' + C] = '7';
    const o = sidecarObject();
    assert(o.ac[2] === 7, 'ac ' + o.ac[2]);
    assert(o.ac.every((c) => c >= 0 && c < 16), 'ac ' + JSON.stringify(o.ac));
    S.trackActiveClip[2] = 4;
    assert(sidecarObject().ac[2] === 4, 'a Session row is unchanged');
});

finish('song slice 8: hidden active clip');
}
main();
