/* dAVEBOx → Ableton (.ablbundle) export — orchestration (Phase 1 skeleton).
 *
 * Architecture (see notes/ableton-export-plan.md, Phase 0 RESULT):
 *  - JS builds Song.abl (text JSON — host_write_file is safe for text) + a small
 *    args manifest, then fires a one-shot on-device packager.
 *  - export/pack.py (shipped in the module dir) does the binary work: copy sample
 *    files + build the store-mode .ablbundle ZIP. Invoked via host_system_cmd
 *    (stock Schwung) running /usr/bin/python3 (stock on Move). Fully offline.
 *
 * Phase 1 scope: menu entry + transport guard + a minimal valid 8x16 bundle
 * (every track gets a Dummy Drift instrument — Live rejects a track with no
 * device; 16 empty scenes; tempo from dAVEBOx). No instrument mapping / no baked
 * MIDI / no samples yet (Phases 2-5).
 *
 * The menu action runs in MIDI-handler context where get_param returns null, so
 * exportSession() only sets a pending flag; pollPendingExport() does the work
 * from tick() (get_param-safe), matching the codebase's defer-to-tick idiom.
 */

import { S, conductorTrackIdx } from './ui_state.mjs';
import { nowMs } from './ui_clock.mjs';
import { slotIndex, DAVEBOX_HOST_DIR, SLOT_LEVEL_MAX, engineGet, engineGetSlotParam, moveBusForChannel, moveBusComp } from './ui_engine.mjs';
import { stripParseWire, stripMidHz } from './ui_strip.mjs';
import { showActionPopup, showActionPopupFor } from './ui_persistence.mjs';
import { midiFxLeftOut } from './ui_print.mjs';
import { NUM_TRACKS, NUM_CLIPS, ACTION_POPUP_MS, PAD_MODE_CONDUCT, PAD_MODE_AUDIO, PAD_MODE_SLICER, padSampled, SCENE_LETTERS, clipLetter } from './ui_constants.mjs';
/* a cycle (ui_resample imports sanitizeName from here): used only inside
 * function bodies */
import { RS_ERR_TEXT } from './ui_resample.mjs';
import { rtLines } from './ui_constants.mjs';

/* Our own module directory — where build.sh/build_sound.sh put pack.py and the
 * JSON templates. It MUST follow the build's module id: SA ships as
 * `davebox-sound`, Legacy as `davebox`, and a test build gets its own id again.
 * Hardcoding `davebox` made every asset read and the pack.py invocation below
 * point at a directory that does not exist under SA. Injected by esbuild the
 * same way SEQ8_STATE_PREFIX is; the fallback is Legacy's id, which is the one
 * build path that does not inject it. */
const MODULE_ID = (typeof DAVEBOX_MODULE_ID === 'string') ? DAVEBOX_MODULE_ID : 'davebox';
/* ⚠ OUR install, not stock's: under SA the module is laid into the host's own
 * tree (davebox/scripts/install_sound.sh INSTALL_DIR). This read the STOCK
 * tools dir, where no davebox-sound exists — so every template read returned
 * null and export stopped at EXPORT FAIL / NO TEMPLATE before doing anything
 * (found 2026-09-22 by reading the device: the path is absent there). */
const EXPORT_MODULE_DIR = DAVEBOX_HOST_DIR + '/modules/tools/' + MODULE_ID;
/* Finished bundles land in OUR install too, never stock's tree (Josh,
 * 2026-09-22) — nothing of dAVEBOx SA's lives under /data/UserData/schwung. */
const EXPORT_OUT_DIR    = DAVEBOX_HOST_DIR + '/davebox-exports';
/* Scratch workspace nested under the exports dir; created per export and
 * removed afterward. */
export const EXPORT_STAGING    = EXPORT_OUT_DIR + '/staging';
const EXPORT_SCENES     = NUM_CLIPS;   /* dAVEBOx clip N -> scene N */
/* The engine renders each clip's notes into a file of its own here,
 * t<T>c<C>.txt (must match EXPORT_RENDER_DIR in dsp/seq8_bake.c), off its
 * audio thread: asked with askRender, waited for on the tick (renderState),
 * read with renderClipNotes. Sidesteps the 16KB get_param cap. */
export const EXPORT_RENDER_DIR = EXPORT_OUT_DIR + '/render';
/* how long a render may take before the export gives up */
export const EXPORT_RENDER_WAIT_MS = 30000;
/* Companion to the render: every automation lane's POINTS, written by the DSP's
 * `pa_export` (must match EXPORT_PA_PATH in dsp/seq8_bake.c). Same reason for a
 * file rather than a get_param answer — the worst case is 160 lanes x 512
 * points, far past the 16KB cap. */
const EXPORT_PA_PATH = EXPORT_STAGING + '/automation.txt';

/* Source-side reads for route-aware instrument mapping (Phase 2). */
const EXPORT_SETS_BASE_DIR    = '/data/UserData/UserLibrary/Sets';
/* ⚠ The RUNNING host's chain config, not the stock install's. shadow_chain_config.json
 * is per-install private state (standalone/config.sh DBX_PRIVATE_STATE), so the
 * stock copy belongs to native Schwung sessions and drifts independently — on
 * hardware the two differed by 500 bytes and half an hour. Reading the stock one
 * mapped instruments from a chain configuration this session never had. */
const CHAIN_CONFIG_PATH = DAVEBOX_HOST_DIR + '/shadow_chain_config.json';

/* Track route values (see fmtRoute in ui_constants). */
const ROUTE_SCHWUNG = 0;
const ROUTE_MOVE    = 1;
const ROUTE_EXT     = 2;

/* dAVEBOx per-track colors → Ableton clip-color palette index, picked by the
 * user (2026-05-24) to match the device track colors. Applied to EVERY exported
 * track by index (Move/Schwung/Ext alike) so the grid always matches the device. */
const DB_TRACK_COLORS = [1, 17, 7, 10, 25, 15, 6, 12];

/* ---- asset loading ------------------------------------------------------- */

function readJsonAsset(name) {
    const raw = host_read_file(EXPORT_MODULE_DIR + '/' + name);
    if (!raw) return null;
    try { return JSON.parse(raw); } catch (e) { return null; }
}

function deepClone(obj) { return JSON.parse(JSON.stringify(obj)); }

/* Remove the staging workspace. NOT host_remove_dir — that host API rejects any
 * path outside the modules dir (schwung_host.c validate), and staging lives under
 * davebox-exports/. host_system_cmd's `rm ` prefix is allowlisted; the path is a
 * fixed constant (no spaces / no user input). rm -rf is a no-op if absent. */
function removeStagingDir() {
    host_system_cmd("rm -rf '" + EXPORT_STAGING + "'");
}

/* ---- source-side reads (loaded Move set + Schwung chain config) ----------- */

/* The loaded Move set's Song.abl. The inner folder is Move's song folder, which
 * the host reports as the identity's name (active_set.txt line 2) and the UI
 * keeps as S.currentSetFolder — NOT S.currentSetName, which is the user's name
 * tag and names no folder. Returns
 * the parsed object, or null if absent/unreadable/too large (4MB host cap;
 * largest real Song.abl observed ~217KB, so plain host_read_file is safe). */
function loadMoveSong() {
    if (!S.currentSetUuid || !S.currentSetFolder) return null;
    const path = EXPORT_SETS_BASE_DIR + '/' + S.currentSetUuid + '/' + S.currentSetFolder + '/Song.abl';
    if (!host_file_exists(path)) return null;
    const raw = host_read_file(path);
    if (!raw) return null;
    try { return JSON.parse(raw); } catch (e) { return null; }
}

function loadChainConfig() {
    if (!host_file_exists(CHAIN_CONFIG_PATH)) return null;
    const raw = host_read_file(CHAIN_CONFIG_PATH);
    if (!raw) return null;
    try { return JSON.parse(raw); } catch (e) { return null; }
}

/* Map 0-based MIDI listen-channel -> Move track, from each track's
 * midiInputMode. Move sets store [N]; Note sets store "auto" (skipped). */
function buildMoveChannelMap(moveSong) {
    const map = {};
    if (!moveSong || !Array.isArray(moveSong.tracks)) return map;
    for (const mt of moveSong.tracks) {
        const mim = mt && mt.midiInputMode;
        if (Array.isArray(mim) && mim.length >= 1 && typeof mim[0] === 'number')
            map[mim[0]] = mt;
    }
    return map;
}

/* ---- sample resolution (Phase 5: portable bundling) ---------------------- */

/* Resolve a Move instrument `sampleUri` to its on-disk file, or null if it
 * isn't a bundle-able local pack/user-library reference (presetUri/spriteUri
 * and device-resource URIs are Live-resolved — not passed here, this only sees
 * sampleUri values). URL-decode (%20→space etc.). */
function resolveSampleUri(uri) {
    const CORE = 'ableton:/packs/abl-core-library/';
    const USER = 'ableton:/user-library/';
    let root, rest;
    if (uri.indexOf(CORE) === 0)      { root = '/data/CoreLibrary/';            rest = uri.slice(CORE.length); }
    else if (uri.indexOf(USER) === 0) { root = '/data/UserData/UserLibrary/';   rest = uri.slice(USER.length); }
    else return null;
    let dec;
    try { dec = decodeURIComponent(rest); } catch (e) { dec = rest; }
    return root + dec;
}

/* Assign the bundle-relative dest basename for a source file, deduping so two
 * different sources never collide on one name (and the same source reused
 * across tracks shares one copy). Records {src,dest} in ctx.samples once. */
function assignSampleDest(ctx, src, name) {
    if (ctx.sampleBySrc[src]) return ctx.sampleBySrc[src];
    const base = name || src.split('/').pop();
    let dest = base;
    if (ctx.usedDest[dest]) {
        const dot  = base.lastIndexOf('.');
        const stem = dot > 0 ? base.slice(0, dot) : base;
        const ext  = dot > 0 ? base.slice(dot) : '';
        let i = 2;
        while (ctx.usedDest[stem + ' ' + i + ext]) i++;
        dest = stem + ' ' + i + ext;
    }
    ctx.usedDest[dest] = true;
    ctx.sampleBySrc[src] = dest;
    ctx.samples.push({ src: src, dest: dest });
    return dest;
}

/* Walk a (cloned) Move device subtree; for every resolvable `sampleUri`, copy
 * the file into the bundle (via the manifest) and rewrite the ref to the
 * bundle-relative, URL-encoded `Samples/<name>`. Zip entry = decoded name;
 * Live URL-decodes the ref to find it (verified against a real Note bundle).
 * Every reference site is rewritten, even when the source dedupes. */
function collectSamples(node, ctx) {
    if (Array.isArray(node)) {
        for (let i = 0; i < node.length; i++) collectSamples(node[i], ctx);
        return;
    }
    if (node && typeof node === 'object') {
        for (const k in node) {
            const v = node[k];
            if (k === 'sampleUri' && typeof v === 'string') {
                /* Resolve every bundle-able ref and rewrite optimistically. We do
                 * NOT host_file_exists() it: the host sandboxes paths to BASE_DIR
                 * (validate_path), so /data/CoreLibrary + /data/UserData/UserLibrary
                 * always read as "missing" from JS. pack.py (unsandboxed python) is
                 * authoritative — it copies what exists and reports the rest in
                 * status.missing. */
                const abs = resolveSampleUri(v);
                if (abs) node[k] = 'Samples/' + encodeURIComponent(assignSampleDest(ctx, abs));
            } else {
                collectSamples(v, ctx);
            }
        }
    }
}

/* ---- per-track instrument + name + color resolution ---------------------- */

/* Resolve a dAVEBOx track to an export instrument subtree, display name, color,
 * and mixer, by its route (+ channel for Move/Ext, + slot for Schwung).
 * Falls back to the Dummy Drift (name
 * "dB N") whenever no concrete source is found. trackChannel is 1-based; Move
 * tracks listen on the 0-based channel (channel-1). */
/* What an exported Schwung track is CALLED: the module, and the user preset on
 * it — "Nusaw - Big Lead". A Schwung track exports as a Drift placeholder, so
 * the name is the only record of what the track actually was.
 *
 * ⚠ The preset name is dropped when the record was made against a DIFFERENT
 * module — the same guard ui_sound's presetRecord() applies, because a stale
 * record would otherwise label this module with another one's preset. */
/* `mod` is the loaded module; `internal` is the module's OWN current patch name
 * (its `preset_name` param); `rec` is davebox's record of a user preset FILE
 * loaded onto the slot; `patchName` is the chain config's slot name.
 *
 * ⭑ The module's internal patch wins (Josh expected that one), then the user
 * preset. ⚠ Most modules expose neither: `preset_name` only answers on a module
 * declaring a baked preset bank — 4 of ~30 installed, per ui_discover's
 * findPresetSpec — so the common result is the module name alone, and that is
 * not a failure to chase. */
function schwungTrackName(mod, internal, rec, patchName, dbName) {
    /* ⭑ The `SCH-` prefix stays (Josh): in Live the track is a Drift
     * placeholder like any other, so the name is the only thing saying it was a
     * Schwung track rather than a Move one. */
    const inner = internal ? String(internal).trim() : '';
    /* A record made against a DIFFERENT module is not this module's preset —
     * the same guard ui_sound's presetRecord() applies. */
    const userPreset = (rec && rec.name && (!rec.mod || !mod || rec.mod === mod))
        ? String(rec.name).trim() : '';
    const patch = inner || userPreset;
    if (mod && patch) return 'SCH-' + mod + ' - ' + patch;
    if (mod) return 'SCH-' + mod;
    if (patchName) return 'SCH-' + patchName;       /* no module: the old fallback */
    return dbName;
}

function resolveTrack(t, ctx) {
    const route = (S.trackRoute && S.trackRoute[t] !== undefined) ? S.trackRoute[t] : ROUTE_SCHWUNG;
    const ch    = (S.trackChannel && S.trackChannel[t]) ? S.trackChannel[t] : (t + 1);  /* 1-based */
    const dbName       = 'dB ' + (t + 1);
    const defaultColor = DB_TRACK_COLORS[t % DB_TRACK_COLORS.length];

    /* ⭑ A PLACEHOLDER LOADS DEACTIVATED (Josh, 2026-09-05). Every dummy here
     * stands in for an instrument that could not come across — a Schwung
     * module, an unmatched Move track, an external device, or the silent
     * Conductor. Leaving it enabled means the clip PLAYS, as a Drift pad that
     * was never part of the music, which is worse than silence: it sounds
     * plausible. Deactivated, the notes are all there and audible the moment
     * the user drops in a real instrument.
     * `Enabled` is the rack's own device-activator parameter. */
    function dummy(name, color) {
        const dev = deepClone(ctx.drift);
        dev.name = name;
        if (dev.parameters) dev.parameters.Enabled = false;
        return {
            devices: [dev],
            name: name,
            color: (typeof color === 'number') ? color : defaultColor,
            mixer: null   /* use default track mixer */
        };
    }

    /* Conductor track: silent placeholder, named "Conductor". */
    if (S.trackPadMode && S.trackPadMode[t] === PAD_MODE_CONDUCT) {
        return dummy('Conductor', defaultColor);
    }
    /* Audio track: a Live audio track (buildAudioTrack), audio effects only —
     * none, as nothing of the slot's chain comes across. */
    if (S.trackPadMode && padSampled(S.trackPadMode[t])) {
        return { devices: [], name: (S.trackPadMode[t] === PAD_MODE_SLICER ? 'Slicer ' : 'Audio ') + (t + 1), color: defaultColor, mixer: null };
    }

    if (route === ROUTE_MOVE) {
        const mt = ctx.moveMap[ch - 1];
        if (mt && Array.isArray(mt.devices) && mt.devices.length >= 1 && mt.devices[0] && mt.devices[0].kind) {
            const preset = mt.devices[0].name || dbName;
            let mixer = null;
            /* ⭑ The Move set's own sends are meaningless here — a Move set has
             * no return tracks, so its array is empty. Ours must match OUR two
             * returns or Live refuses the set. */
            if (mt.mixer) { mixer = deepClone(mt.mixer); mixer.sends = defaultSends(null); }
            const movDevices = deepClone(mt.devices);
            collectSamples(movDevices, ctx);   /* bundle + rewrite sampleUris (Move instruments only) */
            return {
                devices: movDevices,
                name: preset,
                color: defaultColor,   /* dB track color (not the Move track's own color) */
                mixer: mixer,
                isMove: true           /* pitch bend exports on Move tracks only */
            };
        }
        return dummy(dbName, defaultColor);   /* Move-routed but no matching Move track */
    }

    if (route === ROUTE_SCHWUNG) {
        /* ⭑ NAME IT AFTER WHAT IT PLAYS (Josh, 2026-09-05): the module, and the
         * user preset on it — "Nusaw - Big Lead". A Schwung track exports as a
         * Drift placeholder, so the NAME is the only record of what the track
         * actually was, and `SCH-` + the chain patch name was usually just
         * `SCH-`: that config carries only {name, channel, forward_channel} and
         * the name is empty unless somebody set one.
         *
         * The module is READ LIVE rather than taken from the preset record —
         * the record is davebox's note of which preset file is loaded, and its
         * `mod` can be stale. Same guard ui_sound's presetRecord() applies: a
         * record made against a different module is not this module's preset,
         * so its name is dropped rather than shown against the wrong thing. */
        const ts = slotIndex(t);
        const cfg = (ctx.chainCfg && Array.isArray(ctx.chainCfg.patches))
            ? ctx.chainCfg.patches[ts] : null;
        /* `preset_name` is the DEFAULT name_param for a module's baked preset
         * bank (ui_discover's findPresetSpec). A module without one answers
         * empty, which costs a single read and degrades to the module name. */
        const name = schwungTrackName(
            String(engineGet(ts, 'synth', 'module') || '').trim(),
            engineGet(ts, 'synth', 'preset_name'),
            S.presetRec && S.presetRec[ts + ':synth'],
            cfg && cfg.name, dbName);
        return dummy(name, defaultColor);
    }

    if (route === ROUTE_EXT) {
        return dummy('Ext ch ' + ch, defaultColor);
    }

    return dummy(dbName, defaultColor);
}

/* Stop-transport notice — held for 2x the normal popup duration so it's easy to
 * read (it's the one popup users hit by accident mid-jam). */
export function showStopTransportNotice() {
    showActionPopup('STOP TRANSPORT', 'FOR EXPORT');
    S.actionPopupEndTick = nowMs() + ACTION_POPUP_MS * 2;
}

/* ---- Song.abl authoring -------------------------------------------------- */

/* ── THE MIXER'S VALUES ARE ENGINEERING UNITS, NOT NORMALISED ──────────────
 * Measured, not guessed (2026-09-05) — Josh set track 1 to minimum and track 2
 * to maximum on the Move and we read the resulting Song.abl:
 *
 *   volume : DECIBELS over -70 … +6, with 0.0 UNITY (-70 stands in for -inf).
 *            Corroborated three ways: his untouched tracks, Charles's example
 *            sets, and the master track all read 0.0.
 *   pan    : -50 … +50, confirmed by probe (±50 reads hard over, ±1 near
 *            centre). Left is NEGATIVE.
 *
 * ⚠ davebox's own levels are a LINEAR GAIN (`SLOT_LEVEL_MAX` = 2, 1.0 unity),
 * and its pan is 0…1 with 0.5 centre, so both need converting on the way out —
 * see gainToDb / panToAbl. The gain range maps almost exactly: 2.0 = +6.02 dB
 * against Move's +6.0.
 *
 * 🐞 This is also where a real bug lived until 2026-09-05: the default was
 * `0.6137250661849976`, which in a DECIBEL field is +0.61 dB — so every export
 * came out fractionally loud. It looks like a normalised 0…1 fader position
 * written into a field that wanted dB. Unity is 0.0. */
const ABL_VOL_MIN_DB = -70.0, ABL_VOL_MAX_DB = 6.0, ABL_PAN_FULL = 50.0;

/* davebox linear gain (0 … SLOT_LEVEL_MAX) -> Ableton dB. Gain 0 is silence,
 * which the format spells -70 rather than -Infinity. */
function gainToDb(gain) {
    const g = Number(gain);
    if (!isFinite(g) || g <= 0) return ABL_VOL_MIN_DB;
    const db = 20 * Math.log10(g);
    return Math.max(ABL_VOL_MIN_DB, Math.min(ABL_VOL_MAX_DB, Math.round(db * 1e4) / 1e4));
}
/* davebox pan (0 … 1, 0.5 centre) -> Ableton -50 … +50, left negative. */
function panToAbl(pan) {
    const p = Number(pan);
    if (!isFinite(p)) return 0.0;
    const v = (Math.max(0, Math.min(1, p)) - 0.5) * 2 * ABL_PAN_FULL;
    return Math.round(v * 1e4) / 1e4;
}
export function exportMixerConvForTest() { return { gainToDb, panToAbl, ABL_VOL_MIN_DB, ABL_VOL_MAX_DB, ABL_PAN_FULL }; }

/* ── TWO RETURN TRACKS, AND WHY THEY ARE NOT OPTIONAL ──────────────────────
 * ⭑ RULED (Josh, 2026-09-05): *"an exported set needs to carry to empty return
 * tracks so that the 2 sends populate in each track."* davebox has Send A and
 * Send B, and a send has nowhere to go without a return — Live asserts the two
 * agree (`sends().size() == numReturnTracks`), so a track's `sends` array was
 * previously written EMPTY and no send level could round-trip at all, static or
 * automated.
 *
 * EMPTY is deliberate: the returns carry no devices, so a send lands in silence
 * until the user drops an effect on it. The point is that the send LEVELS and
 * their automation survive the trip. ⭑ Verified by probe (P10a): Live opens a
 * set whose return tracks have `devices: []` — despite rejecting an ordinary
 * TRACK with no device, which is why the export carries a Dummy Drift on those.
 *
 * ⚠ A send `amount` is DECIBELS, like `volume` — measured, not assumed. P10a
 * wrote 0.0/0.5/1.0/50.0 and Live read ALL FOUR as maximum (everything >= 0 dB
 * clamps); P11 then wrote -70/-12/-6/0 and they read off / low / half / full.
 * So sends reuse gainToDb and need no constant of their own: davebox's send
 * range is a gain of 0..1, i.e. -inf..0 dB, which never reaches the top. */
const EXPORT_RETURNS = ['A Reverb', 'B Delay'];

function emptyReturnTrack(name, color) {
    return {
        name: name, color: color, isSelected: false,
        devices: [],                                  /* empty by ruling — see above */
        mixer: { pan: 0.0, 'solo-cue': false, speakerOn: true, volume: 0.0, sends: [] },
    };
}
/* One send entry per return track. Silent (-70 dB) unless a caller supplies
 * levels — davebox's own Send A/B live in its level store, which this module
 * cannot reach yet; the automation lanes write them regardless. */
function defaultSends(levels) {
    return EXPORT_RETURNS.map(function(_, i) {
        const g = levels && levels.length > i ? levels[i] : 0;
        return { isEnabled: true, amount: gainToDb(g) };
    });
}

/* ── READING davebox's AUTOMATION FOR EXPORT ───────────────────────────────
 * The DSP stores every lane as `{tick, val}` pairs where `tick` is a CLIP TICK
 * (96 per beat, as the note render uses) and `val` is 14-bit normalized
 * 0..PA_VAL_MAX for EVERY target kind — the store has no per-target metadata,
 * so only JS can turn a point back into wire units. That is what this does.
 *
 * ⭑ Which targets survive the trip is a ruling, not a limitation to apologise
 * for (docs/working/export-automation-schema.md §5c/§8): the test is whether
 * the target EXISTS in Live.
 *   mixer volume / pan / send A / send B -> clip envelopes on the track mixer
 *   aftertouch, pitch bend               -> per-note automation (channel-level
 *                                           on davebox, so written to EVERY note)
 *   everything else                      -> dropped: a chain param has no
 *                                           Schwung module in Live to land on,
 *                                           a bank param has no equivalent at
 *                                           all, and a CC has no clip-level
 *                                           MIDI target in the format. */
const PA_VAL_MAX = 16383;          /* mirrors dsp/seq8_param_auto.h */
const PA_TICKS_PER_BEAT = 96;      /* mirrors the note render's ÷96 */

/* A lane's target string, as ui_automation writes it:
 *   "<slot>:slot:<key>" / "<slot>:move_fx:<n>:<key>"  a mixer level
 *   "at" | "pb" | "cc:<n>"                            a raw MIDI target
 *   "seq:<track>:<key>"                               a davebox bank param
 * Returns what the export should DO with it, or null to drop it. */
function classifyPaTarget(target) {
    if (target === 'at') return { kind: 'note', key: 'Pressure', max: 127 };
    if (target === 'pb') return { kind: 'note', key: 'PitchBend', max: PA_VAL_MAX };
    if (target.indexOf('cc:') === 0) return null;      /* no clip-level MIDI target exists */
    if (target.indexOf('seq:') === 0) return null;     /* davebox's own sequencer params */
    if (target.indexOf('mac:') === 0) return null;     /* a SnapMorph knob: no Live equivalent (v1) */
    const m = /:(?:slot|move_fx:\d+):(volume|pan|send_a|send_b)$/.exec(target);
    if (m) return { kind: 'mixer', field: m[1] };
    return null;                                       /* a chain param: no module in Live */
}

/* 14-bit normalized -> the value Ableton wants, per field. The normalization is
 * a fraction of the PARAMETER's own range (ui_automation's normValue), so each
 * case restores its range first and then converts. */
function paValueFor(what, norm) {
    const f = Math.max(0, Math.min(1, Number(norm) / PA_VAL_MAX));
    if (what.kind === 'note') {
        /* pb: davebox stores 0..16383 with 8192 centre; Live wants SEMITONES,
         * signed, over a fixed ±48 — the instrument's own bend range is
         * IGNORED for per-note expression (probes P9a/P9b). The caller supplies
         * `semis` (a Move track's own Global_PitchBendRange); a Schwung track
         * does not export bend at all, because no instrument survives to define
         * what it should sound like. */
        if (what.key === 'PitchBend') return (f * PA_VAL_MAX) - 8192;
        return Math.round(f * what.max);               /* Pressure: 0..127, 1:1 */
    }
    if (what.field === 'pan') return panToAbl(f);      /* davebox pan is 0..1 */
    if (what.field === 'volume') return gainToDb(f * SLOT_LEVEL_MAX);
    return gainToDb(f);                                /* sends: gain 0..1 */
}

/* Parse the DSP's dump. One lane per line:
 *   "<track> <clip> <target> <flags> <loop_len> <resolution> <scale%>
 *    [<ws> <wl> <p0> <mul> <div>]|<tick>:<val> ..."
 * The bracketed five are the lane's CLOCK on the export timeline (see
 * pa_export_clock) — kept as `clock` for paTile. Tolerant by design — a torn
 * last line is dropped rather than throwing, since the alternative is losing a
 * whole export to one bad byte. */
function parsePaDump(body) {
    const lanes = [];
    if (!body) return lanes;
    const lines = String(body).split('\n');
    for (let i = 0; i < lines.length; i++) {
        const bar = lines[i].indexOf('|');
        if (bar < 0) continue;
        const head = lines[i].slice(0, bar).split(' ');
        if (head.length < 3) continue;
        const track = parseInt(head[0], 10), clip = parseInt(head[1], 10), target = head[2];
        if (!isFinite(track) || !isFinite(clip) || !target) continue;
        const points = [];
        const toks = lines[i].slice(bar + 1).split(' ');
        for (let k = 0; k < toks.length; k++) {
            if (!toks[k]) continue;
            const c = toks[k].indexOf(':');
            if (c < 0) continue;
            const tick = parseInt(toks[k].slice(0, c), 10);
            const val  = parseInt(toks[k].slice(c + 1), 10);
            if (isFinite(tick) && isFinite(val)) points.push({ tick: tick, val: val });
        }
        let clock = null;
        if (head.length >= 12) {
            const n = head.slice(7, 12).map(x => parseInt(x, 10));
            if (n.every(isFinite) && n[1] > 0 && n[3] > 0 && n[4] > 0)
                clock = { ws: n[0], wl: n[1], p0: n[2], mul: n[3], div: n[4] };
        }
        if (points.length) lanes.push({ track: track, clip: clip, target: target, points: points, clock: clock });
    }
    return lanes;
}

/* ── EMITTING IT ───────────────────────────────────────────────────────────
 * Two shapes, because Ableton has two containers and they are not
 * interchangeable (docs §5d/§5g):
 *
 *   a MIXER lane -> a CLIP ENVELOPE. The automated field on the track's mixer
 *     becomes `{value, id}` and the clip carries
 *     `{parameterId, breakpoints, region: null}`. ⚠ Ids are DOCUMENT-WIDE and
 *     sequential from 2 (1 is taken by grooveId), so the counter lives on the
 *     song, not the track — Charles's example sets run 2..9 straight across
 *     track boundaries.
 *
 *   AT / PB -> PER-NOTE automation, written to EVERY note. Josh: both are
 *     CHANNEL-level on davebox, so stamping one curve on all notes reproduces
 *     channel behaviour — and the usual objection (automation between notes is
 *     lost) costs nothing here, because neither is audible with no note
 *     sounding. Probe P8a confirmed it renders as ONE continuous curve.
 */

/* Sample a lane at a clip tick, linearly between its points. */
function paSampleAt(points, tick) {
    if (!points.length) return 0;
    if (tick <= points[0].tick) return points[0].val;
    const last = points[points.length - 1];
    if (tick >= last.tick) return last.val;
    for (let i = 1; i < points.length; i++) {
        const a2 = points[i - 1], b2 = points[i];
        if (tick <= b2.tick) {
            if (b2.tick === a2.tick) return b2.val;
            return a2.val + (b2.val - a2.val) * (tick - a2.tick) / (b2.tick - a2.tick);
        }
    }
    return last.val;
}

/* THE LANE'S CYCLE, LAID ACROSS THE CLIP (Josh, 2026-09-24: drum automation
 * has its own cycle; "drum lanes can be any length"). The dump's points are
 * one cycle in LANE ticks — the lead and trail points close it, so one pass
 * is the whole curve, wrap included. On the export timeline the lane starts
 * at `p0` and advances mul/div lane ticks per tick, so a point at lane tick q
 * plays at export ticks ((q - p0) mod wl + k·wl)·div/mul. Tile that across
 * [0, span], with the curve's own values at both edges. A lane with no clock
 * (an older dump) keeps its raw points. Capped at 4096 breakpoints. */
const PA_TILE_CAP = 4096;
function paTile(lane, span) {
    const k = lane.clock;
    if (!k || !(span > 0) || !lane.points.length) return lane.points;
    const r = k.mul / k.div, per = k.wl / r;
    const cyc = lane.points.filter(p => p.tick >= k.ws && p.tick <= k.ws + k.wl);
    if (!cyc.length || !(per > 0)) return lane.points;
    /* the first export tick at which the lane is at ws (in [0, per)) */
    const tws = ((((k.ws - k.p0) % k.wl) + k.wl) % k.wl) / r;
    const all = [];
    for (let base = tws - per; base <= span && all.length < PA_TILE_CAP * 2; base += per)
        for (const p of cyc) all.push({ tick: base + (p.tick - k.ws) / r, val: p.val });
    const out = [];
    const at = (t) => paSampleAt(all, t);
    /* The clip starts on what plays FROM tick 0: where a jump falls exactly
     * there (Wrap: Reset's trail and the next lead), the right-hand value. */
    let v0 = at(0);
    for (const p of all) if (Math.abs(p.tick) < 1e-9) v0 = p.val;
    out.push({ tick: 0, val: v0 });
    for (const p of all) if (p.tick > 0 && p.tick < span && out.length < PA_TILE_CAP - 1) out.push(p);
    out.push({ tick: span, val: at(span) });
    /* One breakpoint per time where a cycle's trail and the next one's lead
     * meet with the same value (Carry). Two that DIFFER are a jump (Reset:
     * the held last value, then the rest) and both stay. */
    const d = [];
    for (const p of out) {
        const q = d[d.length - 1];
        if (q && Math.abs(q.tick - p.tick) < 1e-9 && q.val === p.val) continue;
        d.push(p);
    }
    return d;
}

/* A jump (two breakpoints on one tick with different values) is written with
 * the first of the pair this much EARLIER, so every breakpoint time is
 * distinct and the step still reads as vertical. In beats; survives the 1e-6
 * rounding. */
const PA_JUMP_BEATS = 1e-5;
/* A mixer lane -> Ableton breakpoints, times in CLIP-RELATIVE BEATS. */
function paBreakpoints(lane, what) {
    const pts = lane.points;
    return pts.map(function(pt, i) {
        let time = pt.tick / PA_TICKS_PER_BEAT;
        const nx = pts[i + 1];
        if (nx && nx.tick === pt.tick && nx.val !== pt.val) time -= PA_JUMP_BEATS;
        return { time: Math.round(time * 1e6) / 1e6, value: paValueFor(what, pt.val) };
    });
}

/* A channel lane -> per-note automation, sliced to each note's extent and
 * re-based to its own start, so a note beginning mid-sweep starts at the right
 * value. Sample points are the lane's own breakpoints inside the note plus the
 * note's two edges. `notes` are the RENDERED notes (post-pfx, legalized), in
 * BEATS — the automation must ride the notes that are actually exported. */
function paAttachPerNote(notes, lane, what, semis) {
    for (let i = 0; i < notes.length; i++) {
        const n = notes[i];
        const st = n.startTime * PA_TICKS_PER_BEAT, du = n.duration * PA_TICKS_PER_BEAT;
        const times = { 0: 1 };
        times[n.duration] = 1;
        for (let k = 0; k < lane.points.length; k++) {
            const rel = (lane.points[k].tick - st) / PA_TICKS_PER_BEAT;
            if (rel > 0 && rel < n.duration) times[rel] = 1;
            /* A jump here: sample just after it too, or the note ramps from
             * the value before the jump to the next point. */
            const nx = lane.points[k + 1];
            if (nx && nx.tick === lane.points[k].tick && nx.val !== lane.points[k].val
                    && rel + PA_JUMP_BEATS > 0 && rel + PA_JUMP_BEATS < n.duration) times[rel + PA_JUMP_BEATS] = 1;
        }
        const bps = Object.keys(times).map(Number).sort(function(x, y) { return x - y; })
            .map(function(rel) {
                let v = paValueFor(what, paSampleAt(lane.points, st + rel * PA_TICKS_PER_BEAT));
                if (what.key === 'PitchBend') v = v * semis / 48;   /* ±48 is Live's fixed MPE span */
                return { time: Math.round(rel * 1e6) / 1e6, value: Math.round(v * 1e4) / 1e4 };
            });
        if (!bps.length) continue;
        if (!n.automations) n.automations = {};
        n.automations[what.key] = bps;
    }
}

export function exportPaForTest() {
    return { parsePaDump, classifyPaTarget, paValueFor, paSampleAt, paBreakpoints, paTile, paDecorateClip,
             paAttachPerNote, PA_VAL_MAX, PA_TICKS_PER_BEAT };
}

function defaultMixer() {
    return { pan: 0.0, 'solo-cue': false, speakerOn: true, volume: 0.0, sends: defaultSends(null) };
}
export function exportDefaultMixerForTest() { return defaultMixer(); }
export function exportSendLevelsForTest(mixer, levels) {
    mixer.sends = defaultSends(levels);
    return mixer;
}
export function exportReturnsForTest() {
    return { names: EXPORT_RETURNS.slice(),
             tracks: EXPORT_RETURNS.map((n, i) => emptyReturnTrack(n, i + 1)),
             sends: defaultSends(null), sendsFor: (l) => defaultSends(l) };
}

/* Ableton clips forbid two same-pitch notes overlapping (or starting at the
 * same time) — illegal there, though fine as live MIDI. The baked "what you
 * hear" routinely produces these (long gates re-triggered, delay echoes, arp).
 * Legalize: dedupe same-pitch notes at the same start, then clamp each note's
 * duration so it ends just before the next same-pitch onset. Re-attacks (the
 * actual rhythm) are preserved; only the held tail is shortened. */
function legalizeNotes(notes) {
    const EPS = 1e-4;
    const byPitch = {};
    for (let i = 0; i < notes.length; i++) {
        const p = notes[i].noteNumber;
        (byPitch[p] || (byPitch[p] = [])).push(notes[i]);
    }
    const out = [];
    for (const p in byPitch) {
        const ns = byPitch[p].sort(function(a, b) { return a.startTime - b.startTime; });
        for (let i = 0; i < ns.length; i++) {
            const cur = ns[i];
            if (i > 0 && Math.abs(ns[i - 1].startTime - cur.startTime) < EPS) continue;  /* dup onset */
            let nextStart = Infinity;
            for (let j = i + 1; j < ns.length; j++) {
                if (ns[j].startTime > cur.startTime + EPS) { nextStart = ns[j].startTime; break; }
            }
            if (cur.startTime + cur.duration > nextStart - EPS)
                cur.duration = nextStart - cur.startTime - EPS;
            if (cur.duration > 0) out.push(cur);
        }
    }
    out.sort(function(a, b) { return a.startTime - b.startTime; });
    return out;
}

/* THE RENDER. The engine renders the clips asked (export_render "<seq>
 * <cond> <tmask> <cmask>": the rows in cmask of each track in tmask, with
 * Apply Conductor `cond`) on its feeder thread — a clip grown past 16 bars
 * whole — a file per clip, each checked against its live clip; export_ready
 * answers "<seq> <state>". Asked from the tick, then waited for there. */
let _renderSeq = 0;
export function askRender(tmask, cmask, cond) {
    _renderSeq = (_renderSeq % 999999) + 1;
    host_module_set_param('export_render', _renderSeq + ' ' + (cond ? 1 : 0) + ' ' + tmask + ' ' + cmask);
    return { seq: _renderSeq, ms: nowMs() };
}
/* Tick context: 0 working, 1 done, -1 no room, -2 its clips kept changing,
 * -3 no answer in EXPORT_RENDER_WAIT_MS. */
export function renderState(w) {
    const v = host_module_get_param('export_ready');
    const m = typeof v === 'string' ? v.trim().split(/\s+/) : [];
    const st = m.length === 2 && +m[0] === w.seq ? parseInt(m[1], 10) : 0;
    if (st) return st;
    return nowMs() - w.ms > EXPORT_RENDER_WAIT_MS ? -3 : 0;
}
/* what a render that did not finish says on the card */
export function renderFailText(st) {
    return st === -1 ? 'NOT ENOUGH MEMORY' : st === -2 ? 'CLIP CHANGING' : 'TIMED OUT';
}

/* ONE clip's render, once the render that asked for it is done: its header
 * (tN_cC_export_hdr "<span> <count> <cycle>") and its note file. Returns
 * { span, cycle, count, notes: [{ tick, pitch, vel, gate }] } in dAVEBOx
 * ticks (96 per quarter), or null (no answer). count 0 = an empty clip (or
 * one not asked), -1 = the file not written or not read. total = content
 * extent (region.end), cycle = the default loop brace (region.loop.end) —
 * several cycles for a random clip, the brace on the whole render. Shared by
 * the Ableton export and Export to MIDI (ui_midi_export.mjs), so there is one
 * reader of the render. */
export function renderClipNotes(t, c) {
    const hdr = host_module_get_param('t' + t + '_c' + c + '_export_hdr');
    if (!hdr) return null;
    const parts = hdr.split(' ');
    const span  = parseInt(parts[0], 10) || 0;
    const count = parseInt(parts[1], 10);
    let   cycle = parseInt(parts[2], 10);
    if (!isFinite(cycle) || cycle <= 0) cycle = span;   /* fallback: brace = whole clip */
    if (!isFinite(count) || count <= 0) return { span, cycle, count: isFinite(count) ? count : -1, notes: [] };

    const body = host_read_file(EXPORT_RENDER_DIR + '/t' + t + 'c' + c + '.txt');
    if (!body) return { span, cycle, count: -1, notes: [] };

    const notes = [];
    const toks = body.split(';');
    for (let i = 0; i < toks.length; i++) {
        if (!toks[i]) continue;
        const f = toks[i].split(':');
        if (f.length < 4) continue;
        const tick = parseInt(f[0], 10), pitch = parseInt(f[1], 10),
              vel  = parseInt(f[2], 10), gate  = parseInt(f[3], 10);
        if (!isFinite(tick) || !isFinite(pitch)) continue;
        notes.push({ tick, pitch, vel: isFinite(vel) ? vel : 100, gate: Math.max(1, isFinite(gate) ? gate : 1) });
    }
    return { span, cycle, count, notes };
}

function buildClip(t, c, ctx) {
    /* the render asked before the build (renderTracksMask; Apply Conductor
     * folded where the engine finds a Conductor clip the track responds to) */
    const r = renderClipNotes(t, c);
    if (!r || r.count <= 0) return null;                /* 0 = empty, -1 = render error */
    const span = r.span, cycle = r.cycle, count = r.count;
    const notes = r.notes.map(function(n) {
        return { noteNumber: n.pitch, startTime: n.tick / 96, duration: n.gate / 96,
                 velocity: n.vel, offVelocity: 0 };
    });
    if (notes.length < count)
        showActionPopup('EXPORT WARN', 'CLIP TRUNCATED');   /* should not happen via file */

    const legal = legalizeNotes(notes);   /* remove illegal same-pitch overlaps */
    if (legal.length === 0) return null;

    /* ⭑ Automation rides the RENDERED notes, not the written ones — `legal`
     * is post-pfx and legalized, and is what actually ships. */
    paDecorateClip(t, c, legal, ctx, span > 0 ? span : 96);
    const endBeats  = (span > 0 ? span : 96) / 96;     /* content extent (N cycles) */
    const loopBeats = (cycle > 0 ? cycle : span) / 96; /* default brace = one cycle */
    return {
        isPlaying: false,
        name: '',
        color: null,
        isEnabled: true,
        timeSignature: { upper: 4, lower: 4 },
        region: { start: 0.0, end: endBeats, loop: { start: 0.0, end: loopBeats, isEnabled: true } },
        grooveId: null,
        stepEditorScrollPosition: 0,
        notes: legal,
        envelopes: []
    };
}

/* Attach this clip's automation: per-note for AT/PB, and a clip envelope for
 * every automated mixer field (whose id was allocated on the track). Mutates
 * `notes` and stashes the envelopes for buildClip to hang on the clip. */
function paDecorateClip(t, c, notes, ctx, span) {
    ctx.paEnvelopes = [];
    if (!ctx || !ctx.paLanes) return;
    for (let i = 0; i < ctx.paLanes.length; i++) {
        const raw = ctx.paLanes[i];
        if (raw.track !== t || raw.clip !== c) continue;
        /* The lane's cycle across the whole exported clip, in export ticks. */
        const lane = raw.clock ? Object.assign({}, raw, { points: paTile(raw, span) }) : raw;
        const what = classifyPaTarget(lane.target);
        if (!what) continue;
        if (what.kind === 'note') {
            /* ⭑ Pitch bend is MOVE TRACKS ONLY (Josh): a Schwung track exports
             * as a Drift dummy, so its real synth — and therefore the bend
             * range that gave the gesture its size — is not in the set at all,
             * and there is no honest number to scale to. */
            if (what.key === 'PitchBend' && !ctx.paBendSemis[t]) continue;
            paAttachPerNote(notes, lane, what, ctx.paBendSemis[t] || 2);
        } else {
            const id = ctx.paMixerIds[t] && ctx.paMixerIds[t][what.field];
            if (!id) continue;
            ctx.paEnvelopes.push({ parameterId: id,
                                   breakpoints: paBreakpoints(lane, what),
                                   region: null });
        }
    }
}

/* Which mixer fields this track automates anywhere, and the bend range its
 * instrument declares. Called once per track BEFORE its clips are built,
 * because the id must exist on the mixer before a clip can point at it. */
function paPrepareTrack(t, r, ctx) {
    ctx.paMixerIds[t] = {};
    ctx.paBendSemis[t] = 0;
    if (!ctx.paLanes) return;
    /* A Move track's own instrument says what a full bend SOUNDED like on the
     * Move; Live ignores the parameter for per-note expression, so we read it
     * and scale the values instead (probes P9a/P9b). */
    if (r.isMove) {
        let semis = 0;
        (function walk(o) {
            if (!o || typeof o !== 'object') return;
            if (Array.isArray(o)) { for (const v of o) walk(v); return; }
            for (const k in o) {
                if (k === 'Global_PitchBendRange') {
                    const v = o[k];
                    const n = (v && typeof v === 'object') ? Number(v.value) : Number(v);
                    if (isFinite(n) && n > 0) semis = n;
                } else walk(o[k]);
            }
        })(r.devices);
        ctx.paBendSemis[t] = semis || 2;
    }
    for (let i = 0; i < ctx.paLanes.length; i++) {
        const lane = ctx.paLanes[i];
        if (lane.track !== t) continue;
        const what = classifyPaTarget(lane.target);
        if (!what || what.kind !== 'mixer') continue;
        /* an Audio track's take holds its fader and pan as they moved: only
         * its sends come across (buildAudioClip) */
        if (padSampled(S.trackPadMode[t]) && (what.field === 'volume' || what.field === 'pan')) continue;
        if (!ctx.paMixerIds[t][what.field]) ctx.paMixerIds[t][what.field] = ctx.nextPaId++;
    }
}

/* Stamp `{value, id}` on each automated mixer field, keeping the value the
 * mixer already carried — automation does not replace the resting value.
 *
 * ⭑⭑ THE RULE, learned the hard way (2026-09-05): the id goes on THE THING
 * THAT HOLDS THE VALUE, never on the container around it. Volume and pan are
 * plain numbers, so the number becomes `{value, id}`. A send is
 * `{isEnabled, amount}` — so it is `amount` that becomes `{value, id}`, and the
 * send entry keeps its own shape.
 *
 * ⚠ The first version hung the id on the send ENTRY (`{isEnabled, amount, id}`)
 * by analogy with the mixer fields, and Live rejected the whole document with
 * "Error loading document: Unknown id" — the one error it gives for an envelope
 * pointing at nothing. Everything else in the export was correct; one wrong
 * placement killed the entire set, with no partial load and nothing in the log.
 * Bisected against a real export (V1/V2 loaded, V3 did not) and settled by
 * probe V4. */
/* The track's RESTING send levels, read off its chain slot. davebox stores them
 * as a linear gain 0..1 (`LEVEL_KNOB_SPECS`), which defaultSends converts to dB.
 *
 * ⭑ Without this the sends exported SILENT even when the user had set them:
 * `defaultSends(null)` writes -70, and the automation lanes only cover a send
 * that was automated. A set with a static reverb send lost it entirely.
 * Two reads per track, once per export — the whole thing is a one-shot. */
function trackSendLevels(t) {
    const ts = slotIndex(t);
    const g = (key) => {
        const v = parseFloat(engineGetSlotParam(ts, key));
        return isFinite(v) && v > 0 ? v : 0;
    };
    return [g('send_a'), g('send_b')];
}

function paStampMixer(mixer, ids) {
    for (const field in ids) {
        if (field === 'send_a' || field === 'send_b') {
            const idx = field === 'send_a' ? 0 : 1;
            const cur = (mixer.sends && mixer.sends[idx]) || { isEnabled: true, amount: -70 };
            const amt = (cur.amount && typeof cur.amount === 'object') ? cur.amount.value : cur.amount;
            mixer.sends[idx] = { isEnabled: cur.isEnabled !== false,
                                 amount: { value: amt, id: ids[field] } };
        } else {
            const cur = mixer[field];
            mixer[field] = { value: (cur && typeof cur === 'object') ? cur.value : cur, id: ids[field] };
        }
    }
    return mixer;
}
export function exportStampForTest(mixer, ids) { return paStampMixer(mixer, ids); }
export function exportTrackForTest(t, ctx) { return buildTrack(t, ctx); }
/* The test hook is the SAME function the export calls — not a copy of it. A
 * second implementation would pass its pins while the real path drifted. */
export function exportSchwungNameForTest(mod, internal, rec, patchName, dbName) {
    return schwungTrackName(mod, internal, rec, patchName, dbName);
}

/* Overwrite a mixer's send amounts with the track's own resting levels. */
function withSendLevels(mixer, t) {
    mixer.sends = defaultSends(trackSendLevels(t));
    return mixer;
}

/* ── AUDIO TRACKS ─────────────────────────────────────────────────────────
 * (Josh, 2026-10-31: "render slice clips to audio") One Live audio track per
 * Audio track. The shape is Move's own, captured from a set made on the Move
 * with an audio track: the track is `kind: "audio"`, and a clip names its
 * sample, its region and loop IN BEATS, and `warping.tempoAfterLastMarker` —
 * the sample's own tempo (Move read 120 off the file; setting 240 on the Move
 * wrote 240, the region unchanged).
 *
 * Each clip is its export take (pollExportFlatten): the clip recorded as it
 * plays, through its track's effects at its fader and pan, exactly as long as
 * it loops. It is warped at the tempo it was recorded at — its ticks over its
 * frames, exact, not the rounded `bpm` read. Its automation (the Audio lanes,
 * volume and pan) is IN the recording, so none of it is written again; only
 * the sends, which the take does not hold, come across on the mixer. */
function auClipName(t, c) { return 'T' + (t + 1) + ' ' + String.fromCharCode(65 + c); }

function round6(x) { return Math.round(x * 1e6) / 1e6; }

/* One Audio clip as a Live audio clip: its take, or null (it is silent). */
function buildAudioClip(t, c, ctx) {
    const k = ctx.auTakes && ctx.auTakes[t + '_' + c];
    if (!k || !(k.nframes > 0) || !(k.ticks > 0)) return null;
    const sampleUri = 'Samples/' + encodeURIComponent(assignSampleDest(ctx, k.path, auClipName(t, c) + '.wav'));
    const tempo = round6(k.ticks / 96 * 60 * 44100 / k.nframes);
    const len = round6(k.ticks / 96);
    paDecorateClip(t, c, [], ctx, k.ticks);
    return {
        isPlaying: false,
        name: '',
        color: null,
        isEnabled: true,
        timeSignature: { upper: 4, lower: 4 },
        region: { start: 0, end: len, loop: { start: 0, end: len, isEnabled: true } },
        stepEditorScrollPosition: 0.0,
        sampleUri: sampleUri,
        warping: { markers: [], tempoAfterLastMarker: tempo },
        gain: 0,
        transpose: 0,
        detune: 0,
        envelopes: []
    };
}

function buildAudioTrack(t, r, ctx) {
    const clipSlots = [];
    for (let i = 0; i < EXPORT_SCENES; i++) {
        const clip = buildAudioClip(t, i, ctx);
        if (clip) clip.color = r.color;
        if (clip && ctx.paEnvelopes && ctx.paEnvelopes.length) clip.envelopes = ctx.paEnvelopes;
        clipSlots.push({ hasStop: true, clip: clip });
    }
    return {
        kind: 'audio',
        name: r.name,
        color: r.color,
        isSelected: t === 0,
        clipSlots: clipSlots,
        devices: r.devices,
        mixer: paStampMixer(withSendLevels(r.mixer || defaultMixer(), t), ctx.paMixerIds[t] || {})
    };
}
export function exportAudioTrackForTest(t, ctx) { const r = resolveTrack(t, ctx); paPrepareTrack(t, r, ctx); return buildAudioTrack(t, r, ctx); }

/* THE CHANNEL STRIP, carried to Live (Josh, 2026-11-15: map it to Live's own
 * devices): a track whose strip does something gets a Compressor then a
 * Channel EQ after its instrument — the strip's order, comp before EQ. An
 * APPROXIMATION, said so in the export: Live's Channel EQ has its own fixed
 * corners (100 Hz / a high shelf) and its mid is ±12 dB over 120 Hz - 7.5 kHz,
 * so our ±15 dB / 125 Hz - 8 kHz mid is clamped into it; the Compressor takes
 * the one knob's threshold, ratio, make-up, attack and release exactly.
 * Appended to the TRACK's devices, after the rack — never inside it: Move's
 * racks are signed presets (lockSeal), and editing one breaks the signature.
 * A flat strip adds nothing (the export is unchanged). An Audio track's strip
 * is in its Dry take already. Device shapes copied from a set Move wrote. */
const dbToLin = (db) => Math.pow(10, db / 20);
export function stripLiveDevices(v) {
    const eqOn = !!(v.eq_low || v.eq_mid || v.eq_high);
    const a = Math.max(0, Math.min(1, v.comp || 0));
    const out = [];
    if (a > 0) out.push({ presetUri: null, kind: 'compressor', name: 'Comp (dAVEBOx strip)', parameters: {
        Attack: 25.0, AutoReleaseControlOnOff: false, DryWet: 1.0, Enabled: true, ExpansionRatio: 1.15,
        Gain: 7 * a, GainCompensation: false, Knee: 6.0, LogEnvelope: true, Model: 'Peak',
        Ratio: 1 + 3 * a, Release: 300.0,
        SideChainEq_Freq: 80.0, SideChainEq_Gain: 0.0, SideChainEq_Mode: 'High pass', SideChainEq_On: false, SideChainEq_Q: 0.41,
        Threshold: dbToLin(-30 * a) }, deviceData: {} });
    if (eqOn) out.push({ presetUri: null, kind: 'channelEq', name: 'EQ (dAVEBOx strip)', parameters: {
        Enabled: true, Gain: 1.0, HighShelfGain: dbToLin(Math.max(-15, Math.min(15, v.eq_high || 0))),
        HighpassOn: false, LowShelfGain: dbToLin(Math.max(-15, Math.min(15, v.eq_low || 0))),
        MidFrequency: Math.max(120, Math.min(7500, stripMidHz(v.eq_mid_freq ?? 0.5))),
        MidGain: dbToLin(Math.max(-12, Math.min(12, v.eq_mid || 0))) }, deviceData: {} });
    return out;
}
/* Track t's strip as the host holds it (one read), or null: a chain slot's, or
 * the Move bus a Move track plays through. */
function stripOfTrack(t) {
    const route = S.trackRoute ? S.trackRoute[t] : 0;
    let raw = null;
    if (route === 0) raw = engineGetSlotParam(slotIndex(t), 'strip');
    else if (route === 1) {
        const bus = moveBusForChannel(S.trackChannel ? S.trackChannel[t] : t + 1) | 0;
        if (bus > 0) raw = engineGet(0, moveBusComp(bus), 'strip');
    }
    return raw ? stripParseWire(raw) : null;
}

function buildTrack(t, ctx) {
    const r = resolveTrack(t, ctx);
    /* the channel strip as Live devices (a MIDI track; not the Conductor) */
    if (!(S.trackPadMode && (padSampled(S.trackPadMode[t]) || S.trackPadMode[t] === PAD_MODE_CONDUCT))) {
        const sv = stripOfTrack(t);
        const sd = sv ? stripLiveDevices(sv) : [];
        if (sd.length) { r.devices = (r.devices || []).concat(sd); (ctx.stripTracks = ctx.stripTracks || []).push(t + 1); }
    }
    /* Ids must exist on the mixer before any clip can point at one. */
    paPrepareTrack(t, r, ctx);
    if (S.trackPadMode && padSampled(S.trackPadMode[t])) return buildAudioTrack(t, r, ctx);
    /* Melodic tracks bake clip notes via _export; drum tracks flatten their
     * polymetric lanes via _export_drum. DSP is authoritative — empty clips
     * return count 0 → empty slot. The Conductor track emits no MIDI of its
     * own → exported as a dummy with empty clip slots (preserving the 8-track
     * layout); its own clips are never exported as notes. */
    const isConductor = (S.trackPadMode && S.trackPadMode[t] === PAD_MODE_CONDUCT);
    const clipSlots = [];
    for (let i = 0; i < EXPORT_SCENES; i++) {
        const clip = isConductor ? null : buildClip(t, i, ctx);
        /* A clip wears its track's colour, as every clip in a set Move writes
         * does (an integer palette index). It was null, which a real set never
         * has on a clip -- only on a scene -- and a tester's Live refused the
         * bundle with "cannot convert to i: color" (2026-10-09). */
        if (clip) clip.color = r.color;
        if (clip && ctx.paEnvelopes && ctx.paEnvelopes.length) clip.envelopes = ctx.paEnvelopes;
        clipSlots.push({ hasStop: true, clip: clip });
    }
    return {
        kind: 'midi',
        name: r.name,
        color: r.color,
        isSelected: t === 0,
        clipSlots: clipSlots,
        isNoteRepeatOn: false,
        noteRepeatRate: '1/16',
        noteRepeatArpeggio: { style: 'chordRepeat' },
        uiOctaveIndex: 4,
        midiInputMode: 'auto',
        midiOutputEndpoint: null,
        devices: r.devices,
        /* Resting send levels first, then the automation stamp — the stamp
         * KEEPS whatever amount it finds, so the order matters. */
        mixer: paStampMixer(withSendLevels(r.mixer || defaultMixer(), t), ctx.paMixerIds[t] || {})
    };
}

/* Ableton's name for each dAVEBOx scale, in SCALE_NAMES order (the interval
 * sets match seq8.c SCALE_IVLS): Blues 0 3 5 6 7 10 is Live's Minor Blues,
 * Diminished 0 2 3 5 6 8 9 11 its Whole-half Dim. Every dAVEBOx scale has a
 * Live equivalent; an index out of range exports as Major. */
export const ABL_SCALE_NAMES = [
    'Major', 'Minor', 'Dorian', 'Phrygian', 'Lydian', 'Mixolydian',
    'Locrian', 'Harmonic Minor', 'Melodic Minor',
    'Major Pentatonic', 'Minor Pentatonic', 'Minor Blues', 'Whole Tone', 'Whole-half Dim.'
];
export function ablScaleName(i) { return ABL_SCALE_NAMES[i] || 'Major'; }
export function exportSongForTest(bpm, ctx) { return buildSong(bpm, ctx); }

function buildSong(bpm, ctx) {
    /* ⭑ ONE read for the whole project (see the DSP's `pa_export`), before any
     * track is built — the id counter runs document-wide, so it cannot be
     * per-track. Starts at 2: `grooveId` uses 1, and real Move files number
     * from 2 upward. */
    ctx.paLanes = [];
    ctx.paMixerIds = {};
    ctx.paBendSemis = {};
    ctx.nextPaId = 2;
    const lanes = parseInt(host_module_get_param('pa_export'), 10);
    if (isFinite(lanes) && lanes > 0) {
        const body = host_read_file(EXPORT_PA_PATH);
        if (body) ctx.paLanes = parsePaDump(body);
    }
    const tracks = [];
    for (let t = 0; t < NUM_TRACKS; t++) tracks.push(buildTrack(t, ctx));
    const scenes = [];
    for (let i = 0; i < EXPORT_SCENES; i++) scenes.push({ name: '', color: null });
    return {
        '$schema': 'http://tech.ableton.com/schema/song/1.8.2/song.json',
        stepEditorResolution: '1/16',
        tempo: bpm,
        globalGrooveAmount: 0.0,
        rootNote: (S.padKey | 0),
        scale: ablScaleName(S.padScale | 0),
        melodicLayout: 'inKey',
        tracks: tracks,
        returnTracks: EXPORT_RETURNS.map((n, i) => emptyReturnTrack(n, i + 1)),
        masterTrack: ctx.master,
        scenes: scenes,
        grooves: [],
        metadata: { usedFeatures: [] }
    };
}

/* ---- filename helpers ---------------------------------------------------- */

function pad2(n) { return n < 10 ? '0' + n : '' + n; }

function dateStamp() {
    const d = new Date();
    return '' + d.getFullYear() + pad2(d.getMonth() + 1) + pad2(d.getDate());
}

/* Filesystem-safe set name; spaces collapsed, exotic chars dropped. */
export function sanitizeName(name) {
    const s = (name || '').replace(/[^A-Za-z0-9 _-]/g, '').replace(/\s+/g, ' ').trim();
    return s || 'davebox';
}

/* <set>-YYYYMMDD.ablbundle, appending -2/-3/... on same-day collisions. */
function uniqueOutPath(base) {
    let p = EXPORT_OUT_DIR + '/' + base + '.ablbundle';
    if (!host_file_exists(p)) return p;
    for (let i = 2; i < 1000; i++) {
        p = EXPORT_OUT_DIR + '/' + base + '-' + i + '.ablbundle';
        if (!host_file_exists(p)) return p;
    }
    return p;
}

/* ---- public: menu action + confirm + tick drain -------------------------- */

/* Menu action (MIDI-handler context). If transport is running, show the
 * stop-transport notice and bail; otherwise open the Yes/No confirm dialog
 * (rendered inside the open global menu, like Clear Session). */
function requestExport() {
    if (S.playing) {
        showStopTransportNotice();   /* over the Project menu, which stays */
        return;
    }
    S.confirmExport    = true;
    S.confirmExportSel = 1;     /* default No */
    S.screenDirty      = true;
}

/* Confirm-dialog "Yes" commit (MIDI-handler context). Re-checks transport in
 * case it started while the dialog was open. If a Conductor exists, advance to
 * the "Apply Conductor?" stage instead of arming the export; otherwise arm. */
function confirmExportStart() {
    S.confirmExport = false;
    if (S.playing) {
        showStopTransportNotice();   /* over the Project menu, which stays */
        return;
    }
    if (conductorTrackIdx() >= 0) {
        S.confirmExportCondPhase = true;
        S.confirmExportCondSel   = 1;   /* default NO */
        S.screenDirty            = true;
        return;
    }
    S.exportApplyConductor = false;
    armExport();
}

/* Arm the deferred export (drained in tick()). Caller has already resolved
 * S.exportApplyConductor and confirmed transport is stopped. */
function armExport() {
    /* Export is OFFLINE: a track's MIDI FX module is not in it (the done
     * dialog says which). */
    S.exportMidiFxLeftOut    = midiFxLeftOut();
    S.confirmExportCondPhase = false;
    S.globalMenuOpen         = false;
    if (S.trackPadMode.some((m) => padSampled(m))) {
        /* the takes are read in the tick (get_param), then recorded */
        S.exportFlatten = { phase: 'list' };
        showActionPopup('EXPORTING', 'Audio tracks');
        return;
    }
    S.pendingExport = true;
    showActionPopup('EXPORTING', '...');
}

/* ── AUDIO TRACKS ARE RECORDED FIRST ──────────────────────────────────────
 * (Josh, 2026-11-02: "let's simply flatten audio tracks before exporting.
 * the juice isn't worth the squeeze" · "export flattens"; then, on what that
 * must mean: Live sounds like the project, and the project is untouched.)
 * Before the set is written, every Audio clip that sounds is recorded as it
 * plays, one after another (the engine's export_take): its track's chain slot
 * with its effects, at its fader and pan; muted or soloed out all the same;
 * with the Conductor's clip in its row when Apply Conductor is Yes; exactly as
 * long as it loops; after a warm-up pass so what rings over the loop point is
 * at its start. Each take goes to Live as that clip's audio
 * (buildAudioClip). Nothing in the project changes — no clip is replaced, and
 * the takes are deleted once the bundle is packed. Back while one records
 * cancels the export. */
const EXPORT_TAKES_DIR = EXPORT_OUT_DIR + '/takes';
const RS_IDLE = 0, RS_ARMED = 1, RS_STARTING = 2, RS_RECORDING = 3,
      RS_DONE = 4, RS_CANCELLED = 5, RS_FAILED = 6;

function sampling() {
    try { return !!host_sampler_is_recording(); } catch (e) { return false; }
}

function exportTakesFail(...lines) {
    const f = S.exportFlatten;
    if (f && f.sent && (S.resampleState | 0) !== RS_IDLE)
        S.pendingDefaultSetParams.push({ key: 'resample_clear', val: '1' });
    S.exportFlatten = null;
    S.exportTakes = null;
    if (S.resampleTake && S.resampleTake.exportTakes) S.resampleTake = null;
    host_system_cmd("rm -rf '" + EXPORT_TAKES_DIR + "'");
    showActionPopupFor(4000, 'NOT EXPORTED', ...lines);
    S.pendingMenuAt = 'Export to Ableton...';
}

function takeName(k) { return (k.t + 1) + clipLetter(k.c); }

/* The card while a take runs: which clip, how far (pct, -1: not yet), and why
 * it records in real time (RS_RT_*). Drawn again only when one changes. */
function exportTakeCard(f, k, pct, why) {
    const head = 'Audio ' + takeName(k) + ', ' + (f.i + 1) + '/' + f.list.length + (pct >= 0 ? '  ' + pct + '%' : '');
    const key = head + '|' + why;
    if (key === f.shown) return;
    f.shown = key;
    showActionPopupFor(60000, 'EXPORTING', head, ...rtLines(why), 'Back cancels');
}

/* Every tick while S.exportFlatten is set (tick context: get_param works). */
function pollExportFlatten() {
    const f = S.exportFlatten;
    if (!f) return;
    if (f.phase === 'list') {
        const cond = S.exportApplyConductor ? 1 : 0;
        const list = [];
        for (let t = 0; t < NUM_TRACKS; t++) {
            if (!padSampled(S.trackPadMode[t])) continue;
            for (let c = 0; c < NUM_CLIPS; c++) {
                const ticks = parseInt(host_module_get_param('export_take_ticks_t' + t + '_c' + c + '_k' + cond), 10);
                if (ticks === -1) {
                    /* past the cap: the clip itself, or where it and the Conductor's meet */
                    const own = cond ? parseInt(host_module_get_param('export_take_ticks_t' + t + '_c' + c + '_k0'), 10) : -1;
                    if (own === -1) exportTakesFail((t + 1) + clipLetter(c) + ' is longer', 'than 256 bars');
                    else exportTakesFail((t + 1) + clipLetter(c) + ' and its', 'Conductor clip', 'meet past 256 bars');
                    return;
                }
                if (!(ticks > 0)) continue;
                list.push({ t, c, ticks, cond, path: EXPORT_TAKES_DIR + '/t' + t + '_c' + c + '.wav', nframes: 0 });
            }
        }
        if (!list.length) { S.exportFlatten = null; S.exportTakes = {}; S.pendingExport = true; return; }
        if (S.clockFollowOn) { exportTakesFail('Clock Follow is on'); return; }
        host_system_cmd("rm -rf '" + EXPORT_TAKES_DIR + "'");
        host_ensure_dir(EXPORT_OUT_DIR);
        host_ensure_dir(EXPORT_TAKES_DIR);
        Object.assign(f, { phase: 'send', list, i: 0, sent: false });
        /* the surface is held as for any take: Back cancels (ui_resample) */
        S.resampleTake = { convert: true, exportTakes: true };
        return;
    }
    const k = f.list[f.i];
    const st = S.resampleState | 0;
    if (f.phase === 'send') {
        if (st !== RS_IDLE || sampling() || S.playing) return;
        S.pendingDefaultSetParams.push({ key: 'export_take',
            val: k.t + ' ' + k.c + ' ' + k.ticks + ' ' + k.cond + ' |' + k.path });
        Object.assign(f, { phase: 'run', sent: true, seen: false, stopSent: false, at: nowMs(), shown: '' });
        exportTakeCard(f, k, -1, 0);
        return;
    }
    if (st === RS_IDLE) {
        if (!f.seen && nowMs() - f.at > 3000) exportTakesFail('Audio ' + takeName(k), 'No response');
        return;
    }
    f.seen = true;
    if (st === RS_ARMED || st === RS_STARTING || st === RS_RECORDING) {
        /* how far it is, and why it records in real time when it does */
        const frames = S.resampleFrames >>> 0, done = S.resampleDone >>> 0;
        exportTakeCard(f, k, st === RS_RECORDING && frames ? Math.min(99, Math.floor(done * 100 / frames)) : -1, S.resampleRtWhy | 0);
        return;
    }
    if (st === RS_DONE) {
        if (!f.stopSent) {
            f.stopSent = true;
            k.nframes = S.resampleFrames >>> 0;
            S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' });
        }
        if (sampling()) return;                     /* the file is still being written */
        if (!k.nframes || !host_file_exists(k.path)) { exportTakesFail('Audio ' + takeName(k), 'Not recorded'); return; }
        S.pendingDefaultSetParams.push({ key: 'resample_clear', val: '1' });
        f.i++;
        f.phase = 'send';
        if (f.i < f.list.length) return;
        /* every take is in */
        S.exportTakes = {};
        for (const x of f.list) S.exportTakes[x.t + '_' + x.c] = x;
        S.exportFlatten = null;
        S.resampleTake = null;
        S.pendingExport = true;
        return;
    }
    if (st === RS_CANCELLED) { if (!sampling()) exportTakesFail('Cancelled'); return; }
    if (st === RS_FAILED) {
        const err = parseInt(host_module_get_param('resample_err'), 10) | 0;
        if (S.playing) S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' });
        exportTakesFail('Audio ' + takeName(k), RS_ERR_TEXT[err] || 'Could not start');
    }
}

/* "Apply Conductor?" stage commit (jog click). sel: 0=YES, 1=NO, 2=CANCEL.
 * Exported: ui.js calls it from the jog-click handler (unexported it was
 * tree-shaken out of the esbuild bundle — audit js-modules-2). */
export function confirmExportCondClick() {
    if (S.confirmExportCondSel === 2) {       /* CANCEL: abort the whole export */
        S.confirmExportCondPhase = false;
        S.screenDirty            = true;
        return;
    }
    if (S.playing) {                          /* transport started while dialog open */
        S.confirmExportCondPhase = false;
        showStopTransportNotice();   /* over the Project menu, which stays */
        return;
    }
    S.exportApplyConductor = (S.confirmExportCondSel === 0);
    armExport();
}

/* tick() drain. Two-phase so the "EXPORTING…" popup renders BEFORE the blocking
 * packager call (host_system_cmd waitpid's the python run): phase 1 just shows
 * the popup and arms phase 2 for the next tick; the render between ticks paints
 * EXPORTING; phase 2 does the (blocking) build + pack + report. */
function pollPendingExport() {
    pollExportFlatten();
    if (S.pendingExport) {
        /* the clips' notes rendered first, off the engine's audio thread */
        S.pendingExport     = false;
        S.exportRenderWait  = askRender(renderTracksMask(), (1 << EXPORT_SCENES) - 1, S.exportApplyConductor);
        showActionPopup('EXPORTING', '...');
        S.screenDirty = true;
        return;
    }
    if (S.exportRenderWait) {
        const st = renderState(S.exportRenderWait);
        if (st === 0) return;
        S.exportRenderWait = null;
        if (st === 1) { S.pendingExportRun = true; return; }   /* built next tick */
        if (S.exportTakes && Object.keys(S.exportTakes).length) host_system_cmd("rm -rf '" + EXPORT_TAKES_DIR + "'");
        S.exportTakes = null;
        showActionPopup('EXPORT FAIL', renderFailText(st));
        return;
    }
    if (!S.pendingExportRun) return;
    S.pendingExportRun = false;
    /* the Audio clips' takes: packed into the bundle, then deleted, whatever
     * becomes of this export */
    const auTakes = S.exportTakes || {};
    S.exportTakes = null;
    try { exportRun(auTakes); }
    finally {
        if (Object.keys(auTakes).length) host_system_cmd("rm -rf '" + EXPORT_TAKES_DIR + "'");
        host_system_cmd("rm -rf '" + EXPORT_RENDER_DIR + "'");   /* the clips' notes, read */
    }
}

/* The tracks whose clips are notes in the bundle: every one but the
 * Conductor (no MIDI of its own) and the Audio / Slicer tracks (their takes). */
function renderTracksMask() {
    let m = 0;
    for (let t = 0; t < NUM_TRACKS; t++) {
        const pm = S.trackPadMode ? S.trackPadMode[t] : 0;
        if (pm !== PAD_MODE_CONDUCT && !padSampled(pm)) m |= 1 << t;
    }
    return m;
}

function exportRun(auTakes) {
    /* Push the EXPORTING frame to the screen before we block on the packager. */
    host_flush_display();

    /* Tempo: get_param is valid here (tick context). */
    let bpm = 120.0;
    const v = parseFloat(host_module_get_param('bpm'));
    if (v > 0 && isFinite(v)) bpm = v;

    const drift  = readJsonAsset('drift-dummy.json');
    const master = readJsonAsset('ableton-master.json');
    if (!drift || !master) {
        showActionPopup('EXPORT FAIL', 'NO TEMPLATE');
        return;
    }

    /* Route-aware instrument/name/color sources (Phase 2). Missing sources
     * degrade gracefully — every track still gets the Dummy Drift + dB N. */
    const ctx = {
        drift: drift,
        master: master,
        moveMap: buildMoveChannelMap(loadMoveSong()),
        chainCfg: loadChainConfig(),
        samples: [],          /* {src,dest} manifest → pack.py copies into Samples/ */
        sampleBySrc: {},      /* src → dest (dedupe shared samples) */
        usedDest: {},         /* dest names taken (avoid basename collisions) */
        auTakes: auTakes      /* "t_c" → an Audio clip's take (pollExportFlatten) */
    };

    /* Fresh staging dir FIRST (the clips' notes were rendered before this,
     * into EXPORT_RENDER_DIR, which is not inside it). */
    host_ensure_dir(EXPORT_OUT_DIR);
    removeStagingDir();
    host_ensure_dir(EXPORT_STAGING);

    let songJson;
    try {
        songJson = JSON.stringify(buildSong(bpm, ctx));
    } catch (e) {
        showActionPopup('EXPORT FAIL', 'BUILD');
        return;
    }

    if (!host_write_file(EXPORT_STAGING + '/Song.abl', songJson)) {
        showActionPopup('EXPORT FAIL', 'WRITE SONG');
        return;
    }

    const base    = sanitizeName(S.currentSetName) + '-' + dateStamp();
    const outPath = uniqueOutPath(base);
    const statusP = EXPORT_STAGING + '/pack-status.json';

    const args = {
        staging: EXPORT_STAGING,
        out: outPath,
        samples: ctx.samples,   /* {src,dest} resolved from Move instrument sampleUris */
        status: statusP
    };
    host_write_file(EXPORT_STAGING + '/pack-args.json', JSON.stringify(args));

    /* Only fixed, space-free paths appear on the shell command line; the set
     * name (which may contain spaces) lives inside pack-args.json. */
    const cmd = "sh -c '/usr/bin/python3 " + EXPORT_MODULE_DIR +
                "/pack.py " + EXPORT_STAGING + "/pack-args.json'";
    const rc = host_system_cmd(cmd);

    let okStatus = null, errMsg = null;
    const st = host_read_file(statusP);
    if (st) {
        try {
            const s = JSON.parse(st);
            if (s && s.ok) okStatus = s;
            else errMsg = (s && s.error) ? String(s.error) : 'PACK ERR';
        } catch (e) { errMsg = 'BAD STATUS'; }
    } else {
        errMsg = 'NO STATUS rc=' + rc;
    }

    /* Clean up the scratch workspace (Song.abl + manifest + copied Samples/) —
     * the finished bundle lives in EXPORT_OUT_DIR; staging is no longer needed. */
    removeStagingDir();

    if (okStatus) {
        /* Persistent "Exported to <path>" dialog — stays up until the user OKs it
         * (reuses the global-menu dialog machinery: re-open the menu in dialog mode). */
        S.exportDonePath    = String(okStatus.out || outPath);
        S.exportDoneMissing = (okStatus.missing && okStatus.missing.length) ? okStatus.missing.length : 0;
        S.exportStripApprox = ctx.stripTracks || [];   /* the strip went as Live devices: an approximation, said */
        S.exportDoneDialog  = true;
        S.globalMenuOpen    = true;
        S.screenDirty       = true;
    } else {
        showActionPopup('EXPORT FAIL', String(errMsg).slice(0, 18));
        S.pendingMenuAt = 'Export to Ableton...';   /* back to the Project menu */
    }
}

export { requestExport, confirmExportStart, pollPendingExport };
