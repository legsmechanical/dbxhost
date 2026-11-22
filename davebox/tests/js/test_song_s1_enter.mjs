/* tests/js/test_song_s1_enter.mjs — the Song mode shell, through the real
 * dispatch: Shift + Note/Session enters it from either view, the OLED shows the
 * section list, a plain Note/Session lands on Session, and Loop is not
 * Performance Mode here. */
import { rig, bootSong, step, assert, finish, NOTE_SESSION, SHIFT, LOOP, JOG } from './_song_rig.mjs';

async function main() {
const { S, cc, tick, tap, chord, frame, header } = await bootSong();
const screenIs = (fam) => frame().some((x) => x.fam === fam);
tick(2);

step('control: Session draws its overview, not the song', () => {
    assert(!S.songView, 'starts in Song mode');
    assert(header() === null, 'the session overview drew a section header');
});

step('⭐⭐ Shift + Note/Session from Session: Song mode, the list header on the OLED', () => {
    chord();
    assert(S.songView && S.sessionView, 'view flags ' + S.songView + '/' + S.sessionView);
    assert(header() === 'SECTIONS 1-16 | EMPTY', 'header: ' + header());
});

step('⭐ the empty list says how to begin', () => {
    const l = frame().filter((x) => x.fam === 'KitList').pop();
    assert(l && l.d.opts.emptyMsg === 'HOLD A STEP + SCENE', JSON.stringify(l && l.d.opts));
});

step('⭐⭐ a plain Note/Session lands on Session, and stays there on release', () => {
    tap(NOTE_SESSION);
    assert(!S.songView && S.sessionView, 'view flags ' + S.songView + '/' + S.sessionView);
    assert(header() === null, 'still drawing the list');
});

step('⭐⭐ Shift + Note/Session from Track View: Song mode', () => {
    tap(NOTE_SESSION);
    assert(!S.sessionView, 'setup: Track View');
    chord();
    assert(S.songView && S.sessionView, 'view flags ' + S.songView + '/' + S.sessionView);
    assert(header() === 'SECTIONS 1-16 | EMPTY', 'header: ' + header());
});

step('⭐ the chord again, already in Song mode: nothing changes', () => {
    chord();
    assert(S.songView && S.sessionView, 'left Song mode');
});

step('⭐ from Song mode to Track View and back by the chord', () => {
    tap(NOTE_SESSION);                        /* Session */
    tap(NOTE_SESSION);                        /* Track */
    assert(!S.songView && !S.sessionView, 'setup');
    chord();
    assert(S.songView, 'not back in Song mode');
});

step('⭐ the chord off an overview does nothing (a screen is up)', () => {
    tap(NOTE_SESSION);
    assert(!S.songView, 'setup');
    S.tapTempoOpen = true;
    chord();
    assert(!S.songView, 'entered Song mode over an open screen');
    S.tapTempoOpen = false;
    tick(2);
});

step('⭐ Loop in Song mode is not Performance Mode', () => {
    chord();
    assert(S.songView, 'setup');
    cc(LOOP, 127); tick(); cc(LOOP, 0); tick();
    cc(LOOP, 127); cc(LOOP, 0); cc(LOOP, 127); cc(LOOP, 0); tick();
    assert(!S.perfViewLocked && !S.loopHeld, 'Performance Mode opened');
    assert(S.songView, 'left Song mode');
});

step('⭐ the jog press still raises the Session bank map, and Song mode survives it', () => {
    cc(JOG, 127);
    assert(S.bankMapUp && S.bankMapKind === 'session', 'no map');
    cc(JOG, 0); tick(2);
    assert(!S.bankMapUp && S.songView, 'after the map: ' + S.bankMapUp + '/' + S.songView);
});

step('⭐ a knob touch shows the Session mixer over the list, as it does in Session', () => {
    assert(S.songView, 'setup');
    S.knobTouched = -1;
    globalThis.onMidiMessageInternal(new Uint8Array([0x90, 0, 127]));
    const during = frame();
    assert(!during.some((x) => x.fam === 'KitHeaderParamPages' && /SECTIONS/.test(String(x.d.left))), 'the list stayed up under a knob touch');
    globalThis.onMidiMessageInternal(new Uint8Array([0x80, 0, 0]));
    tick(60); S.cardHoldUntil = -1; tick(2);
    assert(header() === 'SECTIONS 1-16 | EMPTY', 'the list did not come back: ' + header());
});

step('⭐ a view change that bypassed Note/Session ends Song mode at the next press', () => {
    assert(S.songView, 'setup');
    S.sessionView = false;
    globalThis.onMidiMessageInternal(new Uint8Array([0x90, 16, 100]));
    globalThis.onMidiMessageInternal(new Uint8Array([0x80, 16, 0]));
    assert(!S.songView, 'Song mode survived in Track View');
    S.sessionView = true; tick(2);
    chord();
    assert(S.songView, 'back');
});

await (async () => {
    const bridge = await import('../../ui/ui_dsp_bridge.mjs');
    step('⭐ a project load opens in Session, not the last song', () => {
        S.currentSetUuid = 'test-uuid';
        bridge.restoreUiSidecar(false);
        assert(!S.songView, 'still in Song mode after a load');
        assert(S.song.count === 0, 'the old mirror survived');
    });
})();

finish('song S1 — enter, leave, the list header');
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
