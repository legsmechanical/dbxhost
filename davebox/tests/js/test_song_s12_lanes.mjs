/* tests/js/test_song_s12_lanes.mjs — song lanes from the UI: a bus knob turned
 * while the song plays with Record on records into the song; stopped, it moves
 * the resting value; a track's knob is not the song's. (Song lanes have no
 * Song-mode screen in this version.) */
import { rig, bootSong, step, assert, finish } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, tick, chord } = r;
const auto = await import('../../ui/ui_automation.mjs');
const song = await import('../../ui/ui_song.mjs');
const SHIFT = 49, JOG = 3, JOG_TURN = 14, BACK = 51;
const drain = () => { tick(3); const w = rig.writes.filter(([k]) => /^song_pa/.test(k)); rig.writes.length = 0; return w; };

step('⭐ a bus knob turned while the song plays with Record on records into the song', () => {
    S.playing = true; S.song.run = true; S.song.rec = true; rig.writes.length = 0;
    assert(auto.automationSongLaneEdit(0, 'master_fx:fx1:cutoff', '0.5', '0.25'), 'not taken as a song lane');
    const w = drain();
    assert(w.some(([k, v]) => k === 'song_pa_rest' && v === '0:master_fx:fx1:cutoff 4096'), 'no first rest: ' + JSON.stringify(w));
    assert(w.some(([k, v]) => k === 'song_pa_rec' && v === '0:master_fx:fx1:cutoff 8192'), 'no record: ' + JSON.stringify(w));
});

step('the same knob with Record off records nothing', () => {
    S.song.rec = false;
    auto.automationSongLaneEdit(0, 'master_fx:fx1:cutoff', '0.6', '0.5');
    assert(!drain().some(([k]) => k === 'song_pa_rec'), 'it recorded');
});

step('stopped, the turn is where the parameter rests', () => {
    S.playing = false; S.song.run = false;
    auto.automationSongLaneEdit(0, 'send_fx:a:fx2:mix', '0.75', '0.1');
    const w = drain();
    assert(w.some(([k, v]) => k === 'song_pa_rest' && v === '0:send_fx:a:fx2:mix 12287 1'), JSON.stringify(w));
});

step("⭐ a Move bus insert is the TRACK's, never a song lane (ruled: \"track\")", () => {
    S.playing = true; S.song.run = true; S.song.rec = true;
    assert(!auto.automationSongLaneEdit(0, 'move_fx:2:fx1:cutoff', '0.5', '0.2'), 'a Move bus went to the song');
    S.playing = false; S.song.run = false; S.song.rec = false;
    drain();
});

step("a track's own knob is never a song lane", () => {
    S.playing = true; S.song.run = true; S.song.rec = true;
    assert(!auto.automationSongLaneEdit(2, 'synth:cutoff', '0.5', '0.2'), 'a track knob went to the song');
    auto.automationParamEdit(-1, 0, 0, 'master_fx:fx1:drive', '0.5', '0.2');
    assert(drain().some(([k, v]) => k === 'song_pa_rec' && v.indexOf('0:master_fx:fx1:drive') === 0), 'the bus path did not reach the song');
    S.playing = false; S.song.run = false; S.song.rec = false;
});

finish('test_song_s12_lanes');
}
main();
