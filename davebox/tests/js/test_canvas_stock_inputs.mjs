import { openTrackConfigViaMap } from './_map_config.mjs';
/* tests/js/test_canvas_stock_inputs.mjs — a module's fullscreen CANVAS hears
 * what stock Schwung hands it, and its ctx answers what stock's does.
 *
 *   - EXTERNAL MIDI (a keyboard on USB-A) reaches the canvas's onMidi with
 *     `source: 'external'` (stock: dispatchCanvasMidi(data, "external")), and
 *     the note still goes on to the track exactly as it would with no canvas up.
 *   - The JOG TOUCH (note 9) and the knob touches (0-7) reach it as notes
 *     (stock's shim forwards them and its canvas view hands on all internal
 *     MIDI). Note 8 (the master knob's) does not, on either host.
 *   - ctx.sourcePath() names the script's own file, on the fullscreen canvas
 *     and on the hosted bank editor's ctx (the page ctxs: test_canvas_page,
 *     test_canvas_page_door).
 *
 * Driven through the real entry points: onMidiMessageExternal and
 * onMidiMessageInternal, with TRACK CONFIG -> FX 1 opened by the gesture.
 */
import './_bulk_get_stub.mjs';

let failed = 0;
function step(l, fn) { try { fn(); console.log(`  ok   — ${l}`); } catch (e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; } }
function assert(c, m) { if (!c) throw new Error(m); }

const DIR = '/data/UserData/schwung/modules/audio_fx/chainy';
const disk = {};
disk[DIR + '/module.json'] = JSON.stringify({ id: 'chainy', name: 'Chainy', version: '1.0.0',
    capabilities: { chainable: true, component_type: 'audio_fx' } });

/* Everything that leaves dAVEBOx, in order: an external note with a canvas
 * up must leave exactly what it leaves without one. */
const out = [];
const rec = (name) => (...a) => { out.push(name + ':' + a.map((x) => (x && x.length !== undefined && typeof x !== 'string') ? Array.from(x).join(',') : String(x)).join('|')); return 0; };
for (const fn of ['host_system_cmd', 'host_ensure_dir', 'host_remove_dir', 'shadow_save_state_now',
    'host_vol_block', 'host_edit_cc_block', 'stipple_rect', 'draw_line', 'flush_display', 'clear_screen',
    'print', 'fill_rect', 'draw_rect', 'set_pixel', 'move_midi_internal_send', 'set_led', 'host_open_service',
    'host_close_service', 'host_ext_midi_remap_clear', 'host_ext_midi_remap_set', 'host_ext_midi_remap_enable'])
    globalThis[fn] = () => 0;
for (const fn of ['host_send_midi', 'move_midi_inject_to_move', 'shadow_send_midi_to_dsp'])
    globalThis[fn] = rec(fn);
globalThis.text_width = (t) => String(t).length * 6;
globalThis.host_read_file = (p) => (disk[String(p)] !== undefined ? disk[String(p)] : '');
globalThis.host_file_exists = (p) => disk[String(p)] !== undefined;
globalThis.host_ui_publish = () => false;
globalThis.host_write_file = () => true;
globalThis.shadow_get_param = (slot, k) => {
    if (k === 'fx1:module') return 'chainy';
    if (k === 'fx1:chain_params') return JSON.stringify([{ key: 'vol', name: 'Vol', type: 'int', min: 0, max: 127 }]);
    return '';
};
globalThis.shadow_set_param = () => 1;
globalThis.shadow_get_ui_flags = () => 0;
globalThis.host_register_primary = () => true;
globalThis.shadow_get_shift_held = () => 0;
globalThis.host_seed_module_defaults = () => [0, 0];
globalThis.host_module_get_param = () => '';
globalThis.host_module_set_param = rec('host_module_set_param');
globalThis.host_module_set_params = () => true;

async function main() {
    const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
    stubParamPagesDevice();
    await import('../../ui/ui.js');
    const { S } = await import('../../ui/ui_state.mjs');
    const snd = await import('../../ui/ui_sound.mjs');
    const tickmod = await import('../../ui/ui_tick.mjs');
    const ticks = (n) => { for (let i = 0; i < n; i++) { S.tickCount++; S.clockMs += 11; tickmod._tickImpl(); } };
    const internal = (a, b, c) => globalThis.onMidiMessageInternal(new Uint8Array([a, b, c]));
    const external = (a, b, c) => globalThis.onMidiMessageExternal(new Uint8Array([a, b, c]));

    /* the module's canvas records what reaches it, and the ctx it was given */
    const got = [];
    let ctxSeen = null;
    const overlay = { onOpen: (ctx) => { ctxSeen = ctx; },
                      onMidi: (ctx, msg) => { got.push({ source: msg.source, data: Array.from(msg.data) }); return true; },
                      draw: () => {} };
    const io = { loadOverlay: () => ({ overlay, path: DIR + '/canvas.js' }),
                 getParam: () => '', setParam: () => {}, getValue: () => '', setValue: () => {} };
    const openCanvas = () => assert(snd.soundOpenCanvasForTest({ key: 'browser', type: 'canvas', canvas_script: 'canvas.js' }, io),
                                    'canvas did not open');

    step('setup: track 2 a Schwung track, TRACK CONFIG -> FX 1 (Chainy) open', () => {
        globalThis.init();
        S.awaitingProjectSelect = false; S.ledInitComplete = true; S.sessionView = false;
        for (let t = 0; t < 8; t++) S.trackChannel[t] = t + 1;
        S.activeTrack = 1; S.trackRoute[1] = 0;
        ticks(8);
        openTrackConfigViaMap(); ticks(6);
        for (let g = 0; ; g++) {
            const st = snd.soundPickStateForTest();
            if (st.comps[st.row] === 'fx1') break;
            if (g > 30) throw new Error('rig: never reached FX 1 — ' + JSON.stringify(st.labels));
            internal(0xB0, 14, 1); ticks(1);
        }
        internal(0xB0, 3, 127); internal(0xB0, 3, 0); ticks(6);
        assert(snd.soundModuleIdForTest() === 'chainy' && snd.soundCompForTest() === 'fx1',
               'rig: not on Chainy/fx1: ' + snd.soundModuleIdForTest() + '/' + snd.soundCompForTest());
    });

    /* The CONTROL for "the note still plays": what an external note leaves
     * behind with no canvas up. */
    let control = null;
    step('control: an external note with no canvas up', () => {
        out.length = 0;
        external(0x90, 60, 100); ticks(1); external(0x80, 60, 0); ticks(1);
        control = out.slice();
        if (process.env.SHOW) console.log('    ' + control.join(' / '));
        assert(control.length > 0, 'rig: an external note left nothing at all — the control cannot tell');
    });

    step('⭐⭐ external MIDI reaches the canvas as source "external", bytes as they came', () => {
        openCanvas(); ticks(2);
        assert(snd.soundViewForTest() === 23, 'rig: the canvas is not on screen');   /* VIEW_CANVAS */
        got.length = 0; out.length = 0;
        external(0x90, 60, 100); ticks(1); external(0x80, 60, 0); ticks(1);
        const ext = got.filter((m) => m.source === 'external').map((m) => m.data.join(','));
        assert(ext.join(' ') === '144,60,100 128,60,0', 'the canvas heard: ' + JSON.stringify(got));
        assert(!got.some((m) => m.source !== 'external'), 'an external note arrived as internal: ' + JSON.stringify(got));
    });

    step('⭐ ...and the note still goes on to the track, exactly as with no canvas up', () => {
        assert(JSON.stringify(out) === JSON.stringify(control),
               'with the canvas up:\n  ' + out.join('\n  ') + '\nwithout:\n  ' + control.join('\n  '));
    });

    step('⭐⭐ dAVEBOx\'s MIDI In channel filter comes first: a note the project ignores never reaches the canvas', () => {
        const was = S.midiInChannel;
        try {
            S.midiInChannel = 5;
            got.length = 0;
            external(0x90, 64, 100); external(0x80, 64, 0);          /* channel 1: filtered out */
            assert(!got.length, 'a filtered-out note reached the canvas: ' + JSON.stringify(got));
            external(0x94, 64, 100); external(0x84, 64, 0);          /* channel 5: the project\'s */
            const ext = got.map((m) => m.data.join(','));
            assert(ext.join(' ') === '148,64,100 132,64,0', 'control: the channel it listens on: ' + JSON.stringify(got));
        } finally { S.midiInChannel = was; }
        ticks(2);
    });

    step('⭐⭐ only the track its module sits on: a note routed to another track never reaches the canvas', () => {
        const was = S.activeTrack;
        got.length = 0;
        try {
            S.activeTrack = 0;                                        /* the keyboard plays track 1 */
            external(0x90, 65, 100); external(0x80, 65, 0);
        } finally { S.activeTrack = was; }
        assert(!got.length, 'another track\'s note reached the canvas: ' + JSON.stringify(got));
        external(0x90, 65, 100); external(0x80, 65, 0);              /* control: its own track */
        assert(got.length === 2, 'control: its own track\'s note: ' + JSON.stringify(got));
        ticks(2);
    });

    step('⭐⭐ the JOG TOUCH (note 9) reaches the canvas, both edges, as an internal note', () => {
        got.length = 0;
        const hold = S.touchHoldMs; S.touchHoldMs = 0;   /* the flicker filter holds a release (test_touch_hold) */
        try { internal(0x90, 9, 127); ticks(1); internal(0x80, 9, 0); ticks(1); } finally { S.touchHoldMs = hold; }
        const t = got.filter((m) => m.data[1] === 9);
        assert(t.length === 2 && t[0].source === 'internal' && t[0].data[0] === 0x90 && t[1].data[0] === 0x80,
               'the canvas heard: ' + JSON.stringify(got));
    });

    step('a KNOB touch (note 2) reaches the canvas too; note 8 (the master knob) does not', () => {
        got.length = 0;
        const hold = S.touchHoldMs; S.touchHoldMs = 0;
        try {
            internal(0x90, 2, 127); ticks(1); internal(0x80, 2, 0); ticks(1);
            internal(0x90, 8, 127); ticks(1); internal(0x80, 8, 0); ticks(1);
        } finally { S.touchHoldMs = hold; }
        assert(got.filter((m) => m.data[1] === 2).length === 2, 'knob touch: ' + JSON.stringify(got));
        assert(!got.some((m) => m.data[1] === 8), 'note 8 reached the canvas: ' + JSON.stringify(got));
    });

    step('⭐ ctx.sourcePath() on the fullscreen canvas names its script', () => {
        assert(ctxSeen && typeof ctxSeen.sourcePath === 'function', 'no sourcePath on the canvas ctx');
        assert(ctxSeen.sourcePath() === DIR + '/canvas.js', 'sourcePath() = ' + ctxSeen.sourcePath());
    });

    step('⭐ ctx.sourcePath() on the hosted bank editor\'s ctx names the module\'s canvas.js', () => {
        const h = snd.soundHostedCtxForTest();
        assert(h && typeof h.sourcePath === 'function', 'no sourcePath on the hosted ctx');
        assert(h.sourcePath() === DIR + '/canvas.js', 'sourcePath() = ' + h.sourcePath());
    });

    step('CONTROL: with no canvas up, external MIDI reaches no canvas', () => {
        internal(0xB0, 51, 127); internal(0xB0, 51, 0); ticks(3);   /* Back closes the canvas */
        assert(snd.soundViewForTest() !== 23, 'rig: Back did not close the canvas');   /* VIEW_CANVAS */
        got.length = 0;
        external(0x90, 62, 100); ticks(1); external(0x80, 62, 0); ticks(1);
        assert(!got.length, 'a closed canvas heard: ' + JSON.stringify(got));
    });

    if (failed) { console.error('test_canvas_stock_inputs: FAIL'); process.exit(1); }
    console.log('test_canvas_stock_inputs: PASS');
}
main().catch((e) => { console.error(e); process.exit(1); });
