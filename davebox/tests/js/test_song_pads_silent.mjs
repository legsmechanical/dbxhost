/* tests/js/test_song_pads_silent.mjs — the engine plays the pads itself, straight
 * from the hardware, so a pad the song screen takes must be muted there too: while
 * a step is held (the pads are Session clips) and while a song dialog is up. With
 * neither, the pads are the selected track's instrument and must sound. Read off
 * the padmap the UI last sent (token 33: muted), through the real dispatch. */
import { rig, bootSong, step, assert, finish, SHIFT, JOG, BACK } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, note, tick, chord, stepDown, stepUp, padFor } = r;
for (let t = 0; t < 8; t++) { S.clipNonEmpty[t][0] = true; S.clipLength[t][0] = 16; }
rig.dsp.song_pos = '0 0 0';
rig.dsp.song_digest = '1 32 0 0 0 0 0 0 1|';
rig.dsp.song_sr = '1|1:0:32:0:1:0.-1.-1.-1.-1.-1.-1.-1;';
S.dspInboundEnabled = true;
S.sessionView = false; tick(2);
chord(); tick(8);
let map = null;
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => { if (/^t\d_padmap$/.test(k)) map = String(v).split(' '); base(k, v); };
}
const muted = () => (map ? map[32] : null);
const shiftTap = () => { cc(SHIFT, 127); tick(); cc(SHIFT, 0); tick(); };   /* a fresh map whatever was sent before */

step('the song screen, nothing held: the pads play', () => {
    assert(S.songView, 'not in the song');
    shiftTap();
    assert(muted() === '0', 'muted ' + muted());
});
step('a held step mutes them before a pad can be pressed, and through it', () => {
    stepDown(8); tick();
    assert(S.songHeld, 'no hold');
    assert(muted() === '1', 'a held step: muted ' + muted());
    note(padFor(0, 0), 100); tick();
    assert(rig.writes.some(([k]) => k === 'song_link'), 'the pad made no region');
    assert(muted() === '1', 'after the pad: muted ' + muted());
    note(padFor(0, 0), 0); tick();
});
step('the step let go: they play again', () => {
    stepUp(8); tick();
    assert(muted() === '0', 'muted ' + muted());
});
step('the same over a region (its menu up)', () => {
    stepDown(0); tick(40);
    assert(S.songHeld && S.songHeld.menu, 'no region menu');
    assert(muted() === '1', 'muted ' + muted());
    stepUp(0); tick();
    assert(muted() === '0', 'let go: muted ' + muted());
});
step('a song dialog mutes them, and Back gives them back', () => {
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick(2);
    assert(S.songDlg, 'no song menu');
    assert(muted() === '1', 'muted ' + muted());
    cc(BACK, 127); cc(BACK, 0); tick(2);
    assert(!S.songDlg, 'the menu stayed');
    assert(muted() === '0', 'closed: muted ' + muted());
});
finish('test_song_pads_silent');
}
main().catch((e) => { console.error(e); process.exit(1); });
