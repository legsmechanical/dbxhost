/* ui_remote_sound.mjs — a track's instrument, type and effects, chosen in the
 * browser (ui_remote_ask). The pickers here make these same changes
 * (ui_sound remoteInstrPick / remoteModulePick, ui_dialogs
 * requestTrackModeChange); what the device asks about first is asked there.
 *
 *   cat                              what the pickers list, into ui_cat
 *   inst <track> <v> [module] [yes|resample]   v: ui_constants INSTR_*
 *   mod <track> <component> <module|-> [yes]
 *   fxmove <track> <component> <1-4>
 *   mode <track> <0 keys|1 drums> [yes] */
import { S, conductorTrackIdx } from './ui_state.mjs';
import { nowMs } from './ui_clock.mjs';
import { auConvertOffered } from './ui_audio_convert.mjs';
import { INSTR_AUDIO, INSTR_CONDUCT, INSTR_SLICER, NUM_CLIPS, NUM_TRACKS, PAD_MODE_AUDIO, PAD_MODE_CONDUCT,
         PAD_MODE_DRUM, PAD_MODE_SLICER, padSampled } from './ui_constants.mjs';
import { engineListModules, engineLoadedModule, slotIndex } from './ui_engine.mjs';
import { remoteFxMove, remoteInstrPick, remoteModulePick } from './ui_sound.mjs';

const OK = 0, NO = 1, CONFIRM = 2, CHOICE = 3;
const CONVERT_MS = 20000;         /* a conversion waiting for the engine's memory gives up before this */

const hasNotes = (t) => {
    for (let c = 0; c < NUM_CLIPS; c++) if (S.clipNonEmpty[t][c] || S.drumClipNonEmpty[t][c]) return true;
    return false;
};

/* What the device's dialogs count (drawTypeChangeConfirm, drawModuleSwapConfirm). */
function clears(c) {
    const p = [];
    if (c.macros) p.push(c.macros + (c.macros === 1 ? ' macro target' : ' macro targets'));
    if (c.lanes) p.push(c.lanes + (c.lanes === 1 ? ' automation lane' : ' automation lanes'));
    return 'Clears ' + p.join(' and ') + ' on this track';
}
function reply(r, ans) {
    if (r.no) ans(NO, r.no);
    else if (r.clears) ans(CONFIRM, clears(r.clears));
    else ans(OK);
}

/* The module lists, one kind a tick (each reads a folder): "synth;id=Name;…~fx;…~midi;…" */
const KINDS = [['synth', 'synth'], ['fx', 'fx1'], ['midi', 'midi_fx1']];
const plain = (s) => String(s).replace(/[;=~]/g, ' ').trim();
function catalog(q, ans) {
    const out = [];
    q.poll = () => {
        const [name, comp] = KINDS[out.length];
        out.push([name, ...engineListModules(comp).map((m) => plain(m.id) + '=' + plain(m.name))].join(';'));
        if (out.length < KINDS.length) return;
        q.poll = null;
        host_module_set_param('ui_cat', out.join('~'));
        ans(OK);
    };
}

/* The type change itself runs in the tick (ui_tick), and may wait there or be
 * refused: answered once the track is, or is not, what was asked. */
function converting(q, t, mode, ans) {
    const at = nowMs(), was = S.actionPopupLines;
    q.poll = () => {
        const pc = S.pendingTrackConvert;
        const waits = (pc && pc.t === t) || S.pendingConductConvert === t || S.pendingConductReadback;
        if (waits && nowMs() - at < CONVERT_MS) return;
        q.poll = null;
        if (S.trackPadMode[t] === mode) ans(OK);
        else ans(NO, S.actionPopupLines !== was && S.actionPopupLines.length ? S.actionPopupLines : 'Not changed');
    };
}

function toType(q, t, v, yes, ans) {
    const cur = S.trackPadMode[t];
    const mode = v === INSTR_CONDUCT ? PAD_MODE_CONDUCT : v === INSTR_AUDIO ? PAD_MODE_AUDIO : PAD_MODE_SLICER;
    if (cur === mode) { ans(OK); return; }
    if (S.playing) { ans(NO, 'Stop playback to change the track type'); return; }
    const leaving = padSampled(cur) && hasNotes(t);
    if (mode === PAD_MODE_CONDUCT) {
        const other = conductorTrackIdx();
        if (other >= 0 && other !== t) { ans(NO, 'Track ' + (other + 1) + ' is the Conductor'); return; }
        if (!yes) {
            ans(CONFIRM, [leaving ? 'Its steps and samples will be cleared' : 'Its clips steer the other tracks instead of playing',
                          'Its note effects, arp and automation are cleared']);
            return;
        }
        S.pendingConductConvert = t;
        converting(q, t, mode, ans);
        return;
    }
    if (leaving && !yes) { ans(CONFIRM, 'Its steps and samples will be cleared'); return; }
    if (mode === PAD_MODE_AUDIO && !padSampled(cur)) {
        const synth = S.trackRoute[t] === 1 || (S.trackRoute[t] === 0 && !!engineLoadedModule(slotIndex(t), 'synth'));
        const offer = auConvertOffered(t, synth);
        if (!yes && offer) { ans(CHOICE, ['Its notes will be cleared', 'Or its clips can be recorded as audio first']); return; }
        if (yes === 'resample' && offer) {
            /* its progress is the device's card; nothing to wait for here */
            S.auConvertSrc = -1;
            S.pendingAuConvertStart = t;
            ans(OK, 'Recording its clips on the Move');
            return;
        }
    }
    if (!yes && hasNotes(t)) { ans(CONFIRM, 'Its notes will be cleared'); return; }
    S.pendingTrackConvert = mode === PAD_MODE_AUDIO ? { t, toAudio: true } : { t, toSlicer: true };
    converting(q, t, mode, ans);
}

function inst(q, t, a, ans) {
    const v = parseInt(a[0], 10);
    const yes = a.indexOf('yes') > 0 ? 'yes' : a.indexOf('resample') > 0 ? 'resample' : '';
    if (!(v >= 0)) { ans(NO, 'Not an instrument'); return; }
    if (v === INSTR_CONDUCT || v === INSTR_AUDIO || v === INSTR_SLICER) { toType(q, t, v, yes, ans); return; }
    const cur = S.trackPadMode[t];
    if (padSampled(cur) || cur === PAD_MODE_CONDUCT) {
        if (S.playing) { ans(NO, 'Stop playback to change the track type'); return; }
        if (padSampled(cur) && !yes && hasNotes(t)) { ans(CONFIRM, 'Its steps and samples will be cleared'); return; }
    }
    const id = a[1] && a[1] !== '-' && a[1] !== 'yes' ? a[1] : '';
    reply(remoteInstrPick(t, v, id, !!yes), ans);
}

function mode(q, t, a, ans) {
    const drum = a[0] === '1', cur = S.trackPadMode[t];
    if (padSampled(cur) || cur === PAD_MODE_CONDUCT) { ans(NO, 'Choose an instrument first'); return; }
    if ((cur === PAD_MODE_DRUM) === drum) { ans(OK); return; }
    if (S.playing) { ans(NO, 'Stop playback to change the track type'); return; }
    if (drum && a[1] !== 'yes' && hasNotes(t)) { ans(CONFIRM, 'Existing notes may be lost'); return; }
    S.pendingTrackConvert = { t, toDrum: drum };
    converting(q, t, drum ? PAD_MODE_DRUM : 0, ans);
}

/* One request (ui_remote_ask). undefined: not one of these. */
export function remoteSound(q, ans) {
    const v = q.verb;
    if (v === 'cat') { catalog(q, ans); return null; }
    if (v !== 'inst' && v !== 'mod' && v !== 'fxmove' && v !== 'mode') return undefined;
    const t = parseInt(q.args[0], 10), a = q.args.slice(1);
    if (!(t >= 0 && t < NUM_TRACKS)) { ans(NO, 'Not a track'); return null; }
    /* a take, a conversion or a question up on the Move comes first */
    if (S.recordArmed || S.recordCountingIn || S.resampleTake || S.pendingTrackConvert || S.pendingConductConvert !== null) {
        ans(NO, 'The Move is recording or converting');
        return null;
    }
    if (S.confirmTypeChange || S.confirmModuleChange || S.confirmConvertToDrum || S.confirmConvertToConduct) {
        ans(NO, 'Answer the question on the Move first');
        return null;
    }
    if (v === 'inst') inst(q, t, a, ans);
    else if (v === 'mode') mode(q, t, a, ans);
    else if (v === 'mod') reply(remoteModulePick(t, String(a[0] || ''), a[1] && a[1] !== '-' ? a[1] : '', a[2] === 'yes'), ans);
    else reply(remoteFxMove(t, String(a[0] || ''), parseInt(a[1], 10)), ans);
    return null;
}
