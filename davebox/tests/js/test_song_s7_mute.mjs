/* tests/js/test_song_s7_mute.mjs — recording mutes in Song mode, through the real
 * dispatch: Record, the knob-touch gesture, the clear confirm, the mirror. */
import { rig, bootSong, step, assert, finish, DELETE, SHIFT, JOG, BACK } from './_song_rig.mjs';

const REC = 86, MUTE = 88, NOTE_SESSION = 50;

async function main() {
const { S, song, hc, cc, note, tick, tap, chord, prompt, take } = await bootSong();
const json = (x) => JSON.stringify(x);
const cell = 'x.x.x.x.x.x.x.x';
rig.dsp.song_digest = `5 2 0 0 0 0 0|${new Array(16).fill(1).join('.')}`;
rig.dsp.song_page_0 = [0, 1].map((s) => `${s}:0:0:${cell};`).join('');
rig.dsp.song_pos = '0 0 0 0 -1';
rig.dsp.song_ms = '0 0 0 0';
tick(2);
chord();
tick(9);
assert(S.songView && S.song.count === 2, 'setup');
const allWrites = () => { const w = rig.writes.slice(); rig.writes.length = 0; return w; };

step('⭐⭐ Record in Song mode writes song_rec and arms no take', () => {
    allWrites();
    tap(REC);
    const w = allWrites();
    assert(w.some(([k, v]) => k === 'song_rec' && v === '1'), 'keys: ' + json(w));
    assert(S.song.rec && !S.recordArmed, 'mirror ' + S.song.rec + ' armed ' + S.recordArmed);
});

step('⭐ the Record button is red while it is on', () => {
    rig.dsp.song_ms = '0 0 1 0';
    S.screenDirty = true; tick(12);
    assert(rig.btn.get(REC) === hc.Red, 'LED ' + rig.btn.get(REC));
});

step('⭐⭐ Mute + knob touch writes only tN_mute: the DSP records it', () => {
    allWrites();
    cc(MUTE, 127);
    note(2, 127); note(2, 0);
    cc(MUTE, 0);
    tick();
    const w = allWrites().filter(([k]) => /mute|solo|song_/.test(k));
    assert(json(w) === json([['t2_mute', '1']]), 'keys: ' + json(w));
    assert(S.songView, 'stayed in Song mode');
});

step('⭐⭐ a change the song plays reaches the mirror, in any view', () => {
    rig.dsp.mute_state = '00000100'; rig.dsp.solo_state = '01000000';
    song.songPollMs('1 0 1 1');
    song.songPollMs('1 0 1 2');
    assert(S.trackMuted[5] && !S.trackMuted[2] && S.trackSoloed[1], 'mirror');
    rig.dsp.mute_state = '00000000'; rig.dsp.solo_state = '00000000';
    song.songPollMs('1 0 1 2');
    assert(S.trackMuted[5], 'an unchanged rev read the state again');
    song.songPollMs('1 0 1 3');
    assert(!S.trackMuted[5], 'cleared');
});

step('⭐ the poll asks for it in every view', () => {
    const seen = [];
    const old = globalThis.host_module_get_params;
    globalThis.host_module_get_params = (x) => { seen.push(String(x)); return old ? old(x) : ''; };
    const was = S.songView;
    S.songView = false;
    tick(12);
    S.songView = was;
    globalThis.host_module_get_params = old;
    assert(seen.some((x) => x.includes('song_ms')), 'not polled outside Song mode');
});

step('⭐ a full store says so once', () => {
    S.actionPopupEndTick = -1;
    song.songPollMs('512 1 1 3');
    assert(S.song.msFull, 'mirror');
    assert(S.actionPopupEndTick > 0, 'no popup');
    S.actionPopupEndTick = -1;
    song.songPollMs('512 1 1 3');
    assert(S.actionPopupEndTick === -1, 'said twice');
    song.songPollMs('1 0 1 3');
});

step('⭐⭐ Delete + Mute asks first, and OK writes song_ms_clear', () => {
    allWrites();
    cc(DELETE, 127); cc(MUTE, 127); cc(MUTE, 0); cc(DELETE, 0); tick();
    assert(S.songConfirm && S.songConfirm.kind === 'ms', 'no confirm');
    assert(!allWrites().some(([k]) => /song_ms_clear|mute_all/.test(k)), 'wrote before the confirm');
    assert(!S.muteHeld && !S.deleteHeld, 'a modifier is stuck');
    S.songConfirm.sel = 0;
    tap(JOG);
    const w = allWrites();
    assert(w.some(([k]) => k === 'song_ms_clear'), 'keys: ' + json(w));
    assert(!w.some(([k]) => k === 'mute_all_clear'), 'it also cleared the live mutes');
    assert(!S.songConfirm && S.song.msCount === 0, 'mirror');
});

step('⭐ Back cancels the confirm', () => {
    song.songPollMs('3 0 1 3');
    cc(DELETE, 127); cc(MUTE, 127); cc(MUTE, 0); cc(DELETE, 0); tick();
    assert(S.songConfirm, 'no confirm');
    allWrites();
    tap(BACK);
    assert(!S.songConfirm && !allWrites().some(([k]) => k === 'song_ms_clear'), 'Back cleared it');
});

step('⭐ with nothing recorded, Delete + Mute is the ordinary clear', () => {
    song.songPollMs('0 0 1 3');
    S.trackMuted[4] = true;
    allWrites();
    cc(DELETE, 127); cc(MUTE, 127); cc(MUTE, 0); cc(DELETE, 0); tick(2);
    assert(!S.songConfirm, 'asked with nothing to clear');
    assert(!S.trackMuted[4], 'the ordinary clear did not run');
});

step('⭐ Record again turns it off', () => {
    allWrites();
    tap(REC);
    const w = allWrites();
    assert(w.some(([k, v]) => k === 'song_rec' && v === '0'), 'keys: ' + json(w));
    rig.dsp.song_ms = '0 0 0 3';
});

step('⭐ outside Song mode Record is the ordinary Record', () => {
    S.song.rec = false;
    cc(NOTE_SESSION, 127); cc(NOTE_SESSION, 0); tick(2);
    assert(!S.songView, 'left');
    allWrites();
    S.playing = false;
    assert(song.songOnRec() === false, 'Song mode took Record outside itself');
});

finish('song slice 7: recording mutes');
}
main();
