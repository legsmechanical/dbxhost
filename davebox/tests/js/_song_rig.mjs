/* The rig the Song mode tests share: the real ui.js, the real dispatch and tick,
 * a recording of every DSP write and LED, and what the OLED was asked to draw. */
import './_bulk_get_stub.mjs';

export const rig = { writes: [], dsp: {}, leds: new Map(), btn: new Map(), jsErr: '', draw: [] };
globalThis.host_system_cmd = () => 0;
globalThis.host_read_file = () => '';
globalThis.host_file_exists = () => false;
globalThis.host_ui_publish = () => false;
globalThis.host_write_file = (p, t) => { if (/jserr/.test(p)) rig.jsErr = String(t); return true; };
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = (k, v) => { rig.writes.push([k, String(v)]); };
/* the automation drain's batched form: "<n>\n" then "<len>\n<text>" per item, key / value pairs */
globalThis.host_module_set_params = (blob) => {
    const it = []; let nl = blob.indexOf('\n'); const n = parseInt(blob.slice(0, nl), 10) || 0; let p = nl + 1;
    for (let i = 0; i < n; i++) { const e = blob.indexOf('\n', p); const len = parseInt(blob.slice(p, e), 10) || 0; p = e + 1; it.push(blob.slice(p, p + len)); p += len; }
    for (let i = 0; i + 1 < it.length; i += 2) rig.writes.push([it[i], it[i + 1]]);
    return true;
};
globalThis.host_module_get_param = (k) => (k in rig.dsp ? rig.dsp[k] : '');
globalThis.shadow_get_param = () => ''; globalThis.shadow_set_param = () => 1;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
globalThis.clear_screen = () => {}; globalThis.print = () => {}; globalThis.fill_rect = () => {};
globalThis.draw_rect = () => {}; globalThis.stipple_rect = () => {}; globalThis.set_pixel = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.move_midi_internal_send = (m) => {
    const a = Array.from(m);
    if ((a[1] & 0xF0) === 0x90) rig.leds.set(a[2], a[3]);
    if ((a[1] & 0xF0) === 0xB0) rig.btn.set(a[2], a[3]);
    return true;
};
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};
globalThis.host_state_subdir = () => 'dAVEBOx';

export const NOTE_SESSION = 50, SHIFT = 49, COPY = 60, DELETE = 119, LEFT = 62, RIGHT = 63, JOG = 3, JOG_TURN = 14, BACK = 51, LOOP = 58;

export async function bootSong() {
    const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
    stubParamPagesDevice();
    await import('../../ui/ui.js');
    const { S } = await import('../../ui/ui_state.mjs');
    const kit = await import('../../ui/ui_movy.mjs');
    const song = await import('../../ui/ui_song.mjs');
    /* dAVEBOx's own names for its pad colors: its DarkGrey is Schwung's
     * DarkGrey2 (the UI imports it aliased the same way). */
    const hcNs = await import('/data/UserData/schwung/shared/constants.mjs');
    const hc = { ...hcNs, DarkGrey: hcNs.DarkGrey2, Blue: hcNs.PureBlue, RoyalBlue: hcNs.AzureBlue };
    S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0;
    S.awaitingProjectSelect = false; S.sessionView = true; S.activeTrack = 0;
    for (let i = 0; i < 8; i++) { S.trackRoute[i] = 0; S.trackChannel[i] = i + 1; S.trackPadMode[i] = 0; }
    S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: 12 }, () => new Array(8).fill(0)));
    kit.setKitHudSink((fam, d) => { rig.draw.push({ fam, d }); });

    const cc = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
    const note = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([d2 > 0 ? 0x90 : 0x80, d1, d2]));
    const tick = (n) => { for (let i = 0; i < (n || 1); i++) globalThis.tick(); };
    const tap = (c) => { cc(c, 127); cc(c, 0); tick(); };
    const chord = () => { cc(SHIFT, 127); cc(NOTE_SESSION, 127); cc(NOTE_SESSION, 0); cc(SHIFT, 0); tick(2); };
    const frame = () => { rig.draw.length = 0; S.screenDirty = true; tick(); return rig.draw.slice(); };
    const header = () => {
        const h = frame().filter((x) => x.fam === 'KitHeaderParamPages').pop();
        return h ? String(h.d.left) + ' | ' + String(h.d.right) : null;
    };
    const prompt = () => { const p = frame().filter((x) => x.fam === 'KitPrompt').pop(); return p ? p.d : null; };
    const list = () => { const p = frame().filter((x) => x.fam === 'KitList').pop(); return p ? p.d : null; };
    const stepDown = (i) => note(16 + i, 100);
    const stepUp = (i) => { note(16 + i, 0); tick(); };
    const padFor = (t, row) => 92 - row * 8 + t;      /* row 0 = the top row */
    const sideFor = (row) => 43 - row;                /* row 0 = the top button */
    const take = () => { const w = rig.writes.filter(([k]) => /^song_/.test(k)); rig.writes.length = 0; return w; };
    /* the held region's menu: jog to a row by its id (no frame drawn, so the
     * polls keep their phase) */
    const menuTo = (id) => {
        const m = song.songRegionMenuRows();
        if (!m) throw new Error('no region menu (for ' + id + ')');
        const at = m.ids.indexOf(id);
        if (at < 0) throw new Error('no ' + id + ' row: ' + m.ids.join(','));
        const d = at - m.sel;
        for (let i = 0; i < Math.abs(d); i++) cc(JOG_TURN, d > 0 ? 1 : 127);
        tick();
    };
    return { S, kit, song, hc, cc, note, tick, tap, chord, frame, header, prompt, list, stepDown, stepUp, padFor, sideFor, take, menuTo };
}

let failed = 0;
export function step(label, fn) {
    try { fn(); console.log(`  ok   — ${label}`); }
    catch (e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
}
export function assert(c, m) { if (!c) throw new Error(m); }
export function finish(name) {
    step('no tick threw', () => assert(!rig.jsErr, rig.jsErr));
    if (failed) { console.error('FAIL: ' + name); process.exit(1); }
    console.log('PASS: ' + name);
    process.exit(0);
}
