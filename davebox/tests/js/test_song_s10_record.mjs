/* tests/js/test_song_s10_record.mjs — recording while the song plays: the UI
 * follows the take onto a section's copy, and stands down when the engine
 * refuses or ends a take. */
import { rig, bootSong, step, assert, finish } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, tick, song } = r;

step('the take moving onto a hidden clip mid-take throws nothing', () => {
    S.sessionView = false; S.activeTrack = 1; S.playing = true;
    S.recordArmed = true; S.recordArmedTrack = 1;
    rig.dsp.t1_c17_steps = '1'.padEnd(256, '0');
    rig.dsp.t1_c17_length = '16';
    rig.dsp.t1_c17_pfx_snapshot = new Array(55).fill('1').join(' ');
    S.trackActiveClip[1] = 17;
    song.songPollMs('0 0 0 0 3 0');
    tick(4);
    assert(S.clipSteps[1][17][0] === 1, 'the copy was not read');
    assert(S.recordArmed, 'it disarmed with nothing refused');
});

step('⭐ a refused or cut take disarms the button and says why', () => {
    song.songPollMs('0 0 0 0 4 1');
    tick(2);
    assert(!S.recordArmed, 'the button stayed armed');
    assert(rig.writes.some(([k, v]) => k === 't1_recording' && v === '0'), 'no disarm write');
});

const render = await import('../../ui/ui_render.mjs');
step('stretch, span and readout', () => {
    S.playing = false; S.recordArmed = false; S.sessionView = false; S.activeTrack = 1;
    S.trackActiveClip[1] = 17; S.trackQueuedClip[1] = -1; S.trackCurrentPage[1] = 0;
    S.clipLength[1][17] = 16; S.clipTPS[1][17] = 24; S.clipLoopStart[1][17] = 0;
    S.heldStep = 14; S.heldStepBtn = 14; S.heldStepNotes = [60]; S.stepBtnPressedTick[14] = -1;
    S.stepEditGate = 24; S.activeBank = 0; S.heldExtend = null;
    rig.writes.length = 0;
    r.note(16 + 2, 100);
    const w = rig.writes.find(([k]) => k === 't1_c17_step_14_gate');
    assert(w && w[1] === '48', 'a tap before the held step wrapped: ' + JSON.stringify(w));
    r.note(16 + 2, 0);
    S.heldStep = 14; S.heldStepBtn = 14; S.heldStepNotes = [60]; S.stepBtnPressedTick[14] = -1;
    S.stepEditGate = 4 * 24;                 /* rings 2 steps past the end */
    const cell = render.heldStepCells()[2];
    assert(cell.text === '+2' && /\+2 STEPS/.test(cell.name), 'readout ' + cell.text + ' / ' + cell.name);
    S.stepEditGate = 34 * 24;
    assert(render.heldStepCells()[2].name === 'Length +2 BARS', render.heldStepCells()[2].name);
    S.stepEditGate = 4 * 24;
    const seen = new Set();
    for (const ms of [0, 230, 460, 690]) {
        S.clockMs = ms; S.screenDirty = true; rig.leds.clear(); tick(2);
        seen.add(rig.leds.get(16 + 15));
        assert(rig.leds.get(16 + 14) === 56 || !rig.leds.has(16 + 14), 'step 15 is not in the span');
        assert(rig.leds.get(16 + 0) !== 56, 'the span wrapped to step 1');
    }
    assert(seen.has(56), 'the last step never lit: ' + [...seen]);
    S.heldStep = -1; S.heldStepBtn = -1; S.heldStepNotes = [];
});

finish('test_song_s10_record');
}
main();
