/* ui_dsp_bridge.mjs
 * Single JS-side owner of the DSP↔JS contract: polling DSP state into the S
 * mirrors (pollDSP), the read/apply/refresh param-bank family, the clip/mute
 * sync family, sidecar restore, and tick-batched live-note dispatch. The
 * contract rules (rewritten 2026-10-05, verified against the host — the
 * versions that stood here described the host before the 09-05 param queue
 * and the 09-14 lane; davebox/CLAUDE.md "Critical constraints" is the one
 * statement of them):
 *   1. host_module_get_param WORKS anywhere, but each call is a blocking
 *      round trip costing a whole SPI frame (~2.9 ms), and it returns null on
 *      a mailbox timeout. So pollDSP (from tick) does the reading and MIDI
 *      handlers use the S mirrors (e.g. S.bpmMirror) — for speed and for a
 *      value that cannot come back null, not because a read there fails.
 *   2. Writes are ordered and fire-and-forget; the old "only the LAST
 *      set_param per buffer survives" is gone. Two writes to the SAME key
 *      before it drains still collapse to the last one, and the pending
 *      queues (pendingLiveNotes here, S.pendingDefaultSetParams in tick)
 *      remain the place to put ORDER between writes.
 *   3. Global (un-prefixed) keys are NOT dropped by the host — the
 *      overtake_dsp: path forwards any key verbatim (P6 audit, 2026-08-09).
 *      State that must land ATOMICALLY with the pad payload (active track,
 *      delete_held, ...) rides inside tN_padmap by design.
 * The queued targeted-sync/param-batching follow-up (full-sync freeze board
 * item) slots here once designed — syncClipsFromDsp is its surface.
 * Extracted from ui.js (Phase 6a of the modularity refactor, increment 1).
 */

import { auRecProjectReset } from './ui_audio_rec.mjs';
import { songPollAll, songProjectReset, songSnapClips, songPrefetchKeys } from './ui_song.mjs';
import { auInStale } from './ui_audio_input.mjs';
import { restoreChordSidecar, resetChordTransient, clearHeldChords } from './ui_chord_pads.mjs';
import { chordPadsOn, restoreCustomSidecar } from './ui_custom_chords.mjs';
import { restorePadModeSidecar } from './ui_pad_mode.mjs';
import {
    setButtonLED
} from '/data/UserData/schwung/shared/input_filter.mjs';
import { automationRefreshPresence, automationInvalidateMeta, automationWantsDrain, automationWantsFlags,
         automationWantsRingCheck, AUTOMATION_RING_KEY,
         automationWantsSeqVals, AUTOMATION_SEQ_KEY,
         AUTOMATION_FLAG_KEYS, bulkEncode, bulkDecode,
         automationNoteListChangedElsewhere } from './ui_automation.mjs';

import {
    NUM_TRACKS, NUM_CLIPS, CLIP_SLOTS, NUM_STEPS, DRUM_LANES, POLL_INTERVAL,
    TPS_VALUES, BANKS, PAD_MODE_DRUM, BANK_SOUND, isSoundBank, BANK_AUTOMATION, BANK_CHORD,
    INSTR_MOVE_MAX, INSTR_SCHWUNG, INSTR_MIDI_CH, INSTR_TRACK, moveInstrOwner, moveInstrDuplicates,
    MoveRec, LED_OFF, parseActionRaw, INSTR_NONE, ROUTE_NONE,
    INSTR_CONDUCT, PAD_MODE_CONDUCT, PAD_MODE_MELODIC_SCALE, DEFAULT_TRACK_OCTAVE,
    INSTR_AUDIO, INSTR_SLICER, PAD_MODE_AUDIO, PAD_MODE_SLICER, padSampled, SEQ_AUTO_TARGETS, auAutoBank, MACRO_LEGS_MAX } from './ui_constants.mjs';
import { auReadTrack, auForgetTrack, isSampledTrack, isAudioTrack, isSlicerTrack, AU_SLC, auRead } from './ui_audio.mjs';
import { mergeStemsSettle, mergeStemsWriting } from './ui_resample.mjs';
import { printActive } from './ui_print.mjs';
import { Red } from '/data/UserData/schwung/shared/constants.mjs';

import { S, conductorTrackIdx, noteUndoUnit } from './ui_state.mjs';
import { slotIndex, syncLinkAudioRoutingFromRoutes,
         invalidateLinkAudioRoutingCache, linkAudioRoutingJustEnabled, setSchwungLinkPublish,
         engineLoadedModule, engineLoadModule, engineSetChainParam, engineSet, engineSaveState } from './ui_engine.mjs';
import { clipHasContent, _clipIsEmpty, bankIsDoor } from './ui_pure.mjs';
import { showActionPopup, showActionPopupFor, writeSidecar, uuidToStatePath, uuidToUiStatePath,
         uuidToNewProjectPath, freshSidecar } from './ui_persistence.mjs';
import { computePadNoteMap, setActiveDrumLane, syncDrumClipContent,
    syncDrumLaneSteps, syncDrumLanesMeta, syncDrumRepeatState } from './ui_drummodel.mjs';
import { effectiveClip, forceRedraw, invalidateLEDCache } from './ui_leds.mjs';
import { sessionHasAnyContent } from './ui_scene.mjs';
/* Intentional ES-module cycle with ui_record.mjs (it imports liveSendNote +
 * the drum-rec arrays from here) — safe because both sides reference the
 * cycled bindings only inside function bodies, never at module-init time.
 * Keep it that way: no top-level use of anything from this import. */
import { disarmRecord } from './ui_record.mjs';
import { followActive } from './ui_prefs.mjs';
import { dspGet, dspGetInt, dspGetStr, prefetchTrackDigests, releaseTrackDigests,
         prefetchKeys, digestActive } from './ui_dsp_get.mjs';

/* Popup counterpart of the host's warnIfLinkDisabled (src/shadow/shadow_ui.js)
 * for a dAVEBOx screen dAVEBOx never opens (the host's own Link/System page).
 * Call right after syncLinkAudioRoutingFromRoutes() — checks
 * linkAudioRoutingJustEnabled() so this fires once per 0->1 transition, not
 * once per tick while routing stays on. */
function warnIfLinkAudioSystemDisabled() {
    if (!linkAudioRoutingJustEnabled()) return;
    let sysLinkOn = false;
    try { sysLinkOn = shadow_get_param(0, 'master_fx:system_link_enabled') === '1'; } catch (e) { /* keep default */ }
    if (!sysLinkOn)
        showActionPopup('LINK AUDIO ROUTE', 'requires Link', 'enabled in Move', 'System Settings');
}

const pendingLiveNotes = Array.from({length: NUM_TRACKS}, () => []);  /* buffered live notes flushed each tick */
export const pendingDrumNoteOffs = Array.from({length: NUM_TRACKS}, () => []);  /* drum tap note-offs deferred 1 tick to avoid coalescing with note-on */
export const _drumRecNoteOns  = [];  /* { track, laneNote, vel, ext? } — queued drum recording note-ons (ext = external-MIDI origin) */
export const _drumRecNoteOffs = [];  /* { track, laneNote, ext? } — queued drum recording note-offs */

/* Per-clip banks: NOTE FX (2), HARMZ (3), SEQ ARP (4), MIDI DLY (5) */
const PER_CLIP_BANKS  = [1, 2, 3, 4];

/* ------------------------------------------------------------------ */
/* Refresh / read helpers (per-clip banks, drum lanes, tarp, repeat)    */
/* ------------------------------------------------------------------ */

/* Immediately refresh S.seqActiveNotes for the given step if it is the current
 * sequencer position on the active track — call after any step state change. */
export function refreshSeqNotesIfCurrent(t, ac, absIdx) {
    if (absIdx !== S.trackCurrentStep[t] || ac !== S.trackActiveClip[t]) return;
    S.seqActiveNotes.clear();
    S.seqLastStep = -1;
    S.seqNoteOnClipTick = -1;
    if (S.clipSteps[t][ac][absIdx]) {
        const r = host_module_get_param('t' + t + '_c' + ac + '_step_' + absIdx + '_notes');
        if (r && r.trim().length > 0)
            r.trim().split(' ').forEach(function(sn) {
                const p = parseInt(sn, 10);
                if (p >= 0 && p <= 127) S.seqActiveNotes.add(p);
            });
    }
}

/* Read per-clip bank params from DSP into S.bankParams for track t.
 * Reads from clip[active_clip].pfx_params directly — immune to pfx_sync timing. */
export function refreshDrumLaneBankParams(t, lane) {
    const snap = dspGet('t' + t + '_l' + lane + '_pfx_snapshot');
    if (snap) {
        const v = snap.split(' ');
        if (v.length >= 9) {
            /* NOTE FX bank (1): gate_time, vel_offset, quantize */
            S.bankParams[t][1][0] = parseInt(v[0], 10) | 0;  /* Gate */
            S.bankParams[t][1][1] = parseInt(v[1], 10) | 0;  /* Vel  */
            S.bankParams[t][1][2] = parseInt(v[2], 10) | 0;  /* Qnt  */
            S.drumLaneQnt[t]      = S.bankParams[t][1][2];
            /* MIDI DLY bank (3): delay_time_idx, delay_level, repeat_times,
               fb_velocity, fb_gate_time, fb_clock at v[3..8]; delay_retrig at v[9]
               (K6 of the drum delay bank layout). */
            for (let k = 0; k < 6; k++) S.bankParams[t][3][k] = parseInt(v[3 + k], 10) | 0;
            if (v.length >= 10) S.bankParams[t][3][6] = parseInt(v[9], 10) | 0;
            /* NOTE FX K5 Len mode (v[10]) — per-lane mirror. */
            if (v.length >= 11) S.drumLaneLenMode[t][lane] = parseInt(v[10], 10) | 0;
        }
    }
    /* DRUM LANE bank (0): Res (K1=idx0), Eucl (K5=idx4), Dir (K7=idx6)
     * per-lane meta. */
    const tpsIdx = TPS_VALUES.indexOf(S.drumLaneTPS[t]);
    S.bankParams[t][0][0] = tpsIdx >= 0 ? tpsIdx : 1;
    S.bankParams[t][0][4] = S.drumLaneEuclidN[t][lane] | 0;
    {
        const _pd = dspGet('t' + t + '_l' + lane + '_playback_dir');
        const _pdv = parseInt(_pd, 10);
        const _pdvi = (isFinite(_pdv) && _pdv >= 0 && _pdv <= 3) ? _pdv : 0;
        S.drumLanePlaybackDir[t][lane] = _pdvi;
        S.bankParams[t][0][6] = _pdvi;
        const _par = dspGet('t' + t + '_l' + lane + '_playback_audio_reverse');
        const _parv = parseInt(_par, 10);
        S.drumLanePlaybackAudioReverse[t][lane] = (isFinite(_parv) && _parv === 1) ? 1 : 0;
    }
    /* Repeat Groove state for this lane */
    syncDrumRepeatState(t, lane);
    S.screenDirty = true;
}

/* A lane pad selected `lane`: its steps and bank params, on ONE round trip.
 * Read one by one it was eight (steps, length, loop start, tps, pfx snapshot,
 * direction, reverse, repeat state) — 23 ms of a blocked JS thread on every
 * press that changed lanes, measured on the device 2026-10-22. The sound never
 * waited (the engine plays pads itself); the lights, the screen and the next
 * input did. Inside a standing prefetch it reads through that one. */
export function syncSelectedDrumLane(t, lane) {
    if (digestActive()) { syncDrumLaneSteps(t, lane); refreshDrumLaneBankParams(t, lane); return; }
    const l = 't' + t + '_l' + lane;
    prefetchKeys([l + '_steps', l + '_length', l + '_loop_start', l + '_tps',
                  l + '_pfx_snapshot', l + '_playback_dir', l + '_playback_audio_reverse',
                  l + '_repeat_state']);
    try { syncDrumLaneSteps(t, lane); refreshDrumLaneBankParams(t, lane); }
    finally { releaseTrackDigests(); }
}

/* Full drum-track resync after a track switch: lane metadata (MIDI notes,
 * mute/solo), the active lane's step pattern, clip non-empty dots, and bank
 * params. The two track-switch entry points (Shift+pad, Shift+jog) must both
 * call this so a drum track that changed while inactive (e.g. a clip launched
 * from Session View) doesn't show stale steps/notes/dots. */
export function resyncDrumTrack(t) {
    syncDrumLanesMeta(t);
    syncDrumLaneSteps(t, S.activeDrumLane[t]);
    syncDrumClipContent(t);
    refreshDrumLaneBankParams(t, S.activeDrumLane[t]);
}

/* The keys refreshPerClipBankParams reads for track t — three per track. */
function perClipBankKeys(t) {
    if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        const l = 't' + t + '_l' + S.activeDrumLane[t];
        return [l + '_pfx_snapshot', l + '_playback_dir', l + '_playback_audio_reverse'];
    }
    return ['t' + t + '_c' + S.trackActiveClip[t] + '_pfx_snapshot',
            't' + t + '_clip_playback_dir', 't' + t + '_clip_playback_audio_reverse'];
}

/* Refresh the per-clip bank mirrors of every track in `tracks` on ONE round
 * trip (three reads per track otherwise, ~2.9 ms each). Inside a standing
 * prefetch it reads through that one instead. */
export function refreshPerClipBankParamsFor(tracks) {
    if (digestActive()) { for (const t of tracks) refreshPerClipBankParamsOne(t); return; }
    const keys = [];
    for (const t of tracks) keys.push(...perClipBankKeys(t));
    prefetchKeys(keys);
    try {
        for (const t of tracks) refreshPerClipBankParamsOne(t);
    } finally {
        releaseTrackDigests();
    }
}
export function refreshPerClipBankParams(t) { refreshPerClipBankParamsFor([t]); }

function refreshPerClipBankParamsOne(t) {
    if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        refreshDrumLaneBankParams(t, S.activeDrumLane[t]);
        return;
    }
    const ac   = S.trackActiveClip[t];
    const snap = dspGet('t' + t + '_c' + ac + '_pfx_snapshot');
    if (!snap) return;
    const v = snap.split(' ');
    if (v.length < 17) return;
    /* NOTE FX bank (1): K1=Oct K2=Ofs K3=Vel K4=Qnt K5=Len K6=Gate K7=blocked K8=Rnd
     * (DSP snapshot still emits v[] in original order oct/ofs/gate/vel/qnt + rnd at v[31].) */
    S.bankParams[t][1][0] = parseInt(v[0], 10) | 0;  /* K1 = Oct */
    S.bankParams[t][1][1] = parseInt(v[1], 10) | 0;  /* K2 = Ofs */
    S.bankParams[t][1][2] = parseInt(v[3], 10) | 0;  /* K3 = Vel */
    S.bankParams[t][1][3] = parseInt(v[4], 10) | 0;  /* K4 = Qnt */
    /* REMIX at v[44..46]: on, TYPE, setting (the active clip's) */
    /* ...the dials at v[48..53]: shuffle reverse roll break pitch rate */
    if (v.length >= 47) {
        const n = (i, d) => (v.length > i ? (parseInt(v[i], 10) | 0) : d);
        S.rmxSet[t] = [n(44, 0), n(45, 0), n(46, 0), n(47, 1), n(48, 100), n(49, 0), n(50, 0), n(51, 0), n(52, 0), n(53, 0), n(54, 100)];
    }
    /* K5 = Len mode at v[43] (appended after seq_arp_step_loop_len at v[42]) */
    S.bankParams[t][1][4] = v.length >= 44 ? (parseInt(v[43], 10) | 0) : 0;
    S.bankParams[t][1][5] = parseInt(v[2], 10) | 0;  /* K6 = Gate */
    /* K7 (idx 6) = blocked — leave at 0 */
    /* NOTE FX random + modes packed at v[31..33] (right after step_vel[0..7] = v[23..30]) */
    S.bankParams[t][1][7] = v.length >= 32 ? (parseInt(v[31], 10) | 0) : 0; /* K8 = Rnd */
    S.noteFXRandomMode[t]  = v.length >= 33 ? (parseInt(v[32], 10) | 0) : 2;
    S.midiDlyRandomMode[t] = v.length >= 34 ? (parseInt(v[33], 10) | 0) : 2;
    /* HARMZ bank (2): K0=oct K1=hrm1 K2=hrm2 K3=hrm3 (Unis retired in state v=33) */
    for (let k = 0; k < 4; k++) S.bankParams[t][2][k] = parseInt(v[5 + k], 10) | 0;
    /* MIDI DLY bank (3): K0=dly K1=lvl K2=rep K3=vfb K4=pfb K5=gfb K6=retrg K7=rnd
     * (delay_clock_fb moved to the K1 alt — read separately via tN_delay_clock_fb). */
    for (let k = 0; k < 8; k++) S.bankParams[t][3][k] = parseInt(v[9 + k], 10) | 0;
    /* SEQ ARP bank (4): K0=style K1=rate K2=oct K3=gate K4=steps K5=retrigger (length-aware) */
    if (v.length >= 23) {
        for (let k = 0; k < 6; k++) S.bankParams[t][4][k] = parseInt(v[17 + k], 10) | 0;
    }
    /* step_vel[0..7] when present (length-aware) */
    if (v.length >= 31) {
        for (let s = 0; s < 8; s++) S.seqArpStepVel[t][ac][s] = parseInt(v[23 + s], 10) | 0;
    }
    /* step_int[0..7] at v[34..41] (scale-degree offsets for Arp Steps interval mode) */
    if (v.length >= 42) {
        for (let s = 0; s < 8; s++) S.seqArpStepInt[t][ac][s] = parseInt(v[34 + s], 10) | 0;
    }
    /* step_loop_len at v[42] (1..8) */
    if (v.length >= 43) {
        const _ll = parseInt(v[42], 10) | 0;
        S.seqArpStepLoopLen[t][ac] = (_ll >= 1 && _ll <= 8) ? _ll : 8;
    }
    /* CLIP bank (0): Res (K1=idx0), Dir (K7=idx6) — both per-clip. */
    const tps    = S.clipTPS[t][ac] || 24;
    const tpsIdx = TPS_VALUES.indexOf(tps);
    S.bankParams[t][0][0] = tpsIdx >= 0 ? tpsIdx : 1;
    {
        const _pd = dspGet('t' + t + '_clip_playback_dir');
        const _pdv = parseInt(_pd, 10);
        const _pdvi = (isFinite(_pdv) && _pdv >= 0 && _pdv <= 3) ? _pdv : 0;
        S.clipPlaybackDir[t][ac] = _pdvi;
        S.bankParams[t][0][6] = _pdvi;
        const _par = dspGet('t' + t + '_clip_playback_audio_reverse');
        const _parv = parseInt(_par, 10);
        S.clipPlaybackAudioReverse[t][ac] = (isFinite(_parv) && _parv === 1) ? 1 : 0;
    }
    S.screenDirty = true;
}

/* Read TRACK ARP step_vel[8] from DSP for track t. Called on init and track switch. */
function readTarpStepVel(t) {
    const raw = dspGet('t' + t + '_tarp_sv');
    if (!raw) return;
    const v = raw.split(' ');
    for (let s = 0; s < 8; s++)
        S.tarpStepVel[t][s] = parseInt(v[s], 10) | 0;
    /* Also pull step_int[8] (Arp Steps interval mode). */
    const rawI = dspGet('t' + t + '_tarp_si');
    if (rawI) {
        const vi = rawI.split(' ');
        for (let s = 0; s < 8; s++)
            S.tarpStepInt[t][s] = parseInt(vi[s], 10) | 0;
    }
    /* Step pattern loop length (1..8). */
    const rawL = dspGet('t' + t + '_tarp_sll');
    if (rawL !== null && rawL !== undefined) {
        const _ll = parseInt(rawL, 10) | 0;
        S.tarpStepLoopLen[t] = (_ll >= 1 && _ll <= 8) ? _ll : 8;
    }
}

/* Read Rpt2 per-lane rate idx[32] from DSP for track t. Called after state
 * load so the rate-pad LED highlight matches the persisted DSP state.
 * (Rpt1's per-track last-rate lives only in DSP — JS has no mirror for it.) */
function readDrumRepeatRates(t) {
    const r2 = dspGet('t' + t + '_drum_r2rt');
    if (r2) {
        const v = r2.split(' ');
        for (let l = 0; l < 32 && l < v.length; l++)
            S.drumRepeat2RatePerLane[t][l] = parseInt(v[l], 10) | 0;
    }
}

/* Reset per-clip S.bankParams to defaults for track t (no DSP call needed —
 * DSP already reset them; this just keeps JS mirrors in sync). */
export function resetPerClipBankParamsToDefault(t) {
    for (let bi = 0; bi < PER_CLIP_BANKS.length; bi++) {
        const b = PER_CLIP_BANKS[bi];
        for (let k = 0; k < 8; k++) {
            const pm = BANKS[b].knobs[k];
            if (pm) S.bankParams[t][b][k] = pm.def;
        }
    }
    /* DSP self-resets pfx params to 0 on clip clear; defer non-zero JS defaults
     * onto the pendingDefaultSetParams queue so they land on a later tick and
     * don't coalesce with the clear set_param fired by the caller. */
    const _ac = S.trackActiveClip[t];
    S.pendingDefaultSetParams.push({
        key: 't' + t + '_c' + _ac + '_pfx_set',
        val: 'delay_level 127'
    });
    S.screenDirty = true;
}

/* Re-read ONLY the per-clip automation mirror (at_has)
 * for the melodic clips a local editop touched. Used by pollDSP's local-rev path
 * in place of the DSP FULL-digest self-resync: copy/cut/clear/row editops set
 * steps/length/tps/loop/nonEmpty in JS themselves, but cannot know the resulting
 * automation state (the DSP copies/wipes it) — so we read just that field here.
 * Bounded to S.localEditTouched (≤16 clips), one get_param each.
 * Runs from tick (pollDSP) where get_param is legal. */
function localAutomationResync() {
    const touched = S.localEditTouched;
    if (!touched || touched.length === 0) return;
    for (let i = 0; i < touched.length; i++) {
        const t = touched[i].t, c = touched[i].c;
        if (t < 0 || t >= NUM_TRACKS || c < 0 || c >= CLIP_SLOTS || c === NUM_CLIPS) continue;
        const _ath = host_module_get_param('t' + t + '_c' + c + '_at_has');
        S.clipAtHas[t][c] = (_ath !== null && parseInt(_ath, 10) === 1);
    }
    S.localEditTouched = [];
}

/* ------------------------------------------------------------------ */
/* pollDSP — the one legal get_param reader (runs from tick)           */
/* ------------------------------------------------------------------ */

/* Pull the DSP's serialized state across as many get_param reads as it takes.
 *
 * The DSP prepares one snapshot off the SPI thread (chunk 0 answers
 * STATE_PENDING until it is ready) and every chunk is served from it, so the
 * pieces are always one consistent version of the project even if an edit
 * lands mid-fetch. An empty chunk ends the run. The DSP also reports the
 * snapshot length, and a mismatch means the blob is INCOMPLETE — better to
 * write nothing and try again on the next poll than to write a prefix, which
 * is exactly the failure this replaced (a cut blob parses as a valid, smaller
 * project).
 *
 * Cost: one extra round-trip per 32 KB, on save only — a few milliseconds
 * occasionally, against a ceiling that silently ate projects. */
const STATE_CHUNK_BOUND = 128;
/* Chunk 0's answer while the DSP's worker thread is still preparing the blob
 * (SEQ8_STATE_PENDING): ask again next poll. Not a blob, and not "nothing to
 * save". A state document starts with '{'. */
const STATE_PENDING = '~pending';
function fetchStateChunked(uuid) {
    /* Naming the project makes the DSP refuse if it no longer holds the one
     * this blob would be written to: the check and the snapshot are one step. */
    const first = host_module_get_param('state_chunk_0@' + uuid);
    if (!first || !first.length) return '';        /* not dirty, or refused */
    if (first === STATE_PENDING) return STATE_PENDING;

    /* The snapshot length drives the loop, so a project that fits in one chunk
     * costs TWO round-trips rather than three — asking for a chunk past the end
     * just to see it come back empty is a wasted one.
     *
     * ⚠ That is not a micro-optimisation here: a round-trip measured 2852 us on
     * device (p50, `param.get`) against a ~10.6 ms tick, and js.tick p95 is
     * already 37 ms. Every avoidable round-trip is a third of a tick. */
    const want = parseInt(host_module_get_param('state_snap_len') || '0', 10);
    if (!want) return '';

    let out = first;
    /* Bounded: a project cannot legitimately need this many chunks, and an
     * unbounded loop would hang the tick if the DSP ever kept serving.
     * 32 x 32 KB = the DSP's 1 MB state_buf — the bound must cover it, or a
     * project the DSP serves whole arrives short and is never written. */
    for (let i = 1; out.length < want && i < STATE_CHUNK_BOUND; i++) {
        const part = host_module_get_param('state_chunk_' + i);
        if (!part || !part.length) break;
        out += part;
    }

    if (out.length !== want) {
        /* Write nothing rather than a prefix: a cut blob parses as a valid,
         * smaller project. The next poll retries. */
        console.log('[dbx] state fetch incomplete: got ' + out.length + ' of ' + want + ' — not writing');
        return '';
    }
    return out;
}

/* The poll's standing reads, fetched in ONE round-trip.
 *
 * A round-trip is an SPI frame (~2.9 ms) whatever it carries, and this poll
 * made nine of them every fourth tick before it read anything conditional —
 * measured on device (OTLP, 2026-09-02): 303 reads a second at idle, and the
 * poll tick at 57 ms against a ~10.6 ms period. One bulk read carries them
 * all. Every read below goes through pget(): a key in the prefetch answers
 * from it; any other key still makes its own round-trip, so nothing changes
 * meaning — a single read and a bulk read return the same string for the
 * same key (both "" for an empty value). */
const POLL_KEYS = ['bpm', 'rui_rev', 'clock_follow_on', 'clock_send_on', 'clock_follow_fallback',
                   'capture_pending', 'capture_info', 'state_snapshot', 'state_uuid',
                   'save_refused', 'state_dirty', 'song_ms'];

/* THE TICK'S ONE READ. Rebuilt every tick at the top of _tickImpl, before
 * anything reads: the keys the tick wants every tick (the metronome's beat
 * count while it is on, the active track's arp state for the LED blink), and
 * on a poll tick the poll's standing keys too. Measured before this existed
 * (probe, 2026-09-02): three single reads EVERY tick at idle on top of the
 * poll — the tick's whole budget spent on round-trips. Keys not in the map
 * still read on their own through dget(), so a caller cannot be wrong, only
 * slower. The map holds THIS tick's answers only. */
let _pre = new Map();
export function tickPrefetch() {
    const keys = [];
    /* The beat count only re-phases the record count-in blink (ui_tick); the
     * click itself is the DSP's. Outside a count-in the snapshot keeps
     * metroPrevBeat current, so an idle tick reads nothing for it. */
    if (S.metronomeOn > 0 && S.recordCountingIn) keys.push('metro_beat_count');
    const lt = S.activeTrack;
    /* The automation drain rides this read while it is needed. */
    const drain = automationWantsDrain();
    if (drain) keys.push('pa_pending', 'pa_store_full', 'pa_ring_dropped', 'pa_owner_conflict');
    if ((S.tickCount % POLL_INTERVAL) === 0) {
        for (const k of POLL_KEYS) keys.push(k);
        songPrefetchKeys(keys);
        keys.push('song_pos');
        /* The automation warnings (ui_tick, this same poll) ride it too. */
        if (!drain && automationWantsFlags()) for (const k of AUTOMATION_FLAG_KEYS) keys.push(k);
        /* ...and, with the per-tick drain closed, whether the engine has
         * staged a value after all (ui_automation: automationWantsRingCheck). */
        if (!drain && automationWantsRingCheck()) keys.push(AUTOMATION_RING_KEY);
        /* ...and where the engine has the sequencer's own automated bank
         * knobs, for the screen (it applies them itself). */
        if (automationWantsSeqVals()) keys.push(AUTOMATION_SEQ_KEY);
        /* The engine-reload watcher (ui_tick, every 100th tick — a poll tick). */
        if ((S.tickCount % 100) === 0) keys.push('instance_id');
        /* The pad-map reconcile (ui_tick) runs on the poll's cadence so it
         * rides this read rather than making a bulk read of its own. */
        keys.push('pad_dispatch_muted', chordPadsOn(lt) ? 'padmap_sig' : 'pad_note_map_0');
        if (S.activeBank === BANK_AUTOMATION) keys.push('t' + lt + '_c' + effectiveClip(lt) + '_at_has');
        /* A drum track's lane playhead is read every poll (pollDSP). */
        if (S.trackPadMode[lt] === PAD_MODE_DRUM) keys.push('t' + lt + '_l' + S.activeDrumLane[lt] + '_current_step');
        if (S.recordArmed && S.recordArmedTrack >= 0) keys.push('t' + S.recordArmedTrack + '_recording_pending_page');
    }
    /* Nothing wanted is the common tick: no read at all. */
    _pre = new Map();
    if (!keys.length) return;
    const vals = bulkDecode(host_module_get_params(bulkEncode(keys)));
    if (vals.length === keys.length) for (let i = 0; i < keys.length; i++) _pre.set(keys[i], vals[i]);
}
/* A read that answers from this tick's prefetch when it can. */
export function dget(k) { return _pre.has(k) ? _pre.get(k) : host_module_get_param(k); }
/* True if this tick's prefetch carried `k`. */
export function tickWants(k) { return _pre.has(k); }
/* Ticks of quiet before a save while stopped; ~1 s at the ~94 Hz tick. */
const SAVE_QUIET_MS = 1000;   /* one second of hardware quiet while stopped (spec §2) */
/* How long the save notices stay up: they report something you did not just
 * do, so they are a READ, not a glance. */
const SAVE_NOTICE_MS = 2500;
/* A state write that failed is retried this often, this many times, then
 * dropped (the next edit makes a fresh blob and a fresh attempt). */
const SAVE_RETRY_MS = 1000;
const SAVE_RETRY_MAX = 5;

/* The project is too big to save: the DSP refused chunk 0 on size
 * (save_refused). Said on screen for every refused ATTEMPT — and an attempt
 * is made only after new input, so it is said once per edit, not per poll. */
function noteSaveRefused(uuid) {
    const again = S.saveRefused && S.saveRefusedUuid === uuid;
    S.saveRefused = true;
    S.saveRefusedUuid = uuid;
    S.saveRefusedInputTick = S.lastInputTick;
    /* NOT SAVED (Josh's card, 2026-09-27): Quit and Suspend keep to the same
     * limits and refuse too, so nothing past the limit reaches the file. */
    /* Song mode says what to do about it there: the room went to its sections. */
    const _hint = S.songView ? 'REMOVE REGIONS' : 'REMOVE SOME CLIPS';
    showActionPopupFor(SAVE_NOTICE_MS, 'PROJECT TOO BIG', 'NOT SAVED', _hint);
    console.log('[dbx] PROJECT TOO BIG: save refused, over the ' +
                (host_module_get_param('save_why') === '1' ? 'key' : '4 MB') + ' state limit — not written' +
                (again ? ' (again)' : ''));
}

/* Write an assembled state blob. host_write_file is crash-atomic and returns
 * false when the write did not land (storage full, I/O error); the DSP has
 * already marked the state clean on serving the last chunk, so a dropped
 * failure would be a save nobody retries. Keep the blob and retry it. */
function writeStateBlob(uuid, path, blob) {
    host_ensure_dir(path.replace(/\/[^\/]+$/, ''));
    if (host_write_file(path, blob)) {
        if (S.pendingStateWrite) console.log('[dbx] state write recovered: ' + path);
        S.pendingStateWrite = null;
        if (S.saveRefused) {
            /* The save that was refused has now gone through — say so, but
             * only for the project that was refused. */
            if (S.saveRefusedUuid === uuid) showActionPopupFor(SAVE_NOTICE_MS, 'PROJECT SAVED');
            S.saveRefused = false;
            S.saveRefusedUuid = '';
        }
        return true;
    }
    if (!S.pendingStateWrite) {
        /* Once per failure episode; the retries below stay quiet. */
        showActionPopupFor(SAVE_NOTICE_MS, 'SAVE FAILED', 'CHECK STORAGE');
        console.log('[dbx] state write FAILED: ' + path + ' (' + blob.length + ' bytes) — will retry');
        S.pendingStateWrite = { uuid: uuid, path: path, blob: blob, tries: 1, at: S.clockMs };
    } else {
        S.pendingStateWrite = { uuid: uuid, path: path, blob: blob,
                                tries: S.pendingStateWrite.tries + 1, at: S.clockMs };
    }
    return false;
}

/* Whether the host's autosave is currently held for the transport (edge-tracked). */
let autosaveHeld = false;
export function autosaveHoldFollow(playing) {
    if (playing === autosaveHeld) return;
    autosaveHeld = playing;
    host_autosave_hold(playing);
}

export function pollDSP() {
    const pget = dget;                          /* this tick's prefetch, else a round-trip */
    songPollAll(pget, tickWants('song_ms'));    /* (ui_song songPollAll) */
    /* bpm mirror — MIDI handlers can't get_param (silently null there), so
     * anything transport-side that needs tempo reads S.bpmMirror instead
     * (audit js-input-3: count-in cadence fell back to 120 BPM). */
    const _bv = parseFloat(pget('bpm'));
    if (_bv > 0 && isFinite(_bv)) S.bpmMirror = _bv;
    /* Framework co-run closes (the shim's Back handler) are reconciled by
     * the HOST from SHM and reported through onServiceReturn — one return
     * path (the old classic-path reconcile here would double-clean and
     * host_close_service a service the host already popped). */
    /* `coRunOverlayScreen` was set here — which host screen Note/Session opened
     * as an overlay in Move co-run (the fx_picker). Deleted in P8a 1d: Menu is
     * the co-run EXIT now, and the FX buses it used to reach live in their
     * track's sound mode, which is where that exit returns you. */
    /* Remote-UI edit sync: the browser piano-roll edits notes[]/clips directly in
     * the DSP (they play immediately) but the on-device JS keeps its own clip
     * grid + step mirror, which would otherwise only refresh on a local action.
     * The DSP bumps rui_rev on every remote content edit (not on selection); when
     * it changes, re-read the changed clips from DSP so new clips + notes appear
     * on-device. Throttled to the pollDSP cadence; zero cost while idle.
     *
     * TARGETED re-sync: on a rev change, read rui_dirty (a read-and-clear digest
     * of WHICH clips changed) and re-read only those via syncClipsTargeted — a
     * single-clip edit costs ~5 get_params instead of the full ~1,540 of
     * syncClipsFromDsp (one per SPI frame ≈ 4.3 s frozen tick). "FULL"/null/
     * unparseable (overflow, mixed drum+melodic, or a poll/edit race) falls back
     * to a full sync inside syncClipsTargeted. */
    {
        const _rr = pget('rui_rev');
        if (_rr !== null && _rr !== undefined) {
            const _rev = parseInt(_rr, 10) | 0;
            if (S.lastRemoteRev === undefined) {
                S.lastRemoteRev = _rev;
            } else if (_rev !== S.lastRemoteRev) {
                S.lastRemoteRev = _rev;
                if (S.tickCount <= S.localRevSuppressUntil) {
                    /* OUR OWN edit (a _local editop just drained). The device
                     * already applied it to its mirrors; the DSP FULL-digest path
                     * would otherwise cost a ~4.3s syncClipsFromDsp for row-scope
                     * ops. Consume+discard rui_dirty (read-and-clear, so a later
                     * genuine remote poll starts clean) and re-read ONLY the
                     * automation fields the editop couldn't fill in JS, for just
                     * the clips we touched. Steps/length/tps stay as the editop
                     * set them (more correct than a re-read — preserves tie steps). */
                    pget('rui_dirty');
                    localAutomationResync();
                } else {
                    syncClipsTargeted(pget('rui_dirty'));
                }
                S.screenDirty = true;
            }
        }
    }
    /* Keep the AUTOMATION-bank AT indicator live (it appears as you record). */
    if (S.activeBank === BANK_AUTOMATION) {
        const _at = S.activeTrack, _ac = effectiveClip(_at);
        const _ah = pget('t' + _at + '_c' + _ac + '_at_has');
        if (_ah !== null) S.clipAtHas[_at][_ac] = (parseInt(_ah, 10) === 1);
    }
    /* Clock-follow: keep the UI's view of follow mode + Move's transport live so
     * BPM shows EXT and Tap Tempo is gated. Cheap single get_param per poll. */
    {
        const _cs = pget('clock_follow_on');
        if (_cs !== null) S.clockFollowOn = (_cs === '1');
        /* Clock Out: stored preference; sync UI from DSP (reflects saved _cs on
         * state load). Emission itself is gated DSP-side on free-running. */
        const _co = pget('clock_send_on');
        if (_co !== null) S.clockSendOn = (_co === '1');
        /* Clock-Follow start fell back to the solo clock (Move never started after
         * the Link-sync wait) — DSP raises a one-shot; warn the user briefly. */
        if (pget('clock_follow_fallback') === '1')
            showActionPopup('CLOCK FOLLOW', "Move didn't start", 'Last-known tempo');
    }
    /* Retrospective capture: mirror the buffered-input count (lights the
     * Capture LED via the tick LED pass; gates tap = capture-vs-bake). */
    {
        const _cp = pget('capture_pending');
        if (_cp !== null) {
            /* "<notes> <param sweeps> <pa commit seq>" — the last two are plan
             * 6e, carried on this key because it is already polled every tick
             * and a key of its own would cost another SPI frame. */
            const _cpp = _cp.split(' ');
            const _n   = parseInt(_cpp[0], 10) | 0;
            const _pn  = parseInt(_cpp[1], 10) | 0;
            if ((_n > 0) !== (S.capturePending > 0)) S.screenDirty = true;
            if ((_pn > 0) !== (S.paCapturePending > 0)) S.screenDirty = true;
            S.capturePending   = _n;
            S.paCapturePending = _pn;
            /* The commit edge for the automation half. It has no chooser and
             * no tempo to report, so it is a plain toast — and it fires on the
             * DSP's own sequence rather than on the tap, so the toast means
             * "the lanes exist", not "the key was sent". */
            const _pseq = parseInt(_cpp[2], 10) | 0;
            if (S.paCaptureSeq < 0) S.paCaptureSeq = _pseq;
            else if (_pseq !== S.paCaptureSeq) {
                S.paCaptureSeq = _pseq;
                /* ⚠ THE LIST TOO, on THIS edge (Josh, device, 2026-09-13: a
                 * captured SnapMorph lane "plays back but doesn't show on the
                 * automation bank" — intermittently). The tap marks presence
                 * stale when it QUEUES the commit; that refresh can read
                 * pa_list before the commit has crossed, see no new lane, and
                 * nothing marks it stale again. The DSP's own sequence is the
                 * one signal that says the lanes EXIST — so it re-marks the
                 * list, exactly as it fires the toast. */
                automationNoteListChangedElsewhere();
                /* ⚠ One tap can commit BOTH halves, and both would toast — the
                 * note half's own toast lands later and would simply erase
                 * this one, so the user would never learn the sweeps landed.
                 * When a note commit is in flight, hand it the news instead. */
                if (S.captureCommitAwait > 0) S.paCaptureJustCommitted = true;
                else showActionPopup('CAPTURED', 'Knob moves', 'Added to automation');
            }
        }
        /* "Armed" = a Capture tap would commit buffered input. Every state now
         * does something (playing = overdub; stopped-empty = tempo; stopped +
         * content = warp), so the LED blinks whenever input is buffered —
         * captured knob sweeps included (plan 6e). */
        S.captureArmed = S.capturePending > 0 || S.paCapturePending > 0;
        /* Watch capture_info for a commit + mirror the selector state. Format:
         * "seq stopped len select_active select_idx count warp v0 v1 ...". */
        const _ci = pget('capture_info');
        if (_ci) {
            const _p    = _ci.split(' ');
            const _seq  = parseInt(_p[0], 10) | 0;
            const _len  = _p[2];
            const _sel  = _p[3] === '1';
            const _sidx = parseInt(_p[4], 10) | 0;
            const _cnt  = parseInt(_p[5], 10) | 0;
            const _warp = _p[6] === '1';
            const _vals = [];
            for (let k = 0; k < _cnt && (7 + k) < _p.length; k++)
                _vals.push(parseFloat(_p[7 + k]));
            /* The cancel's answer (" | cseq ckind"): 1 taken back, 2 kept (edited
             * since), 0 nothing to take back (Stop had already kept it) */
            const _bar = _p.indexOf('|');
            if (_bar >= 0) {
                const _cseq = parseInt(_p[_bar + 1], 10) | 0, _ckind = parseInt(_p[_bar + 2], 10) | 0;
                const _w = S.captureCancelWait;
                if (_w && _cseq !== _w.from) {
                    S.captureCancelWait = null;
                    if (_ckind === 1) {
                        if (_w.own) { S.undoAvailable = false; S.redoAvailable = false; }
                        S.pendingUndoSync = 5;      /* re-read the clip the engine put back */
                        showActionPopup('CAPTURE', 'Cancelled');
                    } else if (_ckind === 2) showActionPopup('CAPTURE', 'Kept', 'Edited since');
                    else showActionPopup('CAPTURE', 'Kept');
                    S.screenDirty = true;
                } else if (_w && --_w.ticks <= 0) S.captureCancelWait = null;
                if (!S.captureCancelWait) S.captureCancelSeq = _cseq;
            }
            /* Commit edge: seq bumped since we last handled it. */
            if (S.captureCommitAwait > 0 && _seq > 0 && _seq !== S.captureInfoSeq) {
                S.captureInfoSeq     = _seq;
                S.captureCommitAwait = 0;
                /* The commit took the clip's undo snapshot itself: Undo must know
                 * (a knob-only capture books its own checkpoint, ui_automation). */
                noteUndoUnit(); S.undoSeqArpSnapshot = null;
                S.captureUndoSeq = S.undoUnitSeq;
                if (_sel) {
                    /* Open the on-device chooser (wheel to audition, click to keep):
                     * tempo (BPM) in an empty session, warp (bars) otherwise. */
                    S.tempoSelectActive = true;
                    S.tempoSelectWarp   = _warp;
                    S.tempoSelectIdx    = _sidx;
                    S.tempoSelectBpms   = _vals;
                    S.tempoSelectTrack  = S.activeTrack;
                    S.tempoSelectClip   = S.trackActiveClip[S.activeTrack];
                    S.screenDirty = true;
                } else if (_p[1] === '1') {
                    showActionPopup('CAPTURED',
                                    _warp ? ((_vals[_sidx] | 0) + ' bars')
                                          : (Math.round(_vals[_sidx] || 0) + ' BPM'),
                                    _len + ' steps');
                } else {
                    /* The same tap may have committed knob sweeps (plan 6e);
                     * say so here rather than letting this toast bury theirs. */
                    showActionPopup('CAPTURED', 'Added to clip',
                                    S.paCaptureJustCommitted ? '+ knob moves' : undefined);
                    S.paCaptureJustCommitted = false;
                }
            } else if (S.captureCommitAwait > 0) {
                S.captureCommitAwait--;
            } else S.captureInfoSeq = _seq;   /* no commit awaited: adopt the engine's count, so a
                                               * stale one (S rebuilt under a live engine) is never
                                               * read as a commit edge later (review, 2026-12-17) */
            /* Keep the live selector view in sync; close it if the DSP did
             * (e.g. transport stopped out from under it). */
            if (S.tempoSelectActive) {
                if (!_sel) {
                    S.tempoSelectActive = false;
                    S.screenDirty = true;
                } else {
                    S.tempoSelectWarp = _warp;
                    S.tempoSelectIdx  = _sidx;
                    if (_vals.length) S.tempoSelectBpms = _vals;
                    /* Track the committed (now-active) clip — for a pick-
                     * destination warp it isn't the clip that was focused. */
                    S.tempoSelectClip = S.trackActiveClip[S.tempoSelectTrack];
                }
            }
        }
    }
    const snap = pget('state_snapshot');
    if (!snap) return;
    const v = snap.split(' ');
    if (v.length < 53) return;
    songSnapClips(v);                           /* (the song's hidden rows, stopped: ui_song songSyncHidden) */
    const _wasPlaying = S.playing;
    S.playing = (v[0] === '1');
    /* The host's mid-session slot autosave holds while the transport runs —
     * the same law as the project save (spec §2): a save is a serialization
     * on the SPI thread, and playback is when that thread is the constraint.
     * Edge only: the host keeps the flag, and a call a tick is a wasted tick. */
    autosaveHoldFollow(S.playing);
    /* Transport STOP saves the project at once (Josh, 2026-09-24: "on transport
     * stop"). The stopped-and-quiet save below would get there a second later —
     * or never, while the user keeps editing — so the stop edge takes the one
     * save the 09-02 ruling leaves open: the transport is no longer running. The
     * DSP still serializes only if something changed. */
    if (_wasPlaying && !S.playing) S.saveNowOnce = true;
    /* A real stop ends an arrow's pause of Seq Follow. Every stop path (Play,
     * Delete+Play, an external clock, import's own stop) shows up here and only
     * here; a restart (Shift+Play, Loop+Play) never stops, so it keeps the pause. */
    if (_wasPlaying && !S.playing) S.followPaused = false;
    /* Stop ends the looper (DSP ext_transport_stop → looper_stop, ruled
     * 2026-11-21), so its pads must not stay lit over an idle loop: drop the
     * loop lengths it was holding. The perf view, its mods and Latch mode stay
     * as they are — only the running loop is gone. */
    if (_wasPlaying && !S.playing && (S.perfStack.length > 0 || S.perfStickyLengths.size > 0)) {
        S.perfStack         = [];
        S.perfStickyLengths = new Set();   /* B4-ui: the stop ended the loop */
        S.perfHoldPadHeld   = false;
        invalidateLEDCache();
    }
    for (let t = 0; t < NUM_TRACKS; t++) {
        const newStep = parseInt(v[1 + t], 10) | 0;
        S.trackCurrentStep[t] = newStep;
        if (S.playing) {
            const newClip = parseInt(v[9 + t], 10) | 0;
            S.trackActiveClip[t] = newClip;
            if (newClip !== S.lastDspActiveClip[t]) {
                S.lastDspActiveClip[t] = newClip;
                refreshPerClipBankParams(t);
                if (S.trackPadMode[t] === PAD_MODE_DRUM) {
                    /* Batched lane meta (1 get_param, covers has-notes dots for
                     * all lanes). The 256-step pattern read is only needed to
                     * draw the ACTIVE track's lane, so skip it for the others —
                     * on a scene switch this avoids ~5 RT-thread get_params per
                     * off-screen track. */
                    syncDrumLanesMeta(t);
                    if (t === S.activeTrack)
                        syncDrumLaneSteps(t, S.activeDrumLane[t]);
                }
            }
        }
        const _newQ = parseInt(v[17 + t], 10) | 0;
        if (_newQ !== S.trackQueuedClip[t]) S.screenDirty = true;
        S.trackQueuedClip[t]  = _newQ;
    }
    const countInDspActive = (v[25] === '1');
    for (let t = 0; t < NUM_TRACKS; t++) {
        const _newPlaying  = (v[26 + t] === '1');
        const _newWR       = (v[34 + t] === '1');
        if (_newPlaying !== S.trackClipPlaying[t] || _newWR !== S.trackWillRelaunch[t]) {
            S.screenDirty = true;
        }
        S.trackClipPlaying[t]     = _newPlaying;
        S.trackWillRelaunch[t]    = _newWR;
        S.trackPendingPageStop[t] = (v[42 + t] === '1');
    }
    const _fe = (v[50] === '1');
    /* The overview's paused Seq Follow glyph blinks on this flash. */
    if (_fe !== S.flashEighth && S.followPaused) S.screenDirty = true;
    S.flashEighth    = _fe;
    S.flashSixteenth = (v[51] === '1');
    if (!S.recordCountingIn) S.metroPrevBeat = parseInt(v[52], 10) | 0;
    if (v.length >= 54) S.masterPos      = (parseInt(v[53], 10) | 0) >>> 0;
    if (v.length >= 55) S.dspLooperState  = parseInt(v[54], 10) | 0;
    const _prevMergeState = S.dspMergeState;
    if (v.length >= 56) S.dspMergeState   = parseInt(v[55], 10) | 0;
    /* DSP's authoritative solo-track (0xFF/255 = scene mode). Read it rather
     * than trusting the JS mirror to survive — the single-track flow places
     * DSP-side on merge_stop, so this mostly backs the transport-stop edge. */
    const _dspSolo = (v.length >= 57) ? (parseInt(v[56], 10) | 0) : 255;
    /* [57..64] the AUTOMATION bank's selected lane's position, per track. */
    for (let t = 0; t < NUM_TRACKS; t++)
        S.autoLanePos[t] = v.length >= 58 + t ? (parseInt(v[57 + t], 10) | 0) : -1;
    /* [65..68] scene resample: the engine's state, frames captured, take
     * frames, why it records in real time (RS_RT_*). */
    if (v.length >= 68) {
        S.resampleState  = parseInt(v[65], 10) | 0;
        S.resampleDone   = parseInt(v[66], 10) >>> 0;
        S.resampleFrames = parseInt(v[67], 10) >>> 0;
        S.resampleRtWhy  = v.length >= 69 ? (parseInt(v[68], 10) | 0) : 0;
    }
    /* [69] how many things the browser has asked this UI to do (ui_remote_ask). */
    S.remoteAsks = v.length >= 70 ? parseInt(v[69], 10) : -1;
    const _soloTrack = _dspSolo !== 255 ? _dspSolo
                     : (S.mergeSingleTrack >= 0 ? S.mergeSingleTrack : -1);
    /* Arm confirmation: no longer fails on "no empty slot" — placement is
     * deferred until the user picks a row, so arm always succeeds. */
    if (S.pendingMergeArm) S.pendingMergeArm = false;
    /* Capture-done transition: DSP went into CAPTURED (4). Single-clip (Track
     * View) merge → pick-a-destination mode: switch to Session View and blink
     * the merge track's empty clips so the user taps where to save it. Scene
     * merge → the all-tracks placement dialog (pick a row). */
    if (_prevMergeState !== 4 && S.dspMergeState === 4) {
        /* Ending a merge always stops playback. Solo already stopped DSP-side on
         * merge_stop; this catches the scene path (finalizes at a page boundary)
         * and is a no-op when the transport is already stopped. */
        /* ...unless an Audio track's take is still getting its last frames:
         * the engine stops once they are in (seq8_merge_audio.c). */
        if (S.playing && !(S.mergeStems.length && mergeStemsWriting()))
            S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' });
        if (_soloTrack >= 0) {
            S.mergeSoloPlacement = _soloTrack;
            if (!S.sessionView) {
                /* Minimal view switch (importing _switchViewCleanup would cross
                 * an existing module cycle). Clear the Track-View step-hold
                 * state that shouldn't leak into Session View. */
                S.sessionView     = true;
                S.heldStep        = -1; S.heldStepBtn = -1; S.stepReveal = false;
                S.heldStepNotes   = []; S.stepWasEmpty = false;
                S.stepWasHeld     = false;
                invalidateLEDCache();
            }
        } else {
            S.pendingMergePlacement = true;
        }
        S.screenDirty = true;
    }
    /* Placement complete: DSP transitioned CAPTURED→IDLE (merge_place_row
     * fired and committed clips). Re-read ALL clips from DSP — any of the 8
     * tracks may have just received fresh notes at the placement row. The
     * full re-read also rebuilds clipSteps/clipNonEmpty mirrors so the
     * Session-View overview lights the newly-populated clip pads. */
    if (_prevMergeState !== 0 && S.dspMergeState === 0) {
        /* A live print's merge (ui_print): the take is the print's to write
         * and report (printTick: BAKED, or why not), and a cancelled one
         * wrote nothing — never a merge's MAX LENGTH card or its re-read of
         * every clip. */
        const _print = S.mergeIsPrint;
        /* Merge state lives on the Rec LED now (Shift+Rec); drop it back to
         * the record-arm state immediately (tick pass would catch up anyway). */
        setButtonLED(MoveRec, S.recordArmed ? Red : LED_OFF);
        /* Solo (single-track) merge places DSP-side on merge_stop, so JS sees
         * CAPTURING/STOPPING → IDLE directly; the mirror is the reliable tell
         * at this point (DSP already reset its solo field to 255). */
        const _wasSolo    = S.mergeSingleTrack >= 0 || S.mergeSoloPlacement >= 0;
        /* Did clips actually change? Only a real destination pick (mergePlacing)
         * or a max-length auto-finalize writes notes. A CANCEL — Rec during the
         * count-in (ARMED→IDLE) or Back at the placement prompt (CAPTURED→IDLE via
         * merge_cancel) — writes nothing, so skip the ~1,540-get_param full
         * re-read that otherwise froze the UI for seconds on cancel. */
        const _wrote      = !_print && (S.mergePlacing || _prevMergeState === 2);
        /* An Audio track's take: loaded into the picked clip, or removed
         * (ui_resample), and that says what happened to it. */
        const _audio      = S.mergeStems.length > 0;
        mergeStemsSettle();
        S.mergeSingleTrack   = -1;
        S.mergeSoloPlacement = -1;
        S.mergePlacing       = false;   /* clear the "Placing…" indicator */
        if (_wrote) {
            /* A track whose POST module was in what the merge recorded: the
             * clip now holds the module's output, so the module is bypassed
             * (kept, not removed), as a print does — or the clip would play
             * through it twice. */
            const _pm = dspGetInt('merge_post_mask') | 0;
            let _byp = 0;
            for (let _t = 0; _t < 8; _t++) {
                if (!(_pm & (1 << _t))) continue;
                engineSet(slotIndex(_t), 'midi_fx1', 'bypassed', '1');
                _byp++;
            }
            if (_byp) engineSaveState();
            if (_prevMergeState === 2)  showActionPopup('MAX LENGTH', 'REACHED');
            else if (_byp)              showActionPopup('LIVE MERGE', 'MIDI FX bypassed');
            else if (_wasSolo && !_audio) showActionPopup('LIVE MERGE', 'Printed to clip');
            syncClipsFromDsp();
        }
        S.screenDirty = true;
    }

    /* The print is over (or never got its merge going) and the merge is idle:
     * a merge from here on is a merge. */
    if (S.mergeIsPrint && S.dspMergeState === 0 && !printActive()) S.mergeIsPrint = false;

    /* Deferred bank refresh after bake */
    if (S.pendingBankRefresh >= 0) {
        refreshPerClipBankParams(S.pendingBankRefresh);
        S.pendingBankRefresh = -1;
        S.screenDirty = true;
    }

    /* Drum playhead: poll active lane's current step for active drum track */
    if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
        const _dl = S.activeDrumLane[S.activeTrack];
        const _dcRaw = pget('t' + S.activeTrack + '_l' + _dl + '_current_step');
        if (_dcRaw !== null) {
            const _newDcs = parseInt(_dcRaw, 10) | 0;
            if (_newDcs !== S.drumCurrentStep[S.activeTrack]) {
                S.drumCurrentStep[S.activeTrack] = _newDcs;
                S.screenDirty = true;
            }
        }
        /* Drum SeqFollow: auto-page to follow playhead */
        if (S.playing && S.trackClipPlaying[S.activeTrack] && followActive()) {
            const _dcs = S.drumCurrentStep[S.activeTrack];
            if (_dcs >= 0) {
                const _newPage = Math.floor(_dcs / 16);
                if (_newPage !== S.drumStepPage[S.activeTrack]) {
                    S.drumStepPage[S.activeTrack] = _newPage;
                    S.screenDirty = true;
                }
            }
        }
        /* M blink: keep screen dirty while any lane is muted so blink animates */
        if (S.drumLaneMute[S.activeTrack]) S.screenDirty = true;
        /* Drum pad flash + S.seqActiveNotes: poll which lanes are hitting (single bitmask call) */
        if (S.playing && S.trackClipPlaying[S.activeTrack]) {
            const _maskRaw = pget('t' + S.activeTrack + '_drum_active_lanes');
            if (_maskRaw !== null) {
                const _mask = parseInt(_maskRaw, 10) | 0;
                S.seqActiveNotes.clear(); /* refresh per poll; stale entries block external recording */
                for (let _fl = 0; _fl < DRUM_LANES; _fl++) {
                    if (_mask & (1 << _fl)) {
                        S.drumLaneFlashTick[S.activeTrack][_fl] = S.tickCount;
                        S.seqActiveNotes.add(S.drumLaneNote[S.activeTrack][_fl]);
                        S.screenDirty = true;
                    }
                }
            }
        }
    } else {
        /* TARP held-buffer mirror: poll DSP buffer for active melodic track when
         * latch + style are both on so source pads light up. Cleared when either
         * is off (style=0 silences the engine — pad lighting follows suit). Drives
         * only pad LEDs (updateTrackLEDs reads .has() each tick) — no OLED
         * dependency so no screenDirty needed here. */
        const _tat = S.activeTrack;
        const _tLatch = (S.bankParams[_tat][5][7] | 0) !== 0 &&
                        (S.bankParams[_tat][5][0] | 0) !== 0;
        if (_tLatch) {
            const _hRaw = pget('t' + _tat + '_tarp_held');
            const _set = S.tarpHeldNotes[_tat];
            _set.clear();
            if (_hRaw) {
                const _parts = _hRaw.split(' ');
                for (let _i = 0; _i < _parts.length; _i++) {
                    const _p = parseInt(_parts[_i], 10);
                    if (_p >= 0 && _p <= 127) _set.add(_p);
                }
            }
        } else if (S.tarpHeldNotes[_tat].size > 0) {
            S.tarpHeldNotes[_tat].clear();
        }
    }

    /* SeqFollow: auto-page S.activeTrack to follow playhead */
    if (S.playing) {
        const _sft = S.activeTrack;
        if (followActive() && S.trackClipPlaying[_sft]) {
            var newPage;
            var _cs = S.trackCurrentStep[_sft];
            if (_cs >= 0) newPage = Math.floor(_cs / 16);
            if (newPage !== undefined && newPage !== S.trackCurrentPage[_sft]) {
                S.trackCurrentPage[_sft] = newPage;
                S.screenDirty = true;
            }
        }
    }

    /* Record-arm pending page boundary: DSP defers recording=1 to next bar.
     * Clear S.recordPendingPage once DSP has fired (recording_pending_page=0). */
    if (S.recordPendingPage && S.recordArmedTrack >= 0) {
        const _rpp = pget('t' + S.recordArmedTrack + '_recording_pending_page');
        if (_rpp === '0') S.recordPendingPage = false;
    }

    /* Count-in end: DSP fired transport+recording (playing), or the count-in was
     * cancelled (e.g. Rec pressed during a merge count-in → stays stopped). Sync
     * JS state on the edge. mergeCountingIn clears either way so its LED flash
     * can't linger after a cancel. */
    if (S.countInDspPrev && !countInDspActive) {
        if (S.playing) {
            S.recordCountingIn    = false;
            S.countInStartMs    = -1;
            S.countInQuarterMs = 0;
        }
        S.mergeCountingIn = false;
    }
    S.countInDspPrev = countInDspActive;

    /* Transport transitions */
    if (!S.playingPrev && S.playing) {
        S.transportStartMs = S.clockMs;
        /* Focused-clip-by-default on transport start: only the clip the user
         * is currently *viewing* in Track View auto-launches. Session View
         * launches whatever is already queued — explicit launch by the user.
         * The "focused" concept is single-clip: the one open for editing on
         * the active track in Track View; other tracks aren't focused and
         * shouldn't auto-launch (otherwise Session-View Delete+Play to
         * deactivate everything would be undone by the next transport start). */
        if (!S.sessionView) {
            const _at = S.activeTrack;
            if (!S.trackClipPlaying[_at]
                    && !S.trackWillRelaunch[_at]
                    && S.trackQueuedClip[_at] === -1
                    && _focusedClipIsEmpty(_at)) {
                const _tac = S.trackActiveClip[_at];
                S.pendingDefaultSetParams.push({ key: 't' + _at + '_launch_keep', val: String(_tac) });
                S.trackQueuedClip[_at] = _tac;
            }
        }
        /* Auto-launch focused clip if record is armed and clip is inactive */
        if (S.recordArmed) {
            const _rT  = S.recordArmedTrack >= 0 ? S.recordArmedTrack : S.activeTrack;
            const _rAc = S.trackActiveClip[_rT];
            if (S.clipNonEmpty[_rT][_rAc] &&
                    !S.trackClipPlaying[_rT] &&
                    !S.trackWillRelaunch[_rT] &&
                    S.trackQueuedClip[_rT] !== _rAc) {
                host_module_set_param('t' + _rT + '_launch_keep', String(_rAc));
                S.trackQueuedClip[_rT] = _rAc;
            }
            /* Adaptive mode for count-in path: enter if clip was empty with no manual length
             * (not an Audio track's input take: the engine sizes it, ui_audio_rec) */
            if (!S.clipAdaptiveMode[_rT][_rAc] && !S.auRec && !S.songClipEd) {   /* (a region's clip never grows past it) */
                const _isDrumAdapt = S.trackPadMode[_rT] === PAD_MODE_DRUM;
                if (_isDrumAdapt ? (!S.drumClipNonEmpty[_rT][_rAc] && !S.drumLaneLengthManuallySet[_rT])
                                 : (!S.clipNonEmpty[_rT][_rAc] && !S.clipLengthManuallySet[_rT][_rAc]))
                    S.clipAdaptiveMode[_rT][_rAc] = true;
            }
        }
    }
    if (S.playingPrev  && !S.playing) {
        disarmRecord();
        /* Transport stop unlatches TARP + Rpt1 + Rpt2 on every track so
         * latched chords/lanes don't drone with transport dead. Shared
         * helper queues the per-track set_params one-per-tick via
         * pendingDefaultSetParams to avoid same-buffer coalescing. */
        unlatchAllTracks();
    }
    S.playingPrev = S.playing;

    /* Refresh step LEDs while recording or holding a step (nudge may move note across boundary) */
    if ((S.recordArmed && S.playing) || S.heldStep >= 0) {
        const rt = S.activeTrack;
        const rac = effectiveClip(rt);
        const bulk = pget('t' + rt + '_c' + rac + '_steps');
        if (bulk && bulk.length >= NUM_STEPS) {
            for (let rs = 0; rs < NUM_STEPS; rs++)
                S.clipSteps[rt][rac][rs] = bulk[rs] === '1' ? 1 : (bulk[rs] === '2' ? 2 : 0);
            S.clipNonEmpty[rt][rac] = clipHasContent(rt, rac);
            S.screenDirty = true;
        }
    }

    /* Track sequencer notes for active track pad highlighting */
    const t  = S.activeTrack;
    const ac = S.trackActiveClip[t];
    const cs = S.trackCurrentStep[t];
    if (!S.playing) {
        S.seqActiveNotes.clear();
        S.seqLastStep = -1;
        S.seqLastClip = -1;
        S.seqNoteOnClipTick = -1;
        S.seqNoteGateTicks  = 0;
    } else if (cs !== S.seqLastStep || ac !== S.seqLastClip) {
        const newHasNote = cs >= 0 && S.clipSteps[t][ac][cs] === 1;
        /* Check whether the previous note's gate is still sounding before clearing */
        let prevStillSounding = false;
        if (!newHasNote && S.seqActiveNotes.size > 0 &&
                S.seqNoteOnClipTick >= 0 && S.seqNoteGateTicks > 0 && ac === S.seqLastClip) {
            const ctChk = pget('t' + t + '_current_clip_tick');
            if (ctChk !== null && ctChk !== undefined) {
                const ctv      = parseInt(ctChk, 10) | 0;
                const clipTks  = S.clipLength[t][ac] * (S.clipTPS[t][ac] || 24);
                const elapsed  = ctv >= S.seqNoteOnClipTick
                    ? ctv - S.seqNoteOnClipTick
                    : clipTks - S.seqNoteOnClipTick + ctv;
                prevStillSounding = elapsed < S.seqNoteGateTicks;
            }
        }
        S.seqLastStep = cs;
        S.seqLastClip = ac;
        if (newHasNote) {
            /* New step has a note — show it, replacing any sustaining previous note */
            S.seqActiveNotes.clear();
            S.seqNoteOnClipTick = -1;
            S.seqNoteGateTicks  = 0;
            const raw = pget('t' + t + '_c' + ac + '_step_' + cs + '_notes');
            if (raw && raw.trim().length > 0) {
                raw.trim().split(' ').forEach(function(sn) {
                    const pitch = parseInt(sn, 10);
                    if (pitch >= 0 && pitch <= 127) S.seqActiveNotes.add(pitch);
                });
            }
            const ctStr = pget('t' + t + '_current_clip_tick');
            const gStr  = pget('t' + t + '_c' + ac + '_step_' + cs + '_gate');
            if (ctStr !== null && ctStr !== undefined) S.seqNoteOnClipTick = parseInt(ctStr, 10) | 0;
            if (gStr  !== null && gStr  !== undefined) S.seqNoteGateTicks  = parseInt(gStr,  10) | 0;
        } else if (!prevStillSounding) {
            /* New step empty, previous note expired — clear */
            S.seqActiveNotes.clear();
            S.seqNoteOnClipTick = -1;
            S.seqNoteGateTicks  = 0;
        }
        /* else: prevStillSounding — keep old notes + gate tracking across empty step */
    } else if (S.seqActiveNotes.size > 0 && S.seqNoteOnClipTick >= 0 && S.seqNoteGateTicks > 0) {
        const ctStr = pget('t' + t + '_current_clip_tick');
        if (ctStr !== null && ctStr !== undefined) {
            const ct = parseInt(ctStr, 10) | 0;
            const clipTicks = S.clipLength[t][ac] * (S.clipTPS[t][ac] || 24);
            const elapsed = ct >= S.seqNoteOnClipTick
                ? ct - S.seqNoteOnClipTick
                : clipTicks - S.seqNoteOnClipTick + ct;
            if (elapsed >= S.seqNoteGateTicks) {
                S.seqActiveNotes.clear();
                S.seqNoteOnClipTick = -1;
                S.seqNoteGateTicks  = 0;
            }
        }
    }

    /* Deferred DSP state save: pull the state in CHUNKS (the DSP serializes
     * once, on chunk 0, only when dirty) and write the assembled blob.
     * NEVER while awaiting a selection — the DSP holds defaults, so this would
     * write an empty state over the boot project's file and destroy it. The DSP
     * also refuses to serve chunk 0 in that condition; both belts stay.
     *
     * ⚠ Chunked because a single get_param crosses the shadow parameter
     * transport, whose value buffer is 128 KB since the #444 port (64 KB when
     * this was written), and a full project of notes alone
     * approaches that before automation is counted. The old single-shot fetch
     * silently TRUNCATED there and this function wrote the cut blob straight to
     * disk, where it reloaded as a quietly smaller project.
     *
     * ⚠ The DESTINATION comes from the DSP, not from S.currentSetUuid.
     * state_full serialises whatever is in `inst` RIGHT NOW, so the only correct
     * file to put it in is the one the DSP itself is pointed at. Those two
     * disagree across a project switch — S.currentSetUuid is adopted at the
     * resume edge (ui_tick.mjs) while the DSP keeps the previous project until
     * the queued state_load actually lands on the audio thread ~5 ticks later,
     * and longer still when the inherit picker holds the load pending a user
     * choice. Keying off S wrote the OLD project's tracks and clips into the NEW
     * project's file — which the DSP could then load straight back in, so a
     * freshly created (or freshly deleted and recreated) project came up
     * carrying its predecessor's routing and clips instead of a clean slate.
     * state_path is assigned in the same set_param that resets the instance, so
     * state_uuid flips exactly when the memory becomes the new project's: it is
     * the authority, and requiring agreement closes the window from both ends. */
    /* ⭑RULED (Josh, 2026-09-02): the deferred save never runs while the
     * transport plays — except at the Record-off edge, the end of a take —
     * and while stopped it waits for a second of quiet. A save is a
     * serialization on the SPI thread plus a file write with fsync on this
     * thread, and during a recorded sweep the old rule fired one every poll.
     * The DSP keeps its dirty flag until a save completes, so waiting loses
     * nothing; quit, suspend and project switch save on their own paths. */
    /* TOO BIG TO SAVE. Chunk 0 comes back empty both when there is nothing to
     * save and when the DSP refused the project on size; `save_refused` (in
     * the poll's bulk read) tells them apart. It is read one poll AFTER an
     * empty attempt — the prefetch at the top of this tick predates the
     * attempt — so no extra round-trip rides the common "nothing to save"
     * poll. */
    if (S.saveAwaitVerdict) {
        const _u = S.saveAwaitVerdict;
        S.saveAwaitVerdict = '';
        if (pget('save_refused') === '1') noteSaveRefused(_u);
    }
    const _saveAllowed = S.saveNowOnce ||
        (!S.playing && (S.clockMs - S.lastInputTick) >= SAVE_QUIET_MS);
    if (_saveAllowed && S.currentSetUuid && !S.awaitingProjectSelect &&
            !S.pendingSetLoad && S.pendingDspSync === 0) {
        const _forced = S.saveNowOnce;
        S.saveNowOnce = false;
        const _dspUuid = (pget('state_uuid') || '');
        /* BACK-OFF: a refused project is re-serialized on the SPI thread by
         * every attempt, and nothing has changed until the user does
         * something — so after a refusal, attempt again only once there has
         * been input since (or the stop edge forces it). */
        const _backedOff = S.saveRefused && S.saveRefusedUuid === _dspUuid && !_forced &&
            S.lastInputTick <= S.saveRefusedInputTick && pget('save_refused') === '1';
        let _wrote = false;
        /* Clean is the common case while stopped and quiet: the poll's own
         * read says so, and chunk 0 would only answer "" a round trip later.
         * A forced save asks anyway — an edit made after this tick's prefetch
         * must not be missed. */
        const _clean = !_forced && pget('state_dirty') === '0';
        if (_dspUuid && _dspUuid === S.currentSetUuid && !_backedOff && !_clean) {
            const _st = fetchStateChunked(_dspUuid);
            if (_st === STATE_PENDING) {
                /* Being prepared. The quiet path comes back on its own; a save
                 * forced by a stop edge has to stay forced or it is lost. */
                S.saveNowOnce = _forced;
            } else if (_st && _st.length > 2) {
                writeStateBlob(_dspUuid, uuidToStatePath(_dspUuid), _st);
                _wrote = true;
            } else {
                S.saveAwaitVerdict = _dspUuid;
            }
        }
        /* A write that failed earlier, and nothing newer has replaced it. */
        const _pw = S.pendingStateWrite;
        if (!_wrote && _pw && (S.clockMs - _pw.at) >= SAVE_RETRY_MS) {
            if (_pw.tries >= SAVE_RETRY_MAX) {
                console.log('[dbx] state write FAILED ' + _pw.tries + ' times: ' + _pw.path +
                            ' — giving up until the next edit');
                S.pendingStateWrite = null;
            } else {
                writeStateBlob(_pw.uuid, _pw.path, _pw.blob);
            }
        }
    }

}

/* ------------------------------------------------------------------ */
/* Parameter bank: read from DSP and write to DSP                      */
/* ------------------------------------------------------------------ */

/* Read all wired params for bankIdx on track t from DSP into S.bankParams. */
export function readBankParams(t, bankIdx) {
    /* Drum pfx banks (0, 1, 3): read via per-lane snapshot, not melodic keys */
    if (S.trackPadMode[t] === PAD_MODE_DRUM && (bankIdx === 0 || bankIdx === 1 || bankIdx === 3)) {
        refreshDrumLaneBankParams(t, S.activeDrumLane[t]);
        return;
    }
    /* ARP OUT bank: seq_arp_* are set-only; read via per-clip pfx_snapshot */
    if (bankIdx === 4) {
        const ac   = S.trackActiveClip[t];
        const snap = dspGet('t' + t + '_c' + ac + '_pfx_snapshot');
        if (snap) {
            const v = snap.split(' ');
            if (v.length >= 24) {
                for (let k = 0; k < 7; k++) S.bankParams[t][4][k] = parseInt(v[17 + k], 10) | 0;
            }
        }
        return;
    }
    const knobs = BANKS[bankIdx].knobs;
    for (let k = 0; k < 8; k++) {
        const pm = knobs[k];
        if (!pm || !pm.abbrev || pm.scope === 'stub') {
            S.bankParams[t][bankIdx][k] = pm ? pm.def : 0;
            continue;
        }
        if (pm.scope === 'clip') {
            const ac = S.trackActiveClip[t];
            if (pm.dspKey === 'clip_resolution') {
                const tps = S.clipTPS[t][ac] || 24;
                const idx = TPS_VALUES.indexOf(tps);
                S.bankParams[t][bankIdx][k] = idx >= 0 ? idx : 1;
            } else if (pm.dspKey === 'clip_playback_dir') {
                /* Mirror kept in sync by refreshPerClipBankParams +
                 * applyBankParam. Without this, every bank-jog onto CLIP
                 * resets the displayed Dir to Fwd until the next pollDSP. */
                S.bankParams[t][bankIdx][k] = S.clipPlaybackDir[t][ac] | 0;
            } else {
                S.bankParams[t][bankIdx][k] = pm.def;
            }
            continue;
        }
        if (pm.scope === 'action') {
            /* beat_stretch and clock_shift display per-touch labels (0 at rest)
             * rather than absolute position; crop is a trigger with no value
             * to read back (skipping it saves a round trip), nor has Import. */
            if (pm.dspKey === 'beat_stretch' || pm.dspKey === 'clock_shift' || pm.dspKey === 'crop' ||
                    pm.dspKey === 'midi_import') { S.bankParams[t][bankIdx][k] = 0; continue; }
            const stateKey = 't' + t + '_' + pm.dspKey + pm.actionSuffix;
            const raw = dspGet(stateKey);
            S.bankParams[t][bankIdx][k] = parseActionRaw(raw, pm.def);
            continue;
        }
        const key = pm.scope === 'global' ? pm.dspKey : 't' + t + '_' + pm.dspKey;
        const raw = dspGet(key);
        if (raw === null || raw === undefined) {
            S.bankParams[t][bankIdx][k] = pm.def;
            continue;
        }
        if (pm.dspKey === 'route') {
            S.bankParams[t][bankIdx][k] = raw === 'external' ? 2 : raw === 'move' ? 1 : 0;
        } else {
            S.bankParams[t][bankIdx][k] = parseInt(raw, 10) || 0;
        }
    }
    /* Drum NOTE/NOTEFX bank: quantize slot is managed via drumLaneQnt mirror, not get_param */
    if (bankIdx === 1 && S.trackPadMode[t] === PAD_MODE_DRUM)
        S.bankParams[t][1][2] = S.drumLaneQnt[t];
    /* DELAY bank (melodic): K7 is delay_retrig in the bank def now, so the
     * standard loop already reads it into bankParams[t][3][6]. delay_clock_fb
     * is no longer in the bank def — it lives on the K1 alt with its own mirror
     * S.delayClockFb[t]. Read it explicitly here so the OLED value cell shows
     * the live value when the flipped K1 is touched. */
    if (bankIdx === 3 && S.trackPadMode[t] !== PAD_MODE_DRUM) {
        const _cf = dspGet('t' + t + '_delay_clock_fb');
        if (_cf !== null && _cf !== undefined)
            S.delayClockFb[t] = Math.max(-100, Math.min(100, parseInt(_cf, 10) | 0));
    }
}

/* "None" was a route of its own until 2026-10-21; it is now a Schwung track
 * with nothing loaded (commitInstrPick). A project saved with a None track
 * opens as that: the route rewritten to Schwung (its own callback — a route
 * write must not share one with another tN_ key) and the slot's generator,
 * parked under None, cleared. Silent before, silent after. */
function migrateNoneRoutes() {
    for (let t = 0; t < S.trackRoute.length; t++) {
        if (S.trackRoute[t] !== ROUTE_NONE) continue;
        S.trackRoute[t] = 0;
        S.pendingDefaultSetParams.push({ key: 't' + t + '_route', val: 'schwung' });
        engineLoadModule(slotIndex(t), 'synth', '');
        syncTrackMidiFx(t, undefined, true);
        S.instrAbbrevAt = 0;
        console.log('dbx: track ' + (t + 1) + ' was None: now a Schwung track with nothing loaded');
    }
}

function readTrackConfig(t) {
    const ch = dspGet('t' + t + '_channel');
    if (ch !== null && ch !== undefined) S.trackChannel[t] = parseInt(ch, 10) || 1;
    /* No tN_slot read: the slot IS the track index now. It was a stored
     * per-track choice until a track owned its instrument. */
    const rt = dspGet('t' + t + '_route');
    if (rt !== null && rt !== undefined) S.trackRoute[t] = rt === 'none' ? ROUTE_NONE : rt === 'external' ? 2 : rt === 'move' ? 1 : 0;
    /* 0 = plays its own instrument; 1..8 = plays that track's (`MIDI to Track N`). */
    const mt = dspGet('t' + t + '_midi_to');
    if (mt !== null && mt !== undefined) S.trackMidiTo[t] = parseInt(mt, 10) | 0;
    /* Its MIDI FX module: 1 = Post (runs first), and its Position: 1 = Pre.
     * "" = unknown: keep. Either way the track's notes go through its slot. */
    const fo = dspGet('t' + t + '_fxpost');
    const fp = dspGet('t' + t + '_fxpre');
    if (fp === '0' || fp === '1') S.trackFxPre[t] = fp === '1' ? 1 : 0;
    if ((fo === '0' || fo === '1') && (fp === '0' || fp === '1'))
        S.trackFxSlot[t] = fo === '1' || fp === '1' ? 1 : 0;
    /* Bulk read (project load): re-derive after the last track, below. */
    const pm = dspGet('t' + t + '_pad_mode');
    if (pm !== null && pm !== undefined) S.trackPadMode[t] = parseInt(pm, 10) | 0;
    /* An Audio track: every clip's sample; a Slicer: its slot (ui_audio). */
    if (padSampled(S.trackPadMode[t])) auReadTrack(t);
    else if (S.auInfo[t].some((x) => x)) auForgetTrack(t);
    const tvo = dspGet('t' + t + '_track_vel_override');
    if (tvo !== null && tvo !== undefined) S.trackVelOverride[t] = parseInt(tvo, 10) | 0;
    const trn = dspGet('t' + t + '_transpose');
    if (trn !== null && trn !== undefined) S.trackTranspose[t] = parseInt(trn, 10) | 0;
    const lpr = dspGet('t' + t + '_track_looper');
    if (lpr !== null && lpr !== undefined) S.trackLooper[t] = parseInt(lpr, 10) | 0;
    const mma = dspGet('t' + t + '_mute_mode');
    if (mma !== null && mma !== undefined) S.trackMuteAudio[t] = parseInt(mma, 10) ? 1 : 0;
    const gov = dspGet('t' + t + '_groove_ovr');
    if (gov !== null && gov !== undefined) {
        const p = String(gov).trim().split(/\s+/).map((x) => parseInt(x, 10));
        if (p.length === 4 && p.every((x) => !isNaN(x))) S.trackGrooveOvr[t] = p.map((x) => (x < 0 ? -1 : Math.min(100, x)));
    }
    const diq = dspGet('t' + t + '_diq');
    if (diq !== null && diq !== undefined) {
        S.drumInpQuant[t] = Math.max(0, Math.min(8, parseInt(diq, 10) | 0));
        S.bankParams[t][7][5] = S.drumInpQuant[t];
    }
}

/* ---- a track's DESTINATION, read and written in one place ----
 *
 * `Instr` collapsed Channel + Slot + Route + MIDI-to into a single choice
 * (TRACK_OWNS_ITS_INSTRUMENT.md), and the encode/decode between that choice and
 * the three underlying params is fiddly enough that a second copy would drift:
 * the halves must be written TOGETHER (leaving `midi_to` behind is what lets a
 * stale target keep stealing notes) and in ORDER (route re-derives Link Audio
 * routing and normalises aftertouch against the channel it finds, so the
 * channel must already be the new one).
 *
 * Two screens ask for this now — the global menu's row and Track Control's
 * `Track to` — so it lives here, beside the setter it drives, and neither
 * screen owns the rules. */
export function instrValueFor(t) {
    /* ⭐ CONDUCTOR OUTRANKS THE ROUTE, and must be tested first. A Conductor
     * keeps whatever route it had — parked, so picking a real instrument later
     * finds it again — so asking the route what this track IS would answer with
     * the parked destination and the picker would open on the wrong row. */
    if (S.trackPadMode[t] === PAD_MODE_CONDUCT) return INSTR_CONDUCT;
    if (S.trackPadMode[t] === PAD_MODE_AUDIO) return INSTR_AUDIO;
    if (S.trackPadMode[t] === PAD_MODE_SLICER) return INSTR_SLICER;
    if (S.trackRoute[t] === 2) {
        const mt = S.trackMidiTo[t] | 0;
        if (mt > 0) return INSTR_TRACK + (mt - 1);
        return INSTR_MIDI_CH + (((S.trackChannel[t] | 0) - 1) & 0x0F);
    }
    if (S.trackRoute[t] !== 1) return INSTR_SCHWUNG;
    /* Move: the channel IS the instrument. Clamp rather than invent a value the
     * row cannot show — a Move-routed track on channel 5+ addresses an
     * instrument Move does not have. */
    const ch = (S.trackChannel[t] | 0) - 1;
    return ch < 0 ? 0 : (ch > INSTR_MOVE_MAX ? INSTR_MOVE_MAX : ch);
}

export function applyInstrChoice(t, v) {
    v = v | 0;
    /* ⚠⚠ NEVER A ROUTE WRITE. Conductor is a pad mode, and the conversion is
     * requestTrackModeChange's job (it confirms, and it refuses while playing).
     * Arriving here means a caller skipped that — refuse rather than write a
     * route for it, which would move the track's destination as a side effect
     * of choosing a type. */
    if (v === INSTR_CONDUCT || v === INSTR_AUDIO || v === INSTR_SLICER) return false;
    if (v === INSTR_SCHWUNG) { applyTrackConfig(t, 'route', 0); return; }
    /* None: a Schwung track with nothing loaded (the UI's gated path is
     * commitInstrPick; this is the bare setter). */
    if (v === INSTR_NONE)    { if (S.trackRoute[t] !== 0) applyTrackConfig(t, 'route', 0); engineLoadModule(slotIndex(t), 'synth', ''); return; }
    if (v >= INSTR_TRACK) {
        applyTrackConfig(t, 'midi_to', v - INSTR_TRACK + 1);
        applyTrackConfig(t, 'route', 2);
        return;
    }
    if (v >= INSTR_MIDI_CH) {
        applyTrackConfig(t, 'midi_to', 0);
        applyTrackConfig(t, 'channel', v - INSTR_MIDI_CH + 1);
        applyTrackConfig(t, 'route', 2);
        return;
    }
    /* ONE dAVEBOx TRACK PER MOVE INSTRUMENT (Josh, 2026-09-13). The picker
     * never offers a taken one; this is the guard behind it, for every other
     * way a choice can arrive. Refused, and said so — nothing is written. */
    if (S.nativeMode) return false;             /* no Move: no Move instruments */
    const owner = moveInstrOwner(S.trackRoute, S.trackChannel, v, t);
    if (owner >= 0) {
        console.log('[instr] track ' + (t + 1) + ': Move ' + (v + 1) + ' is track ' + (owner + 1) + "'s — refused");
        return false;
    }
    applyTrackConfig(t, 'midi_to', 0);
    applyTrackConfig(t, 'channel', v + 1);
    applyTrackConfig(t, 'route', 1);
    return true;
}

/* A track's MIDI FX module, on every kind of track. It runs FIRST: what the
 * track plays goes into its own chain slot (a Move or MIDI track's is parked,
 * so it is free to borrow), the slot hands the module's whole output back
 * instead of playing it (`midi_fx_host_route`), and the engine plays that
 * through the track's own effects to where its notes go -- POST, tN_fxpost.
 * PRE (S.trackFxPre — the module page's Position row) puts it in front of the
 * sequencer instead: what is PLAYED goes through it, tN_fxpre.
 *
 * The slot's half is written FIRST: the other order would send a note into a
 * slot still playing its module's output on its own instrument. `loaded`
 * overrides the read when the caller has just changed the module (the chain
 * loads it asynchronously, so a read now is stale). `defer`: the engine's half
 * goes through the default-param queue (next tick) — for a caller that has
 * just written another tN_ key in the same callback, which can coalesce and
 * drop one (the route write must stand alone; test_instr_pick_sets_route). */
export function syncTrackMidiFx(t, loaded, defer) {
    const slot = slotIndex(t);
    const has = loaded === undefined ? !!engineLoadedModule(slot, 'midi_fx1') : !!loaded;
    const route = S.trackRoute[t];
    /* No module, no Pre: the next one starts at Post. */
    if (!has) S.trackFxPre[t] = 0;
    const on = has ? 1 : 0;
    const pre = on && S.trackFxPre[t] ? 1 : 0;
    engineSetChainParam(slot, 'midi_fx_host_route', on);
    S.trackFxSlot[t] = on;
    const writes = [['t' + t + '_fxpost', String(on && !pre ? 1 : 0)], ['t' + t + '_fxpre', String(pre)]];
    for (const [k, v] of writes) {
        if (defer) S.pendingDefaultSetParams.push({ key: k, val: v });
        else host_module_set_param(k, v);
    }
}

/* ⭐ A CHAIN PRESET CARRIES ITS SLOT'S HAND-BACK FLAG, and a track's half is
 * not in it. A preset saved from a track with a MIDI FX holds
 * `midi_fx_host_route: 1` (syncTrackMidiFx set it live), and loading it sets the
 * slot to hand the effect's output back — while the TRACK's `tN_fxpost` stays
 * whatever it was. On a track that had no MIDI FX that is 0, and the engine
 * then only records what comes back and plays none of it: the preset is
 * SILENT (Josh, 2026-10-21: "Why doesn't plank preset sound when loaded
 * despite the chain working fine before it was saved?").
 *
 * So a preset load re-syncs the track's MIDI FX, both halves, from what the
 * chain holds once the load has landed. The load is a REQUEST the host applies
 * a few frames later, and it writes the flag from the file AFTER loading the
 * modules — so one sync could read the old chain, or be overwritten by the
 * file's flag. It runs at these delays after the load (each one idempotent);
 * the last is well past any apply. Tick work: the read is a get_param. */
const MFX_RESYNC_MS = [150, 500, 1500];
let mfxResync = [];                      /* { t, at } */
export function midiFxResyncAfterPatch(t) {
    mfxResync = mfxResync.filter(r => r.t !== t);
    for (const d of MFX_RESYNC_MS) mfxResync.push({ t, at: S.clockMs + d });
}
export function midiFxResyncTick() {
    if (!mfxResync.length) return;
    const due = mfxResync.filter(r => S.clockMs >= r.at);
    if (!due.length) return;
    mfxResync = mfxResync.filter(r => S.clockMs < r.at);
    const seen = new Set();
    for (const r of due) {
        if (seen.has(r.t)) continue;
        seen.add(r.t);
        if (S.trackRoute[r.t] === 0) syncTrackMidiFx(r.t);
    }
}

export function applyTrackConfig(t, key, val) {
    let strVal;
    if (key === 'route') strVal = val === ROUTE_NONE ? 'none' : val === 2 ? 'external' : val === 1 ? 'move' : 'schwung';
    else strVal = String(val);
    host_module_set_param('t' + t + '_' + key, strVal);
    if (key === 'channel')              S.trackChannel[t] = val;
    else if (key === 'midi_to')         S.trackMidiTo[t] = val | 0;
    else if (key === 'route') {
        S.trackRoute[t] = val;
        S.instrAbbrevAt = 0;              /* the bank header's [instrument] re-reads */
        /* The track's MIDI FX follow it across routes: borrowed on Move and
         * MIDI, the slot's own on Schwung, nothing to do on None. */
        syncTrackMidiFx(t, undefined, true);
        /* Link Audio rebuild is derived from routing, not a setting — a track
         * routed to Move needs its audio back through that Move bus. */
        syncLinkAudioRoutingFromRoutes(S.trackRoute);
        warnIfLinkAudioSystemDisabled();
        /* Move route offers only Off/Poly aftertouch — normalize a lingering
         * Channel selection so the AftTch menu + send stay in sync. */
        if (val === 1 && S.trackAtMode[t] === 2) { S.trackAtMode[t] = 1; writeSidecar(); }
    }
    else if (key === 'pad_mode') {
        S.trackPadMode[t] = val;
        if (val === PAD_MODE_DRUM) {
            if (t === S.activeTrack && (S.activeBank === 2 || S.activeBank === 4)) S.activeBank = 0;
            syncDrumLanesMeta(t);
            syncDrumLaneSteps(t, S.activeDrumLane[t]);
            syncDrumClipContent(t);
        } else {
            if (t === S.activeTrack && S.activeBank === 7) S.activeBank = 0;
            /* Leaving DRUM mode: clear JS drum vel-zone state and defer all
             * downstream DSP pushes. When tN_pad_mode='0' is followed
             * synchronously by another tN_* push from the same JS callback,
             * the pad_mode push is silently dropped — verified empirically.
             * The entering-DRUM branch escapes this by running sync*
             * get_params between pad_mode and the tN_padmap push (the
             * get_param round-trips act as a sync barrier on the audio
             * thread). For leaving-DRUM we defer instead: adl/dpm via
             * the queue (one per tick), and computePadNoteMap via a
             * pending flag handled at the top of next tick. */
            S.drumVelZoneArmed[t] = false;
            S.drumLastVelZone[t]  = 0;
            S.pendingDefaultSetParams.push({ key: 't' + t + '_active_drum_lane',  val: '0' });
            S.pendingDefaultSetParams.push({ key: 't' + t + '_drum_perform_mode', val: '0' });
            if (t === S.activeTrack) { S.pendingPadNoteMapRecompute = true; forceRedraw(); }
        }
        if (t === S.activeTrack && val === PAD_MODE_DRUM) { computePadNoteMap(); forceRedraw(); }
    }
    else if (key === 'track_vel_override') S.trackVelOverride[t] = val;
    else if (key === 'transpose')       S.trackTranspose[t] = val;
    else if (key === 'track_looper')    S.trackLooper[t] = val;
    else if (key === 'mute_mode')       S.trackMuteAudio[t] = val ? 1 : 0;
    else if (key === 'groove_amt')      S.trackGrooveOvr[t][0] = val;
    else if (key === 'groove_timing')   S.trackGrooveOvr[t][1] = val;
    else if (key === 'groove_velocity') S.trackGrooveOvr[t][2] = val;
    else if (key === 'groove_random')   S.trackGrooveOvr[t][3] = val;
}

/* Send a single param change to DSP and apply any JS-side side-effects. */
export function applyBankParam(t, bankIdx, knobIdx, val) {
    const pm = BANKS[bankIdx].knobs[knobIdx];
    if (!pm || pm.scope === 'stub') return;
    if (!pm.dspKey) return;

    if (pm.scope === 'global') {
        host_module_set_param(pm.dspKey, String(val));
        if (pm.dspKey === 'key') { S.padKey = val; computePadNoteMap(); }
    } else if (pm.scope === 'track') {
        let strVal;
        if      (pm.dspKey === 'route')              strVal = val === 2 ? 'external' : val === 1 ? 'move' : 'schwung';
        else                                         strVal = String(val);
        if ([1, 2, 3].indexOf(bankIdx) >= 0 && S.trackPadMode[t] === PAD_MODE_DRUM) {
            const lane = S.activeDrumLane[t];
            let dKey = pm.dspKey;
            if (bankIdx === 3) {
                /* Drum MIDI DLY: remap K5→delay_gate_fb, K6→delay_clock_fb. K7
                 * now hosts delay_retrig (was blocked) — pass through. K8
                 * (delay_pitch_random) stays blocked for drum. */
                if (knobIdx === 4) dKey = 'delay_gate_fb';
                else if (knobIdx === 5) dKey = 'delay_clock_fb';
                else if (knobIdx === 7) return;
            }
            host_module_set_param('t' + t + '_l' + lane + '_pfx_set', dKey + ' ' + strVal);
            return;
        }
        if (pm.dspKey === 'seq_arp_steps_mode' || pm.dspKey === 'tarp_steps_mode'
                || pm.dspKey === 'delay_retrig') {
            /* Defer via pendingDefaultSetParams: same-track sync tN_* set_params
             * fired in the same audio block can coalesce and silently drop the
             * first one (see set-param-per-buffer-per-key memory). delay_retrig
             * + a clip pad press (launch_clip) in quick succession was losing
             * the retrig write. One-per-tick drain guarantees it lands alone. */
            S.pendingDefaultSetParams.push({ key: 't' + t + '_' + pm.dspKey, val: strVal });
            return;
        }
        host_module_set_param('t' + t + '_' + pm.dspKey, strVal);
    } else if (pm.scope === 'clip') {
        const ac = S.trackActiveClip[t];
        if (pm.dspKey === 'clip_resolution') {
            if (S.recordArmed && !S.recordCountingIn && S.recordArmedTrack === t) return;
            const idx = Math.max(0, Math.min(5, val));
            S.clipTPS[t][ac] = TPS_VALUES[idx];
            host_module_set_param('t' + t + '_clip_resolution', String(idx));
        } else if (pm.dspKey === 'clip_playback_dir') {
            const dv = Math.max(0, Math.min(3, val | 0));
            S.clipPlaybackDir[t][ac] = dv;
            host_module_set_param('t' + t + '_clip_playback_dir', String(dv));
        }
    }
}

/* ------------------------------------------------------------------ */
/* Live-note dispatch (tick-batched queue)                              */
/* ------------------------------------------------------------------ */

/* Tick-batched live-note dispatch. Multiple set_param calls within a single
 * audio buffer coalesce to the last write — regardless of key — so a 3-pad
 * chord that fires 3 separate tN_live_notes microtasks within one buffer
 * loses two of them. We previously batched via a Promise microtask which
 * runs once per JS turn, but the host dispatches each onMidiMessage as its
 * own turn — so multiple pad CCs in one buffer still produced multiple
 * coalescing set_params. Drain on tick instead: events queue synchronously
 * from any number of onMidiMessage calls; tick() drains once per audio
 * buffer into one set_param per track. Cost: up to ~10 ms (one tick) of
 * live-monitor latency. Benefit: chord-press survives intact. */
export function _drainLiveNotes() {
    for (let _t = 0; _t < NUM_TRACKS; _t++) {
        if (pendingLiveNotes[_t].length === 0) continue;
        const evts = pendingLiveNotes[_t];
        pendingLiveNotes[_t] = [];
        const parts = [];
        for (const e of evts) {
            /* Ext-origin tokens carry an 'e' prefix ("eon p v"/"eoff p"): the
             * DSP tN_live_notes handler always processes them (non-Move ext
             * never reaches on_midi — the shim blocks non-ROUTE_MOVE cable-2),
             * while plain pad-origin tokens are skipped under dspInboundEnabled
             * (on_midi already dispatched them on the audio thread). */
            const pre = e.cap ? 'c' : e.ext ? 'e' : '';
            if (e.isOff) parts.push(pre + 'off ' + e.pitch);
            else parts.push(pre + 'on ' + e.pitch + ' ' + e.vel);
        }
        host_module_set_param('t' + _t + '_live_notes', parts.join(' '));
    }
}
function queueLiveNoteOn(t, pitch, vel, ext) {
    pendingLiveNotes[t].push({ isOff: false, pitch, vel, ext: !!ext });
}
export function queueLiveNoteOff(t, pitch, ext) {
    pendingLiveNotes[t].push({ isOff: true, pitch, ext: !!ext });
}

/* A note for the Capture ring ONLY ("con p v" / "coff p"): external MIDI on a
 * Move-routed track. Move sounds it natively, so it must never go through
 * liveSendNote -- but Capture takes what was played, whatever played it. */
export function queueCaptureNote(t, isOff, pitch, vel) {
    pendingLiveNotes[t].push({ isOff: !!isOff, pitch, vel, cap: true });
}

/* ext (6th param): true when the note originated from external cable-2 MIDI
 * (_onMidiExternalImpl / extNoteOffAll). Ext-origin note events are queued
 * with the 'e' token prefix so the DSP processes them even under
 * dspInboundEnabled — for non-Move routes the shim blocks ext input from ever
 * reaching on_midi, making this JS push the ONLY live path. Callers only tag
 * ext for non-ROUTE_MOVE tracks (Move plays its own ext natively). */
export function liveSendNote(t, type, pitch, vel, rawVel, ext) {
    const ch    = (S.trackChannel[t] - 1) & 0x0F;
    const route = S.trackRoute[t];
    const status = type | ch;
    /* PHASE-1: dead on patched Schwung (Bundle 1 gate skips note dispatch
     * for liveSendNote; Bundle 2B applies VelIn in DSP on_midi via
     * effective_vel before live_note_on). Stock Schwung still needs this
     * — runs when dspInboundEnabled is false. Remove with the final
     * cleanup pass once shim patches land upstream. */
    if (!rawVel && type === 0x90 && vel > 0) {
        const tvo = S.trackVelOverride[t];
        if (tvo > 0) vel = tvo;
    }
    if (route === 2) {
        /* ROUTE_EXTERNAL. Note events queue through tN_live_notes so the pfx
         * chain applies (consistent with sequencer playback, which already
         * routes ROUTE_EXTERNAL through pfx_emit). DSP-side gate suppresses
         * when on_midi already handled it. CC/AT/PB pass through raw for the
         * external-MIDI-in forwarding path. */
        if (type === 0x90 || type === 0x80) {
            const isOff = (type === 0x80) || (type === 0x90 && vel === 0);
            if (isOff) {
                queueLiveNoteOff(t, pitch, ext);
            } else {
                queueLiveNoteOn(t, pitch, vel, ext);
            }
        } else if (S.trackMidiTo[t] > 0) {
            /* A `MIDI to Track N` follower. Notes above already reach the
             * target -- they go through the DSP, which resolves the
             * destination in midi_dest_resolve -- but this raw path does not,
             * so without this a follower's mod wheel and pitch bend would go
             * out the USB port while its notes played a Move or Schwung
             * instrument. Same rule as the DSP's: a Schwung target takes it on
             * its own slot and channel; a Move target drops it, exactly as a
             * Move-routed track does two branches down. */
            const tgt = (S.trackMidiTo[t] | 0) - 1;
            if (S.trackRoute[tgt] === 0) {
                const tch = (S.trackChannel[tgt] - 1) & 0x0F;
                shadow_send_midi_to_dsp(slotIndex(tgt),
                                        [(status & 0xF0) | tch, pitch, vel]);
            }
        } else {
            const cin = (status >> 4) & 0x0F;
            move_midi_external_send([cin, status, pitch, vel]);
        }
    } else if (route === 1) {
        /* ROUTE_MOVE. Queue note events for microtask-batched drain into one
         * tN_live_notes payload at end of the current JS turn. Recording
         * suppression: melodic record_note_on inline-monitors via DSP; drum
         * recording handled by press-handler direct-fire (also routes through
         * queueLiveNoteOn). Suppress here to avoid double-monitoring.
         *
         * Always queued regardless of dspInboundEnabled — the DSP-side
         * tN_live_notes handler gates on dsp_inbound_enabled instead, so
         * the JS path serves as a fallback when the padmap push didn't
         * reach DSP (stock Schwung v0.9.16 exposes the sentinel but
         * on_midi delivery may not produce sound). */
        if (type === 0x90 || type === 0x80) {
            const activelyRecording = S.recordArmed && !S.recordCountingIn && S.recordArmedTrack === t;
            const isOff = (type === 0x80) || (type === 0x90 && vel === 0);
            if (isOff) {
                queueLiveNoteOff(t, pitch, ext);
            } else if (!activelyRecording) {
                queueLiveNoteOn(t, pitch, vel, ext);
            }
        }
    } else {
        /* ROUTE_SCHWUNG: route note events through live_note_on so pfx chain
         * (TARP, NOTE FX, HARMZ, MIDI DLY) applies. No activelyRecording filter
         * — record_note_on DSP handler does not call live_note_on() inline for
         * ROUTE_SCHWUNG, so no double-monitoring risk. Non-note events (CC, AT,
         * PB) pass through raw — only note on/off go through the live-notes
         * payload parser.
         *
         * Always queued regardless of dspInboundEnabled — DSP-side gate. */
        if (type === 0x90 || type === 0x80) {
            const isOff = type === 0x80 || vel === 0;
            if (isOff) {
                queueLiveNoteOff(t, pitch, ext);
            } else {
                queueLiveNoteOn(t, pitch, vel, ext);
            }
        } else {
            /* Slot-addressed: deliver to the track's chain slot directly. */
            shadow_send_midi_to_dsp(slotIndex(t), [status, pitch, vel]);
        }
    }
}

/* ------------------------------------------------------------------ */
/* UI-sidecar restore                                                   */
/* ------------------------------------------------------------------ */

export function restoreUiSidecar(applyDefaultsNow) {
    if (!S.currentSetUuid) return;   /* no project: nothing to read, nowhere to look */
    songProjectReset();          /* a project opens in Session, never in the last one's song */
    auRecProjectReset();         /* ...nor with its input take still landing */
    S.sceneRow = 0;              /* ...nor scrolled to the last one's rows: a project with only
                                  * row 1 filled looked empty until you scrolled back up */
    const uiSp = uuidToUiStatePath(S.currentSetUuid);
    let us = null;
    /* ⚠ A sidecar that EXISTS but does not parse is DAMAGED, not new. It used
     * to fall into the brand-new branch below, which also pushes new-project
     * defaults at the DSP — track 1 to drum mode, Scale Aware, the metronome —
     * over a project the DSP has just loaded intact (2026-10-04 review). Now:
     * the UI-only fields still take fresh defaults (nothing leaks from the
     * previous project), the DSP is left alone, the damaged file is kept beside
     * it, and the screen says so. Nothing writes an empty sidecar, so an empty
     * file counts as damaged too. */
    let damaged = false;
    if (host_file_exists(uiSp)) {
        const _txt = host_read_file(uiSp);
        try { us = JSON.parse(_txt); } catch (e) { us = null; }
        if (!us || typeof us !== 'object') {
            damaged = true; us = null;
            console.log('[sidecar] UNREADABLE, kept as .damaged; UI settings reset: ' + uiSp);
            if (_txt) host_write_file(uiSp + '.damaged', _txt);
            showActionPopup('UI SETTINGS', 'COULD NOT BE READ', 'RESET TO DEFAULTS');
        }
    }
    /* The preset-record map is REPLACED WHOLESALE on every restore — both
     * branches, before either runs. It is keyed by position (slot:comp), not
     * by set, so anything short of a full replacement lets the previous
     * project's records ride into this one on matching keys — the exact leak
     * upstream documents on its own copy of this map, and what this map did
     * here for as long as it was session-lived. */
    S.presetRec = Object.create(null);
    /* ⭑ NO SIDECAR = A BRAND-NEW PROJECT (or a cleared one, {"v":0}): restore a
     * COMPLETE fresh sidecar through the same path a saved one takes. The
     * branch below only assigns what it finds, so anything short of a whole
     * sidecar left the previous project's macros, Program/Bank, perf slots,
     * active track/clip/bank... in S, and the next save wrote them into the
     * new project (2026-10-01). */
    const fresh = !(us && us.v >= 1);
    if (fresh) us = freshSidecar();
    if (us && us.v >= 1) {
        if (typeof us.at === 'number' && us.at >= 0 && us.at < NUM_TRACKS)
            S.activeTrack = us.at;
        if (Array.isArray(us.ac)) {
            for (let _t = 0; _t < NUM_TRACKS; _t++) {
                const _c = us.ac[_t];
                if (typeof _c === 'number' && _c >= 0 && _c < NUM_CLIPS)
                    S.trackActiveClip[_t] = _c;
            }
        }
        S.sessionView = us.sv === 1;
        S.sessionViewFromLoad = true;   /* not a user edge: keep a saved LIVE ARP latch */
        if (Array.isArray(us.dl)) {
            for (let _t = 0; _t < NUM_TRACKS; _t++) {
                const _l = us.dl[_t];
                if (typeof _l === 'number' && _l >= 0 && _l < DRUM_LANES)
                    setActiveDrumLane(_t, _l);
            }
        }
        /* Bundle 2C-Rpt2: re-push drum_lane_page mirror after DSP
         * create_instance reset. Not sidecar-persisted, but JS state may
         * be non-zero if the user paged off-zero before the set-switch
         * that triggered this restore. Unconditional push (the setter
         * would early-return on matching values, missing the post-reset
         * DSP=0 case). */
        for (let _t = 0; _t < NUM_TRACKS; _t++)
            host_module_set_param('t' + _t + '_drum_lane_page', String(S.drumLanePage[_t]));
        if (typeof us.bm === 'number') S.beatMarkersEnabled = us.bm !== 0;
        /* Schwung->Link: per project, Off unless THIS sidecar says 1 — a new
         * project, an older sidecar without the key and a damaged one all land
         * Off, never on the previous project's value. Pushed to the host now. */
        S.schwungLink = us.sl === 1;
        setSchwungLinkPublish(S.schwungLink);
        S.grooveFile = (typeof us.grf === 'string') ? us.grf : '';
        if (us.v >= 2) {
            if (typeof us.pm === 'number') S.perfModsToggled = us.pm & 0xFFFFFF;
            S.perfLatchMode = us.lm === 1;
            S.perfRecalledSlot = (typeof us.rs === 'number' && us.rs >= 0 && us.rs < 16) ? us.rs : -1;
            /* User perf presets restore INDEPENDENTLY of the recalled slot:
             * saving a preset never sets perfRecalledSlot (stays -1 unless
             * one was recalled), so nesting this under the us.rs guard
             * silently discarded slots 8-15 on reload — and the sidecar is
             * their only persistence (audit js-modules-3). */
            if (Array.isArray(us.us)) {
                for (let _i = 0; _i < 8; _i++) {
                    if (typeof us.us[_i] === 'number')
                        S.perfSnapshots[8 + _i] = us.us[_i];
                }
            }
            const _pm = S.perfModsToggled | S.perfModsHeld;
            if (_pm) S.pendingDefaultSetParams.push({ key: 'perf_mods', val: String(_pm) });
        }
        /* us.ss (per-track Schwung slot) is obsolete — the co-run slot is now
         * derived from each slot's receive channel at entry time, so old sidecars'
         * ss is ignored and no longer written. */
        if (us.v >= 5 && Array.isArray(us.dva)) {
            for (let _t = 0; _t < NUM_TRACKS; _t++)
                S.drumVelZoneArmed[_t] = us.dva[_t] === true;
        }
        if (us.v >= 6 && Array.isArray(us.dleu)) {
            for (let _t = 0; _t < NUM_TRACKS; _t++) {
                const _row = us.dleu[_t];
                if (!Array.isArray(_row)) continue;
                for (let _l = 0; _l < DRUM_LANES; _l++) {
                    const _n = _row[_l];
                    S.drumLaneEuclidN[_t][_l] = (typeof _n === 'number' && _n >= 0) ? (_n | 0) : 0;
                }
            }
        }
        /* A sidecar without octaves (older than v7, or a hole in the list)
         * starts that track on the default — never on the last project's. */
        for (let _t = 0; _t < NUM_TRACKS; _t++) {
            const _o = (us.v >= 7 && Array.isArray(us.to)) ? us.to[_t] : undefined;
            S.trackOctave[_t] = (typeof _o === 'number')
                ? Math.max(-4, Math.min(4, _o | 0)) : DEFAULT_TRACK_OCTAVE;
        }
        if (us.v >= 8 && Array.isArray(us.tab)) {
            for (let _t = 0; _t < NUM_TRACKS; _t++) {
                const _b = us.tab[_t];
                /* BANK_SOUND is a legal stored bank (Josh, 2026-08-25): SOUND +
                 * CONFIG records itself like every other one, so a track left on
                 * it comes back to it. ⚠ The old clamp was 0-7, which would have
                 * silently turned a persisted 11 into 0 — a load that lands you
                 * somewhere you did not leave, which is the symptom this whole
                 * change is about. Anything else still falls back to 0. */
                /* Bank 6 (the old AUTO) left the walk 2026-09-03: a track
                 * stored there comes back on the AUTOMATION bank. */
                S.trackActiveBank[_t] = (typeof _b !== 'number') ? 0
                    : (_b === 6) ? BANK_AUTOMATION
                    : ((_b >= 0 && _b <= 7) || isSoundBank(_b) || _b === BANK_AUTOMATION
                       || _b === BANK_CHORD) ? (_b | 0)
                    : 0;
                /* A DOOR (CONFIG, AUTOMATION) is a screen, never the
                 * bank a track is on (Josh, 2026-10-03): an older save that
                 * left one there comes back on the start bank. */
                if (bankIsDoor(S.trackPadMode[_t], S.trackActiveBank[_t])) S.trackActiveBank[_t] = 0;
            }
            /* Sync live mirror to the restored active track. Subsequent
             * post-restore validity checks (e.g. hide bank 7 on melodic) still
             * apply because activeBank is a regular live variable from here on. */
            S.activeBank = S.trackActiveBank[S.activeTrack] | 0;
            /* A restored BANK_SOUND needs its SCREEN re-opened (BANKS[11] is a
             * stub), but NOT from here: tick holds that as an invariant — in
             * track view, activeBank === BANK_SOUND means the screen is open —
             * and re-opening it there covers this load, a load that arrives in
             * session view, and every other route in one rule. */
        }
        if (us.v >= 9 && Array.isArray(us.am)) {
            for (let _t = 0; _t < NUM_TRACKS; _t++) {
                const _m = us.am[_t];
                S.trackAtMode[_t] = (typeof _m === 'number' && _m >= 0 && _m <= 2) ? (_m | 0) : 0;
            }
        }
        /* Per-track Chromatic pad layout (Shift+Step 8). Additive field on v:9;
         * absent in older v:9 sidecars → defaults to In-Key (false). Restored
         * like to/tab — the post-restore computePadNoteMap picks it up. */
        if (Array.isArray(us.pchr)) {
            for (let _t = 0; _t < NUM_TRACKS; _t++)
                S.padLayoutChromatic[_t] = !!us.pchr[_t];
        }
        /* The Chord layout (additive on v:9): absent → no track on it and no
         * palettes, so a project that never used it restores exactly as
         * before. */
        for (let _t = 0; _t < NUM_TRACKS; _t++)
            S.padLayoutChord[_t] = Array.isArray(us.pchd) ? !!us.pchd[_t] : false;
        /* The Piano layout (additive on v:9): absent → no track on it. */
        for (let _t = 0; _t < NUM_TRACKS; _t++)
            S.padLayoutPiano[_t] = Array.isArray(us.ppno) ? !!us.ppno[_t] : false;
        restoreChordSidecar(us.chd);
        /* The Custom layout (additive on v:9): absent → no track on it, no
         * chords, the chord row's octave at 0. */
        restoreCustomSidecar(us);
        /* The PADMODE bank's settings (additive on v:9): absent → every track
         * on the defaults (no split, nothing transposed). */
        restorePadModeSidecar(us.pmd);
        resetChordTransient();
        clearHeldChords();
        /* PADMODE is a melodic bank: a track remembered there that is not
         * melodic lands on its default bank. */
        for (let _t = 0; _t < NUM_TRACKS; _t++) {
            if (S.trackActiveBank[_t] === BANK_CHORD && S.trackPadMode[_t] !== PAD_MODE_MELODIC_SCALE) S.trackActiveBank[_t] = 0;
            S.chordLast[_t] = null;
        }
        if (S.activeBank === BANK_CHORD && S.trackPadMode[S.activeTrack] !== PAD_MODE_MELODIC_SCALE) S.activeBank = 0;
        /* The macro store (additive on v:9). A slot is a MAPPING —
         * `{v, legs:[leg,…]}` — and a LEG is the typed target record plus
         * `lo`/`hi` (2026-09-05). ⭑ The OLD flat shape (the target record
         * itself, no wrapper) is still read and wrapped as a one-leg
         * whole-range mapping, so a sidecar written before today loads with
         * every macro exactly where it was; there is no version bump and no
         * migration pass, because reading IS the migration.
         * Shape-validated per leg: anything that is not a target this file
         * recognises reads as unassigned, and a mapping with no surviving leg
         * is null. A track absent or null stays UNSEEDED (null), so ui_sound
         * migrates the chain's knob_N assignments once. */
        const _leg = function(_e) {
            if (!_e || typeof _e !== 'object') return null;
            if (_e.kind !== 'bank' && _e.kind !== 'midi' && _e.kind !== 'morph' && (typeof _e.key !== 'string' || !_e.key)) return null;
            let _l = null;
            if (_e.kind === 'chain' && typeof _e.comp === 'string' && _e.comp)
                _l = { kind: 'chain', comp: _e.comp, key: _e.key };
            else if (_e.kind === 'morph' && Array.isArray(_e.snaps)) {
                /* SNAPMORPH (18b): the track's snapshot slots, in pick order,
                 * 0..15, no repeats. One slot is a half-built leg (inert until
                 * a second is picked) and is kept, so a save mid-pick loses
                 * nothing; an empty list is no leg. */
                const _s = [];
                for (const _n of _e.snaps)
                    if (typeof _n === 'number' && isFinite(_n) && (_n | 0) >= 0 && (_n | 0) < 16 && _s.indexOf(_n | 0) < 0) _s.push(_n | 0);
                if (_s.length) _l = { kind: 'morph', snaps: _s };
            }
            else if (_e.kind === 'level')
                _l = { kind: 'level', key: _e.key };
            else if (_e.kind === 'bank' && typeof _e.bank === 'number' && typeof _e.k === 'number') {
                _l = { kind: 'bank', bank: _e.bank | 0, k: _e.k | 0 };
                if (typeof _e.alt === 'string' && _e.alt) _l.alt = _e.alt;
            }
            else if (_e.kind === 'midi' && typeof _e.target === 'string' && /^(cc:\d+|at|pb)$/.test(_e.target)
                     && !(parseInt(_e.target.slice(3), 10) > 127))
                _l = { kind: 'midi', target: _e.target };
            else if (_e.kind === 'au' && SEQ_AUTO_TARGETS[_e.key] && auAutoBank(SEQ_AUTO_TARGETS[_e.key].bank))
                _l = { kind: 'au', key: _e.key };       /* an Audio clip's sound (ui_sound AU_KIND) */
            if (!_l) return null;
            /* A range is a pair of 0..1 fractions; lo > hi is a legitimate
             * INVERTED leg (Josh, 2026-09-05), so only the BOUNDS are checked.
             * Absent or unreadable → whole range, which is the old shape. */
            const _n = (x, d) => (typeof x === 'number' && isFinite(x)) ? Math.max(0, Math.min(1, x)) : d;
            _l.lo = _n(_e.lo, 0); _l.hi = _n(_e.hi, 1);
            /* TRAVEL (Josh, 2026-09-10): 'full' = the knob's whole sweep
             * crosses lo..hi; anything else (and absent, which is every
             * sidecar written before today) = 'bounded', the target's own feel
             * with the range as a wall. READING is the migration, exactly as
             * it was for lo/hi — no version bump. */
            if (_e.travel === 'full' && _l.kind !== 'morph') _l.travel = 'full';   /* a morph is always v-driven */
            return _l;
        };
        for (let _t = 0; _t < NUM_TRACKS; _t++) S.trackMacros[_t] = null;
        if (Array.isArray(us.mac)) {
            for (let _t = 0; _t < NUM_TRACKS; _t++) {
                const _m = us.mac[_t];
                if (!Array.isArray(_m)) continue;
                const _out = new Array(8).fill(null);
                for (let _k = 0; _k < 8; _k++) {
                    const _e = _m[_k];
                    if (!_e || typeof _e !== 'object') continue;
                    const _legs = Array.isArray(_e.legs) ? _e.legs.map(_leg).filter(Boolean)
                                                         : [_leg(_e)].filter(Boolean);   /* the old flat shape */
                    if (!_legs.length) continue;
                    const _v = (typeof _e.v === 'number' && isFinite(_e.v)) ? Math.max(0, Math.min(1, _e.v)) : null;
                    _out[_k] = { v: _v, legs: _legs };
                }
                S.trackMacros[_t] = _out;
            }
        }
        /* THE GLOBAL MACRO STORE (sidecar `gmac`, additive on v:9, 2026-11-22):
         * the same mapping shape, each leg validated by the same `_leg` plus
         * its `track` — an integer 0..7, or -1 for a session bus, where only
         * a CHAIN leg on Master / Send FX (`master_fx`, `send_fx:a|b`, with
         * an optional `:fxN`) is a target. A SnapMorph
         * leg is the device's (its snapshots are), so always at -1. A bad leg is DROPPED and its
         * siblings survive; a mapping with none left is null. Absent means
         * eight nulls — there is no chain store to migrate from. Reset FIRST,
         * as the track store is. */
        S.macrosRev++;                       /* an open MACROS page reads its sound again */
        for (let _k = 0; _k < 8; _k++) S.globalMacros[_k] = null;
        if (Array.isArray(us.gmac)) {
            const _gleg = function(_e) {
                if (!_e || typeof _e !== 'object') return null;
                const _tr = _e.track;
                if (typeof _tr !== 'number' || !isFinite(_tr) || (_tr | 0) !== _tr || _tr < -1 || _tr >= NUM_TRACKS) return null;
                const _l = _leg(_e);
                if (!_l || (_l.kind === 'morph' && _tr >= 0)) return null;
                if (_tr < 0 && _l.kind !== 'morph' && !(_l.kind === 'chain' && /^(master_fx|send_fx:[ab])(:fx[1-4])?$/.test(_l.comp))) return null;
                _l.track = _tr;
                return _l;
            };
            for (let _k = 0; _k < 8; _k++) {
                const _e = us.gmac[_k];
                if (!_e || typeof _e !== 'object' || !Array.isArray(_e.legs)) continue;
                const _legs = _e.legs.map(_gleg).filter(Boolean).slice(0, MACRO_LEGS_MAX);
                if (!_legs.length) continue;
                const _v = (typeof _e.v === 'number' && isFinite(_e.v)) ? Math.max(0, Math.min(1, _e.v)) : null;
                S.globalMacros[_k] = { v: _v, legs: _legs };
            }
        }
        /* The MIDI knob values and the per-clip Program / Bank (additive on v:9). */
        for (let _t = 0; _t < NUM_TRACKS; _t++) {
            S.trackMidiVals[_t] = {};
            const _mv = Array.isArray(us.mcv) ? us.mcv[_t] : null;
            if (_mv && typeof _mv === 'object') {
                for (const _k in _mv) {
                    const _v = _mv[_k];
                    if (typeof _v === 'number' && isFinite(_v) && /^(cc:\d+|at|pb)$/.test(_k))
                        S.trackMidiVals[_t][_k] = Math.max(0, Math.min(_k === 'pb' ? 16383 : 127, _v | 0));
                }
            }
            const _cp = Array.isArray(us.cpg) ? us.cpg[_t] : null;
            for (let _c = 0; _c < 16; _c++) {
                const _p = _cp && Array.isArray(_cp[_c]) ? _cp[_c] : null;
                S.clipProgram[_t][_c] = [0, 1, 2].map(i => (_p && typeof _p[i] === 'number') ? Math.max(-1, Math.min(127, _p[i] | 0)) : -1);
            }
        }
        /* User-preset records (additive on v:9, like pchr). name+path are what
         * Save/Delete act on, so an entry missing either is not a record;
         * hash/mod degrade gracefully (no hash → never dirty per the shared
         * isModified rule; no mod → the accessor's staleness check passes).
         * ⚠ Only shape is validated here — whether the record still matches
         * the module actually in the slot is checked LAZILY at ui_sound's
         * accessor, because module identity seeds async and restore-time is
         * too early to ask. */
        if (us.upr && typeof us.upr === 'object') {
            for (const _k in us.upr) {
                const _r = us.upr[_k];
                if (!_r || typeof _r.name !== 'string' || !_r.name ||
                    typeof _r.path !== 'string' || !_r.path) continue;
                S.presetRec[_k] = {
                    name: _r.name, path: _r.path,
                    hash: (typeof _r.hash === 'string') ? _r.hash : null,
                    mod:  (typeof _r.mod === 'string') ? _r.mod : ''
                };
            }
        }
    }
    /* Track 1 starts as drums only when the ENGINE's track 1 is untouched too:
     * a project with content and no sidecar (one never written, or a
     * template's of another version) keeps its track 1 — an Audio or Slicer
     * one would otherwise lose its samples and steps to the switch, a
     * melodic one its notes. (Already drums: the push changes nothing.) */
    const _t0Untouched = fresh && !damaged && (S.trackPadMode[0] === PAD_MODE_DRUM ||
        ((S.trackPadMode[0] | 0) === 0 && !(S.clipNonEmpty[0] || []).some(Boolean)));
    if (fresh && !damaged) {
        S.scaleAware   = 1;
        S.metronomeVol = 100;
        if (_t0Untouched) S.trackPadMode[0] = PAD_MODE_DRUM;
        /* A fresh project starts on the Scale layout with default chords —
         * never with the last project's. */
        for (let _t = 0; _t < NUM_TRACKS; _t++) { S.padLayoutChord[_t] = false; S.padLayoutPiano[_t] = false; S.chordLast[_t] = null; }
        /* ...and on the default pad octave, never the last project's. */
        for (let _t = 0; _t < NUM_TRACKS; _t++) S.trackOctave[_t] = DEFAULT_TRACK_OCTAVE;
        restoreChordSidecar(null);
        restoreCustomSidecar(null);
        resetChordTransient();
        /* Sync t0's drum lane data + drumClipNonEmpty from the freshly-reset
         * DSP. syncClipsFromDsp already ran earlier in the post-DSP-sync
         * drain, but its drum-sync block was gated on JS trackPadMode==DRUM,
         * which was MELODIC at the time (doClearSession reset it). Without
         * this catch-up, S.drumClipNonEmpty[0] + drum lane meta retain pre-
         * Clear values and t1's session/drum pad LEDs render stale. */
        if (applyDefaultsNow && S.trackPadMode[0] === PAD_MODE_DRUM) {
            syncDrumClipContent(0);
            syncDrumLanesMeta(0);
            syncDrumLaneSteps(0, S.activeDrumLane[0] | 0);
        }
        if (applyDefaultsNow) {
            /* push, not reassign — a reassignment would discard set_params
             * already queued this init (audit js-tick-4). */
            S.pendingDefaultSetParams.push(
                { key: 'scale_aware', val: '1' },
                { key: 'metro_vol',   val: '100' }
            );
            if (_t0Untouched) S.pendingDefaultSetParams.push({ key: 't0_pad_mode', val: String(PAD_MODE_DRUM) });
        }
    }
    /* Cold initial load (fresh runtime, not a resume-from-suspend) always opens
     * in Session view, ignoring the sidecar's saved sv. The flag is set only on
     * the very first init() in a runtime; it's held across a deferred
     * (pendingSetLoad) restore and cleared on the settling call (applyDefaultsNow)
     * so a set-change resume restores the saved view normally. */
    if (S._forceSessionCold) {
        S.sessionView = true;
        if (applyDefaultsNow) S._forceSessionCold = false;
    }
}

/* ------------------------------------------------------------------ */
/* Clip / mute-solo sync from DSP (full + targeted)                     */
/* ------------------------------------------------------------------ */

/* The full project readback. One prefetch, then every reader below resolves out
 * of the digest map — ~1,468 param round trips become 8, which is the whole
 * difference between a 4.3 s frozen tick and an unnoticeable one.
 *
 * try/finally, not a trailing release: an exception mid-sync would otherwise
 * leave the map standing, and the next reader to run would silently answer from
 * a project that is no longer loaded. */
/* A project created since the last launch carries a one-shot note naming the
 * random key and scale it was born in (project-cmd's seed_random_key). Apply it,
 * then DELETE it — the whole contract is that it fires once. A project that has
 * been opened before has no note and keeps whatever the user set.
 *
 * ⚠ Deleted even when the contents are unusable. A note we cannot parse is a
 * note that would be re-read on every single load, re-randomising a project the
 * user has already tuned — the failure has to be one bad launch, not a project
 * that will never hold its key.
 *
 * ⚠ Writes through host_module_set_param, not just S.padKey/S.padScale: the DSP
 * owns these (it clamps them, and it is what the pads are built from), so a
 * JS-only assignment would show the new key and play the old one. */
function consumeNewProjectSeed() {
    const path = uuidToNewProjectPath(S.currentSetUuid);
    if (!path || !host_file_exists(path)) return;
    let key = -1, scale = -1;
    try {
        const raw = host_read_file(path);
        if (raw) {
            const j = JSON.parse(raw);
            key   = parseInt(j.key, 10);
            scale = parseInt(j.scale, 10);
        }
    } catch (e) { /* fall through to the delete — see above */ }
    /* No host binding removes a FILE — the API has host_remove_dir and nothing
     * else — so this goes out through the shell, the same route the module
     * already uses for project-cmd. The path is built from a uuid and two fixed
     * names, so there is nothing in it to quote against; quoted anyway. */
    host_system_cmd("rm -f '" + path + "'");
    if (!(key >= 0 && key <= 11) || !(scale >= 0 && scale <= 13)) return;
    S.padKey = key;
    S.padScale = scale;
    host_module_set_param('key', String(key));
    host_module_set_param('scale', String(scale));
    /* ⭐⭐ AND HOLD ON TO THEM, because applying here is NOT enough — this runs
     * BEFORE the project's state load, and the load puts the DSP's defaults
     * back over the top. The defaults are key 9, scale 1 (seq8.c:4467), which
     * is A minor — which is why every new project came up in A minor while the
     * randomiser, the note and this consumer were all working perfectly
     * (Josh, 2026-09-10: "they always land on a minor"; nine projects in a row,
     * and the device log has the seed at 15:33:44.236 and the state_load at
     * 15:33:45.204).
     * The note is still read and deleted exactly once, here. Only the APPLY is
     * deferred, and it is re-applied at the load barrier in ui_tick. */
    S.newProjectSeed = { key, scale };
}

/* Re-apply a brand-new project's random key/scale AFTER its state load, which
 * would otherwise have just written the defaults over them. One-shot: the
 * stash is cleared, so a later load of a project the user has since tuned
 * cannot re-randomise it. */
export function applyNewProjectSeed() {
    const seed = S.newProjectSeed;
    if (!seed) return false;
    S.newProjectSeed = null;
    S.padKey = seed.key;
    S.padScale = seed.scale;
    host_module_set_param('key', String(seed.key));
    host_module_set_param('scale', String(seed.scale));
    computePadNoteMap();          /* the pads are built from key+scale */
    return true;
}

export function syncClipsFromDsp() {
    auInStale();                         /* the INPUT banks are the project's: read again */
    prefetchTrackDigests();
    try {
        _syncClipsFromDspInner();
    } finally {
        releaseTrackDigests();
    }
    /* Automation presence: asked ONCE here, when a project's contents arrive,
     * rather than per tick. See ui_automation.mjs — the per-tick drain is gated
     * on it, and a get_param is a quarter of a tick. */
    automationInvalidateMeta();      /* a project load can swap every slot's module */
    automationRefreshPresence();
}

function _syncClipsFromDspInner() {
    for (let t = 0; t < NUM_TRACKS; t++) {
        for (let c = 0; c < NUM_CLIPS; c++) {
            const bulk = dspGet('t' + t + '_c' + c + '_steps');
            if (bulk && bulk.length >= NUM_STEPS) {
                for (let s = 0; s < NUM_STEPS; s++)
                    S.clipSteps[t][c][s] = bulk[s] === '1' ? 1 : 0;
                S.clipNonEmpty[t][c] = clipHasContent(t, c);
            }
            const len = dspGet('t' + t + '_c' + c + '_length');
            if (len !== null && len !== undefined)
                S.clipLength[t][c] = parseInt(len, 10) || 16;
            const ls = dspGet('t' + t + '_c' + c + '_loop_start');
            if (ls !== null && ls !== undefined)
                S.clipLoopStart[t][c] = parseInt(ls, 10) | 0;
            const tpsRaw = dspGet('t' + t + '_c' + c + '_tps');
            if (tpsRaw !== null && tpsRaw !== undefined) {
                const tpsVal = parseInt(tpsRaw, 10);
                S.clipTPS[t][c] = TPS_VALUES.indexOf(tpsVal) >= 0 ? tpsVal : 24;
            }
        }
        const ac2 = dspGet('t' + t + '_active_clip');
        if (ac2 !== null && ac2 !== undefined) {
            S.trackActiveClip[t] = parseInt(ac2, 10) | 0;
            S.lastDspActiveClip[t] = S.trackActiveClip[t];
        }
        const po = dspGet('t' + t + '_pad_octave');
        if (po !== null && po !== undefined) S.padOctave[t] = parseInt(po, 10) | 0;
        readTrackConfig(t);
        /* Aftertouch automation presence, per clip — the AUTOMATION bank's AT
         * row reads it. Was carried by readBankParams(t, 6) until the old
         * CC-lane bank was deleted (P8). */
        for (let c = 0; c < NUM_CLIPS; c++) {
            const _ath0 = dspGet('t' + t + '_c' + c + '_at_has');
            S.clipAtHas[t][c] = (_ath0 !== null && parseInt(_ath0, 10) === 1);
        }
        for (let b = 0; b < 7; b++) readBankParams(t, b);
        readTarpStepVel(t);
        readDrumRepeatRates(t);
        /* Drum track: sync clip content flags and active lane data */
        if (S.trackPadMode[t] === PAD_MODE_DRUM) {
            syncDrumClipContent(t);
            syncDrumLanesMeta(t);
            syncDrumLaneSteps(t, S.activeDrumLane[t]);
            refreshDrumLaneBankParams(t, S.activeDrumLane[t]);
        }
        /* Clamp the visible page into the (possibly non-zero) window so that
         * the step LEDs aren't stuck at absolute page 0 on session load when
         * the active clip has a loop_start > 0. */
        {
            const _ac = S.trackActiveClip[t];
            const _ls = (S.trackPadMode[t] === PAD_MODE_DRUM)
                ? (S.drumLaneLoopStart[t] | 0)
                : (S.clipLoopStart[t][_ac] | 0);
            const _ln = (S.trackPadMode[t] === PAD_MODE_DRUM)
                ? (S.drumLaneLength[t] | 0)
                : (S.clipLength[t][_ac] | 0);
            if (_ln > 0) {
                const _startPage = Math.floor(_ls / 16);
                const _lastPage  = Math.floor((_ls + _ln - 1) / 16);
                if (S.trackCurrentPage[t] < _startPage || S.trackCurrentPage[t] > _lastPage)
                    S.trackCurrentPage[t] = _startPage;
            }
        }
    }
    migrateNoneRoutes();
    /* Every track's route is now known: re-derive the Link Audio rebuild flag.
     * The host's flag belongs to the PREVIOUS project, so invalidate the cache
     * first or an unchanged-looking value would suppress the correcting write.
     * Deliberately no warnIfLinkAudioSystemDisabled() here: invalidating makes
     * this sync's null->1 transition read as "just enabled" even when nothing
     * changed (a project load / full resync of a project that was already
     * routed to Move), which fired the popup on every load. The warning is a
     * response to a USER route change and belongs only at that gesture's own
     * call site in applyTrackConfig(). */
    invalidateLinkAudioRoutingCache();
    syncLinkAudioRoutingFromRoutes(S.trackRoute);
    /* ONE dAVEBOx TRACK PER MOVE INSTRUMENT (Josh, 2026-09-13): a project made
     * before the rule can still hold two tracks on one Move instrument.
     * REPORTED, never repaired — the picker refuses NEW duplicates and shows the
     * owner; re-routing a track on load would be a session to diagnose. */
    for (const [m, owners] of moveInstrDuplicates(S.trackRoute, S.trackChannel))
        console.log('[instr] Move ' + (m + 1) + ' is addressed by tracks ' + owners.map(t => t + 1).join(', ') +
                    ' — they share one bus; the picker will not add a third');
    /* Same reason, one level up: session view caches each track's level so the
     * first knob detent moves from the real value, and that cache belongs to the
     * PREVIOUS project. Drop it rather than re-read 8 levels here — the tick
     * re-seeds lazily, and only for tracks the user can actually see. */
    for (let _t = 0; _t < NUM_TRACKS; _t++) {
        S.sessVolBus[_t] = -1;
        S.sessVolLevel[_t] = -1;
    }

    /* ⚠⚠ dspGetInt, NOT a `!== null && !== undefined` test on the raw string.
     * A zero-byte serve returns "" (only an ERROR returns undefined), "" passed
     * that guard, and `parseInt("", 10) | 0` is 0 — so a failed read of `key`
     * silently rewrote the project to C. See dspGetInt's own note. */
    const kp = dspGetInt('key');
    if (kp !== null) S.padKey   = kp;
    const sp = dspGetInt('scale');
    if (sp !== null) S.padScale = sp;
    /* ...unless this project has never been opened before, in which case it was
     * born in a random key (Josh, 2026-08-24) and the note saying which one is
     * still sitting in its state dir. Applied HERE, right after the reads it
     * overrides, so there is no window where the UI shows A minor and the engine
     * has something else. Consumed once — see consumeNewProjectSeed. */
    consumeNewProjectSeed();
    const lqp = dspGetInt('launch_quant');
    if (lqp !== null) S.launchQuant = lqp;
    /* ⚠ NOT an int: this one is a "1"/"0" flag, so an absent answer must leave
     * the setting alone rather than resolve to false — `"" === "1"` is false,
     * which is a confident NO from a read that never happened. */
    const iqp = dspGetStr('inp_quant');
    if (iqp !== null) S.inpQuant = iqp === '1';
    const micp = dspGetInt('midi_in_channel');
    if (micp !== null) S.midiInChannel = micp;
    const monRaw = dspGetInt('metro_on');
    if (monRaw !== null) {
        S.metronomeOn = monRaw;
        if (S.metronomeOn !== 0) S.metronomeOnLast = S.metronomeOn;
    }
    const mvolRaw = dspGetInt('metro_vol');
    if (mvolRaw !== null) S.metronomeVol = mvolRaw;
    const gkRaw = dspGetInt('groove_kind');
    if (gkRaw !== null) S.grooveKind = gkRaw;
    const gaRaw = dspGetInt('groove_amt');
    if (gaRaw !== null) S.grooveAmt = gaRaw;
    const gtRaw = dspGetInt('groove_timing');
    if (gtRaw !== null) S.grooveTiming = gtRaw;
    const gvRaw = dspGetInt('groove_velocity');
    if (gvRaw !== null) S.grooveVelocity = gvRaw;
    const grRaw = dspGetInt('groove_random');
    if (grRaw !== null) S.grooveRandom = grRaw;
    const gnRaw = dspGet('groove_name');
    if (gnRaw !== null && gnRaw !== undefined) S.grooveName = String(gnRaw);
}

/* Targeted re-sync after undo/redo: re-read only the affected clips rather than all 64.
 * infoStr format: "d t c" (drum) or "m t0 c0 t1 c1 ..." (melodic, 1-16 pairs).
 * Falls back to full syncClipsFromDsp() if infoStr is missing or unparseable. */
/* The Conductor's clip c: its per-track responder bank values (RESP / TIMING /
 * OCT, the CdLk) read into the mirror. GET shapes: _cond_resp / _cond_when =
 * 8-char '0'/'1' strings; _cond_oct = 8 space-separated signed ints. */
export function readConductorClip(ct, c, get = host_module_get_param) {
    const resp = get('t' + ct + '_c' + c + '_cond_resp');
    const when = get('t' + ct + '_c' + c + '_cond_when');
    const oct  = get('t' + ct + '_c' + c + '_cond_oct');
    if (typeof resp === 'string' && resp.length >= NUM_TRACKS)
        for (let k = 0; k < NUM_TRACKS; k++) S.condResp[c][k] = resp.charAt(k) === '1' ? 1 : 0;
    if (typeof when === 'string' && when.length >= NUM_TRACKS)
        for (let k = 0; k < NUM_TRACKS; k++) S.condWhen[c][k] = when.charAt(k) === '1' ? 1 : 0;
    if (typeof oct === 'string' && oct.length > 0) {
        const op = oct.split(' ');
        for (let k = 0; k < NUM_TRACKS && k < op.length; k++) {
            const ov = parseInt(op[k], 10);
            if (!isNaN(ov)) S.condOct[c][k] = ov;
        }
    }
    const lk = get('t' + ct + '_c' + c + '_cond_lock');
    S.condLock[c] = (lk === '1' || lk === 1) ? 1 : 0;
}

export function syncClipsTargeted(infoStr) {
    if (!infoStr) { syncClipsFromDsp(); return; }
    const parts = infoStr.split(' ');
    if (parts.length < 3) { syncClipsFromDsp(); return; }
    const isDrum = parts[0] === 'd';
    let i = 1;
    /* Parse melodic/drum pairs, stopping at any 'DR' token */
    while (i + 1 < parts.length) {
        if (parts[i] === 'DR') break;
        const t = parseInt(parts[i], 10), c = parseInt(parts[i + 1], 10);
        i += 2;
        if (t < 0 || t >= NUM_TRACKS || c < 0 || c >= CLIP_SLOTS || c === NUM_CLIPS) continue;
        if (isDrum) {
            syncDrumClipContent(t);
            syncDrumLanesMeta(t);
            syncDrumLaneSteps(t, S.activeDrumLane[t]);
            refreshDrumLaneBankParams(t, S.activeDrumLane[t]);
        } else {
            const bulk = host_module_get_param('t' + t + '_c' + c + '_steps');
            if (bulk && bulk.length >= NUM_STEPS) {
                for (let s = 0; s < NUM_STEPS; s++)
                    S.clipSteps[t][c][s] = bulk[s] === '1' ? 1 : 0;
                S.clipNonEmpty[t][c] = clipHasContent(t, c);
            }
            const len = host_module_get_param('t' + t + '_c' + c + '_length');
            if (len !== null && len !== undefined) S.clipLength[t][c] = parseInt(len, 10) || 16;
            const tpsRaw = host_module_get_param('t' + t + '_c' + c + '_tps');
            if (tpsRaw !== null && tpsRaw !== undefined) {
                const tpsVal = parseInt(tpsRaw, 10);
                S.clipTPS[t][c] = TPS_VALUES.indexOf(tpsVal) >= 0 ? tpsVal : 24;
            }
            /* ⭐ THE BANK CARD IS REFRESHED HERE — banks 1-4 come back on screen after
             * an undo restore, not just in the DSP. ⚠ It is at the END of this branch,
             * which is easy to miss: on 2026-09-13 I read the first half, concluded the
             * card was never refreshed, and added a DUPLICATE call at the top. Read the
             * whole branch. */
            if (c === S.trackActiveClip[t]) refreshPerClipBankParams(t);
        }
        /* an Audio clip's sample side came back with it (a reload reads as
         * loading, polled until it lands); a Slicer's slot rides every step
         * of its track (a chop edit, a pick, leaving it) — read it again */
        if (isAudioTrack(t)) auRead(t, c);
        else if (isSlicerTrack(t)) auRead(t, AU_SLC);
        /* the Conductor's clip: its responder flags came back too (an Apply
         * Conductor bake had turned them off) */
        if (t === conductorTrackIdx()) readConductorClip(t, c);
        const _ath = host_module_get_param('t' + t + '_c' + c + '_at_has');
        S.clipAtHas[t][c] = (_ath !== null && parseInt(_ath, 10) === 1);
    }
    /* Parse 'DR rowN' tokens — resync drum clip content for all tracks at those rows */
    while (i + 1 < parts.length) {
        if (parts[i] !== 'DR') { i += 2; continue; }
        const rowIdx = parseInt(parts[i + 1], 10);
        i += 2;
        if (rowIdx < 0 || rowIdx >= NUM_CLIPS) continue;
        for (let t2 = 0; t2 < NUM_TRACKS; t2++) {
            syncDrumClipContent(t2);
            if (rowIdx === S.trackActiveClip[t2]) {
                syncDrumLanesMeta(t2);
                syncDrumLaneSteps(t2, S.activeDrumLane[t2]);
                refreshDrumLaneBankParams(t2, S.activeDrumLane[t2]);
            }
        }
    }
    S.screenDirty = true;
}

export function syncMuteSoloFromDsp() {
    const muteStr = host_module_get_param('mute_state');
    const soloStr = host_module_get_param('solo_state');
    if (muteStr) for (let _t = 0; _t < NUM_TRACKS; _t++) S.trackMuted[_t]  = muteStr[_t]  === '1';
    if (soloStr) for (let _t = 0; _t < NUM_TRACKS; _t++) S.trackSoloed[_t] = soloStr[_t] === '1';
    for (let _n = 0; _n < 16; _n++) {
        const snap = host_module_get_param('snap_' + _n);
        if (snap && snap.length >= 17) {
            S.snapshots[_n] = {
                mute: Array.from(snap.substring(0, 8)).map(function(c) { return c === '1'; }),
                solo: Array.from(snap.substring(9, 17)).map(function(c) { return c === '1'; })
            };
        } else {
            S.snapshots[_n] = null;
        }
    }
    const saRaw = host_module_get_param('scale_aware');
    if (saRaw !== null && saRaw !== undefined) S.scaleAware = saRaw === '1' ? 1 : 0;
    S.screenDirty = true;
}

/* True when the track's currently-focused clip has NO note/hit data.
 * Note data only — CC-lane automation does not count (a CC-only clip is
 * "empty" here). Used to gate implicit focused-clip auto-launch so a clip the
 * user intentionally left off is not re-activated by scrolling / transport
 * start. */
export function _focusedClipIsEmpty(t) {
    return _clipIsEmpty(t, S.trackActiveClip[t]);
}

/* Universal unlatch sweep — clears Rpt1, Rpt2 latched lanes, and TARP latch
 * chip on every track. Called from both branches of the Delete+Play
 * handler so the gesture leaves UI mirrors and audio in agreement
 * regardless of transport state. DSP-side, tN_tarp_latch=0 invokes
 * tarp_drop_latched()→tarp_silence() to clear held-buffer entries and
 * cancel any sounding TARP note. */
export function unlatchAllTracks() {
    for (let t = 0; t < NUM_TRACKS; t++) {
        if (S.drumRepeatLatched[t]) {
            S.drumRepeatLatched[t] = false;
            S.drumRepeatHeldPad[t] = -1;
            S.drumRepeatHeldPadsStack[t].length = 0;
            S.pendingDefaultSetParams.push({ key: 't' + t + '_drum_repeat_stop', val: '1' });
        }
        if (S.drumRepeat2LatchedLanes[t].size > 0) {
            S.drumRepeat2LatchedLanes[t].forEach(function(lane) {
                S.pendingDefaultSetParams.push({ key: 't' + t + '_drum_repeat2_lane_off', val: String(lane) });
            });
            S.drumRepeat2LatchedLanes[t].clear();
        }
        if (S.bankParams[t] && S.bankParams[t][5] && S.bankParams[t][5][7]) {
            S.bankParams[t][5][7] = 0;
            S.pendingDefaultSetParams.push({ key: 't' + t + '_tarp_latch', val: '0' });
        }
    }
}
