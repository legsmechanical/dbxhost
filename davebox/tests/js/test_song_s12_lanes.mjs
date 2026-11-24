/* tests/js/test_song_s12_lanes.mjs — song lanes from the UI: a bus knob turned
 * while the song plays with Record on records into the song; stopped, it moves
 * the resting value; a track's knob is not the song's; the Song menu lists the
 * lanes and clears one or all after a confirm. */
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

step('⭐ the Song menu lists the lanes and clears one after a confirm', () => {
    rig.dsp.song_digest = '1 16 0 0 0 0 0 0 0|' + new Array(16).fill(1).join('.');
    for (let t = 0; t < 8; t++) rig.dsp['song_rg_' + t] = t === 0 ? '1|0:16:0:1:0;' : '0|';
    rig.dsp.song_pa = '2|0:master_fx:fx1:cutoff,12;0:send_fx:b:fx1:mix,3;';
    chord(); tick(2);
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    assert(S.songMenu && S.songMenu.lanes.length === 2, 'menu ' + JSON.stringify(S.songMenu));
    cc(JOG, 127); cc(JOG, 0); tick();                  /* Song Lanes is the first row */
    assert(S.songMenu.page === 'lanes', 'the lane list did not open');
    assert(song.songLaneLabel('0:master_fx:fx1:cutoff') === 'MST FX1 CUTOFF', song.songLaneLabel('0:master_fx:fx1:cutoff'));
    rig.writes.length = 0;
    cc(JOG, 127); cc(JOG, 0); tick();
    assert(S.songConfirm && S.songConfirm.kind === 'lane', 'no confirm');
    assert(!rig.writes.some(([k]) => k === 'song_pa_del'), 'cleared before OK');
    cc(JOG_TURN, 127); cc(JOG, 127); cc(JOG, 0); tick();
    assert(rig.writes.some(([k, v]) => k === 'song_pa_del' && v === '0:master_fx:fx1:cutoff'), JSON.stringify(rig.writes));
    assert(S.songMenu.lanes.length === 1, 'the list kept the lane');
    cc(JOG_TURN, 1); tick(); cc(JOG, 127); cc(JOG, 0); tick();
    assert(S.songConfirm && S.songConfirm.kind === 'lanes', 'Clear All did not ask');
    cc(JOG_TURN, 127); cc(JOG, 127); cc(JOG, 0); tick();
    assert(rig.writes.some(([k]) => k === 'song_pa_clear'), 'Clear All did not clear');
    cc(BACK, 127); cc(BACK, 0); tick();
    assert(S.songMenu && S.songMenu.page === 'main', 'Back did not return to the menu');
    cc(BACK, 127); cc(BACK, 0); tick();
    assert(!S.songMenu, 'Back did not close the menu');
});

finish('test_song_s12_lanes');
}
main();
