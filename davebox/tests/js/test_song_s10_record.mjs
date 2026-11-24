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

finish('test_song_s10_record');
}
main();
