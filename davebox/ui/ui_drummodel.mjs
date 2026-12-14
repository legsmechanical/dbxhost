/* ui_drummodel.mjs
 * Drum-lane / pad-map data model: pad-note-map computation (both drum and
 * melodic layouts), the pad-dispatch mute gate, and drum-lane state sync
 * (steps, per-lane metadata, active lane/perform-mode/page setters, clip
 * content flags, Repeat Groove state). S stays shared via ui_state.mjs.
 * Extracted from ui.js (Phase 5 of the modularity refactor, module 2).
 */

import { S } from './ui_state.mjs';
import { PAD_MODE_DRUM, PAD_MODE_MELODIC_SCALE, PAD_MODE_AUDIO, padSampled, DRUM_LANES, DRUM_BASE_NOTE, NUM_CLIPS } from './ui_constants.mjs';
import { auInfo, auClipOf, auPadToSlice, auLazyOpen, auIsSlice, AU_NOTE_BASE } from './ui_audio.mjs';
import { SCALE_INTERVALS } from './ui_pure.mjs';
import { dspGet } from './ui_dsp_get.mjs';
import { chordLayoutOn, fillChordPadMap, padToken } from './ui_chord_pads.mjs';
import { customLayoutOn, fillCustomPadMap, padOctShift } from './ui_custom_chords.mjs';
import { songPadsTaken } from './ui_song.mjs';
import { miActive } from './ui_midi_import.mjs';
import { fillGridPadMap, padModeCfg, INSTR_BASS } from './ui_pad_mode.mjs';

/* PHASE-1: helper for the pad-dispatch mute condition. Modal sources:
 * - sessionView                 — pads launch clips
 * - button-helds (Shift/Delete/Copy/Mute/Capture/Loop) — pads are shortcuts
 * - tapTempoOpen                — pads are tap input
 * - ARP step-edit pad mode      — K5 held in SEQ ARP (bank 4) or TRACK ARP
 *                                  (bank 5) with steps mode != Off; pads edit
 *                                  step velocity, not play notes
 * globalMenuOpen is NOT in this list — pads should still play notes in
 * track view while the menu is open (user confirmed 2026-05-17). */
export function _padDispatchMutedNow() {
    if (S.sessionView) return true;
    /* The SET MANAGER owns the pads while it is up — they are project
     * buttons, not notes, so the DSP must see all-0xFF or every tap sounds
     * the loaded project's instrument underneath (the modal gate in ui.js
     * only stops the JS side). Recomputed at picker open/close. */
    if (S.projectPadPicker) return true;
    /* The bank pad map owns the pads while the jog is held — same reason. */
    if (S.bankMapUp) return true;
    /* A held step on the song screen, or a song dialog: the same. */
    if (songPadsTaken()) return true;
    /* The Chord layout's explainer is NOT listed: the pads play under it. */
    /* captureHeld no longer mutes pads: the Capture+pad lane-select gesture
     * was removed (Capture is capture-only); Capture+scene is Session View,
     * where the sessionView check above already mutes. */
    if (S.shiftHeld || S.deleteHeld || S.muteHeld || S.copyHeld
        || S.loopHeld || S.tapTempoOpen) return true;
    if ((S.activeBank === 4 || S.activeBank === 5)
        && S.knobTouched === 4
        && S.bankParams[S.activeTrack]
        && ((S.bankParams[S.activeTrack][S.activeBank] || [])[4] | 0) !== 0) return true;
    /* Arp Steps overlay: pads are the persistent vel-level editor, not playable. */
    if (S.stepIntervalMode && (S.activeBank === 4 || S.activeBank === 5)) return true;
    return false;
}

/* The checksum the engine answers for get_param padmap_sig, over a padmap
 * payload's 32 pad tokens ("p" or "p+p+p"). Same arithmetic as seq8.c. */
export function padmapSig(payload) {
    const toks = String(payload).split(' ');
    let h = 0;
    for (let i = 0; i < 32; i++) {
        const tok = toks[i] || '255';
        for (const n of tok.split('+')) h = ((h * 31 + ((Number(n) & 0xFF) + 1)) & 0x7fffffff);
        h = ((h * 31 + 1000) & 0x7fffffff);
    }
    return h;
}

/* The Piano layout's rows, in semitones above C: the white keys, and each
 * black key over the white key to its right (C# over D); -1 = no key. */
const PIANO_WHITE = [0, 2, 4, 5, 7, 9, 11, 12];
const PIANO_BLACK = [-1, 1, 3, -1, 6, 8, 10, -1];
/* A Keys track on the Piano layout (and not on Chord or Custom, which win). */
export function pianoLayoutOn(t) {
    return !!S.padLayoutPiano[t] && S.trackPadMode[t] === PAD_MODE_MELODIC_SCALE && !chordLayoutOn(t) &&
        !customLayoutOn(t);
}

export function computePadNoteMap() {
    const t = S.activeTrack;
    for (let i = 0; i < 32; i++) S.padChordMap[i] = null;
    if (padSampled(S.trackPadMode[t])) {
        /* AUDIO / SLICER (ui_audio): a Slicer — every pad is a chop of the pad page
         * showing (in the track's PAD MODE Layout), its note AU_NOTE_BASE +
         * chop, never a chord; pads past the chop count are silent. Loop mode,
         * and while a Lazy chop cuts, no pad plays (they show / cut). */
        const i0 = auInfo(t, auClipOf(t));
        const slice = auIsSlice(i0) && !auLazyOpen();
        for (let i = 0; i < 32; i++) {
            const k = auPadToSlice(i, t);
            S.padNoteMap[i] = (slice && k < i0.n) ? (AU_NOTE_BASE + k) & 0xFF : 0xFF;
        }
    } else if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        /* Drum mode: left half (cols 0-3) maps to drum lanes via drumPadToLane;
         * right half (cols 4-7) is velocity zones (no note dispatch).
         * For each pad we store the corresponding lane's note (the track's), or 0xFF
         * for velocity-zone slots so DSP on_midi skips dispatch (JS still
         * handles vel-zone arming as state, independent of note routing). */
        const page = S.drumLanePage[t] | 0;
        /* Move co-run: the left-column lane pads are sounded + cell-selected by the
         * plain pad-on injected to Move (in _onPadPress). Map them to 0xFF too so the
         * DSP on_midi handler skips its own sound — otherwise we'd get a double hit
         * (DSP-routed Move drum + the injected pad). Right-column vel-zone pads stay
         * 0xFF as always (JS handles them; no inject, so no double). */
        const coRunSilentLeft = (S.moveCoRunTrack >= 0);
        for (let i = 0; i < 32; i++) {
            const col = i % 8;
            if (col >= 4) { S.padNoteMap[i] = 0xFF; continue; }
            if (coRunSilentLeft) { S.padNoteMap[i] = 0xFF; continue; }
            const row = Math.floor(i / 8);
            const lane = page * 16 + row * 4 + col;
            const note = (lane >= 0 && lane < DRUM_LANES)
                ? ((S.drumLaneNote[t][lane] | 0) || (DRUM_BASE_NOTE + lane))
                : 0xFF;
            S.padNoteMap[i] = note & 0xFF;
        }
    } else {
        /* While a transpose preview is armed, lay the pads out for the CANDIDATE
         * key/scale (committed padKey/padScale stay put until commit). */
        const effKey   = S.xposePrevKey   !== null ? S.xposePrevKey   : S.padKey;
        const effScale = S.xposePrevScale !== null ? S.xposePrevScale : S.padScale;
        const root = S.padOctave[t] * 12 + effKey;
        const intervals = SCALE_INTERVALS[effScale] || SCALE_INTERVALS[0];
        S.padScaleSet.clear();
        for (let i = 0; i < intervals.length; i++) S.padScaleSet.add(intervals[i]);
        if (chordLayoutOn(t)) {
            /* The Chord layout: slots, modifiers, strum and scale rows
             * (ui_chord_pads.mjs). Slot pads carry whole chords. */
            fillChordPadMap(t, effKey, effScale);
        } else if (customLayoutOn(t)) {
            /* The Custom layout: the user's chords on the bottom row, the
             * Scale layout on the other three (ui_custom_chords.mjs). */
            fillCustomPadMap(t, effKey, effScale);
        } else if (pianoLayoutOn(t)) {
            /* The Piano layout (Josh, 2026-09-26: "lays the pads out like to 2
             * piano octaves. Top 2 pad rows are higher octave, bottom two are
             * lower"): each octave is a white row C D E F G A B C with its
             * black row above, each black key over the white key to its right
             * ("between the whites"); no black key there → a dark, silent pad.
             * Always from C — a keyboard, not a scale. */
            const base = S.padOctave[t] * 12;
            const pc = padModeCfg(t).piano;
            if (pc.instr === INSTR_BASS) {
                /* Instrument: Bass (Josh, 2026-10-22) — four strings, E A D G
                 * from the bottom row up, the open string and seven frets
                 * across; one Oct / Semi for the whole neck. The low E sits
                 * under the Piano's C. */
                const e = base - 8 + (pc.bassOct | 0) * 12 + (pc.bassSemi | 0);
                for (let i = 0; i < 32; i++) {
                    const p = e + Math.floor(i / 8) * 5 + (i % 8);
                    S.padNoteMap[i] = (p < 0 || p > 127) ? 0xFF : p;
                }
            } else {
                /* Zone A (the bottom two rows) and zone B (the top two) each
                 * take their own octave and Transpose (Pad Mode bank). */
                for (let i = 0; i < 32; i++) {
                    const col = i % 8;
                    const row = Math.floor(i / 8);
                    const st = (row & 1) ? PIANO_BLACK[col] : PIANO_WHITE[col];
                    const sh = row >= 2 ? 12 + (pc.octB | 0) * 12 + (pc.semiB | 0) : (pc.octA | 0) * 12 + (pc.semiA | 0);
                    const p = st < 0 ? -1 : base + sh + st;
                    S.padNoteMap[i] = (p < 0 || p > 127) ? 0xFF : p;
                }
            }
        } else {
            /* Scale / Chrom, split into halves or not, each half with its own
             * octave and start (the PADMODE bank, ui_pad_mode.mjs). Pads whose
             * pitch leaves 0..127 get the 0xFF sentinel (clamping made several
             * pads share a note, so pressing one lit them all). */
            fillGridPadMap(t, root, intervals, !!S.padLayoutChromatic[t]);
        }
    }
    /* Phase 1: push the resolved active-track map to DSP for audio-thread
     * inbound. DSP only ever indexes pad_note_map[inst->active_track], so
     * pushing the one active track's map on every recompute is sufficient.
     * Dormant until the capability gate flips dsp_inbound_enabled in
     * piece 3. */
    /* The DSP padmap handler sets inst->dsp_inbound_enabled, which gates its
     * on_midi dispatch. */
    if (S.dspInboundEnabled) {
        /* JS dispatch today adds S.trackOctave * 12 at the pad-press site
         * (lines ~6838, ~6909). Phase 1's on_midi reads pad_note_map as-is,
         * so we bake the runtime octave offset into the pushed payload while
         * leaving S.padNoteMap itself unshifted (the stock-Schwung fallback
         * path still adds the offset at dispatch). Drum tracks ignore the
         * offset (lane notes are the track's). Session View: pads launch
         * clips — emit all-0xFF so DSP on_midi skips dispatch. Track-view
         * re-entry triggers another computePadNoteMap() in tick(). */
        /* PHASE-1: pad dispatch is muted while a modal gesture owns the pad
         * surface. DSP on_midi skips 0xFF entries, so pushing all-0xFF
         * suppresses note dispatch without changing on_midi code. State
         * sources: button-held modifiers (covered by explicit hooks in
         * _onCC_buttons for zero-latency), dialogs (covered by the
         * tick()-time muted-edge detector below). See
         * [[project-modal-pad-interception-regression]]. */
        const padDispatchMuted = _padDispatchMutedNow();
        const isDrum = S.trackPadMode[t] === PAD_MODE_DRUM;
        let payload = '';
        for (let i = 0; i < 32; i++) {
            /* Per pad: the Custom layout's chord row has an octave of its own.
             * An Audio track's note is a SLICE (36 + slice): no octave — a
             * track octave left on it sent every pad past the slices, and
             * the pads went silent (found by Josh on the device). */
            const octShift = (isDrum || padSampled(S.trackPadMode[t])) ? 0 : padOctShift(t, i);
            let out;
            if (padDispatchMuted && S.sessionView) {
                out = 0xFF;
            } else if (S.padChordMap[i]) {
                out = padToken(i, octShift);      /* a Chord-layout slot: "p+p+p" */
            } else if (padDispatchMuted) {
                const p = S.padNoteMap[i];
                out = (p === 0xFF) ? 0xFF : Math.max(0, Math.min(127, p + octShift));
            } else {
                const p = S.padNoteMap[i];
                out = (p === 0xFF) ? 0xFF : Math.max(0, Math.min(127, p + octShift));
            }
            payload += (i ? ' ' : '') + out;
        }
        /* The tN_padmap key encodes the active track index — DSP's
         * tN_padmap handler updates inst->active_track + dsp_inbound_enabled
         * from it. (Riding the padmap keeps these ATOMIC with the pad
         * payload; P6 audit 2026-08-09 — the host does NOT drop global
         * keys, the old claim was a misdiagnosis of the single-slot
         * mailbox last-write-wins race.)
         *
        /* 33rd token = pad-dispatch-muted flag. While set, DSP on_midi skips
         * drum_pad_event (Rpt1/Rpt2 rate-pad + vel-zone handling) on top of
         * the existing pad_note_map=0xFF mute. Fixes Shift+bottom-row track
         * shortcut leaking into Rpt1/Rpt2 latch on the prior active track. */
        payload += ' ' + (padDispatchMuted ? 1 : 0);
        payload += ' ' + (S.deleteHeld ? 1 : 0);
        /* 35th token = corun_left_silent. When this (drum) track's left-column
         * lane pads are intentionally mapped to 0xFF for Move-native co-run
         * (so DSP on_midi skips them — Move plays the injected pad), tell DSP
         * so it excludes these benign 0xFF presses from the pad-drop
         * diagnostic. Mirrors coRunSilentLeft in computePadNoteMap. */
        payload += ' ' + ((isDrum && S.moveCoRunTrack >= 0) ? 1 : 0);
        /* 36th token: the MIDI browser owns a drum track's right-hand pads
         * (a file's sounds) — the engine gives them no velocity zone, Note
         * Repeat or hit, and the lane pads keep playing (Josh, 2026-09-23: they
         * "don't actually trigger" under a full mute). */
        payload += ' ' + ((isDrum && miActive()) ? 1 : 0);
        host_module_set_param('t' + t + '_padmap', payload);
        S.lastPushedMuted = padDispatchMuted;
        S.lastPadmapSig = padmapSig(payload);
    }
}

/* Drum helpers --------------------------------------------------------------- */

/** Sync one drum lane's step data and length from DSP. */
export function syncDrumLaneSteps(t, l) {
    const raw = dspGet('t' + t + '_l' + l + '_steps');
    if (raw) {
        for (let s = 0; s < 256; s++) S.drumLaneSteps[t][l][s] = raw[s] || '0';
        S.drumLaneHasNotes[t][l] = raw.indexOf('1') >= 0;
    }
    if (l === S.activeDrumLane[t]) {
        const lenRaw = dspGet('t' + t + '_l' + l + '_length');
        if (lenRaw !== null) S.drumLaneLength[t] = parseInt(lenRaw, 10) || 16;
        const lsRaw = dspGet('t' + t + '_l' + l + '_loop_start');
        if (lsRaw !== null) S.drumLaneLoopStart[t] = parseInt(lsRaw, 10) | 0;
        const lsPage = Math.floor(S.drumLaneLoopStart[t] / 16);
        const winPages = Math.max(1, Math.ceil(S.drumLaneLength[t] / 16));
        if (S.drumStepPage[t] < lsPage) S.drumStepPage[t] = lsPage;
        else if (S.drumStepPage[t] > lsPage + winPages - 1) S.drumStepPage[t] = lsPage + winPages - 1;
        const tpsRaw = dspGet('t' + t + '_l' + l + '_tps');
        if (tpsRaw !== null) S.drumLaneTPS[t] = parseInt(tpsRaw, 10) || 24;
    }
}

/** Sync lane notes (the track's, the same on every clip) and hit-presence (the
 * active clip's) for all lanes of track t.
 * One batched get_param ("tN_drum_meta") instead of 2×32+2 individual calls —
 * each get_param round-trips the SPI RT thread, and this runs on every drum
 * clip switch, so the old 66-call burst hitched playback (density-independent:
 * it reads all 32 lanes regardless of content). Format:
 * "note0 nc0 note1 nc1 ... note31 nc31 mute solo". */
export function syncDrumLanesMeta(t) {
    const raw = dspGet('t' + t + '_drum_meta');
    if (!raw) return;
    const v = raw.split(' ');
    if (v.length < DRUM_LANES * 2 + 2) return;
    for (let l = 0; l < DRUM_LANES; l++) {
        const note = parseInt(v[l * 2], 10);
        S.drumLaneNote[t][l] = (note >= 0) ? note : (DRUM_BASE_NOTE + l);
        S.drumLaneHasNotes[t][l] = v[l * 2 + 1] === '1';
    }
    S.drumLaneMute[t] = parseInt(v[DRUM_LANES * 2], 10) >>> 0;
    S.drumLaneSolo[t] = parseInt(v[DRUM_LANES * 2 + 1], 10) >>> 0;
}


/* Bundle 2A: single setter for S.activeDrumLane that also pushes the
 * value to DSP via tN_active_drum_lane so on_midi.drum_pad_event can
 * fire vel-pad preview at the active lane's note. Replaces every direct
 * S.activeDrumLane[t] = X write site. PHASE-1: remove the set_param push
 * (and revert to direct writes) when patches are upstreamed and the JS
 * input path is deleted. */
export function setActiveDrumLane(t, lane) {
    if (S.activeDrumLane[t] === lane) return;
    /* NB: written via array-ref alias so a future `replace_all` on the
     * pattern `S.activeDrumLane[t] = lane;` can't accidentally turn this
     * line into a recursive call to setActiveDrumLane (which is what
     * happened on the first 2A deploy — stack overflow on init). */
    const arr = S.activeDrumLane;
    arr[t] = lane;
    host_module_set_param('t' + t + '_active_drum_lane', String(lane));
}

/* Bundle 2A: single setter for S.drumPerformMode that also pushes the
 * value to DSP via tN_drum_perform_mode so on_midi.drum_pad_event can
 * gate the vel-zone preview branch correctly (Rpt modes skip the
 * preview; only NORMAL fires it). Same array-ref-alias pattern as
 * setActiveDrumLane to avoid replace_all self-recursion. */
export function setDrumPerformMode(t, mode) {
    if (S.drumPerformMode[t] === mode) return;
    const arrPm = S.drumPerformMode;
    arrPm[t] = mode;
    host_module_set_param('t' + t + '_drum_perform_mode', String(mode));
}

/* Bundle 2C-Rpt2: single setter for S.drumLanePage that also pushes the
 * value to DSP via tN_drum_lane_page so on_midi.drum_pad_event can
 * translate left-half padIdx → absolute drum lane index (Rpt2 lane-pad
 * classification + Rpt1 lane-swap-while-holding). Same array-ref-alias
 * pattern as setActiveDrumLane to avoid replace_all self-recursion. */
export function setDrumLanePage(t, page) {
    if (S.drumLanePage[t] === page) return;
    const arrLp = S.drumLanePage;
    arrLp[t] = page;
    host_module_set_param('t' + t + '_drum_lane_page', String(page));
}

/** Sync S.drumClipNonEmpty[t] for all clips — called on track switch and state load. */
export function syncDrumClipContent(t) {
    for (let c = 0; c < NUM_CLIPS; c++) {
        const raw = dspGet('t' + t + '_c' + c + '_drum_has_content');
        S.drumClipNonEmpty[t][c] = raw === '1';
    }
}

export function syncDrumRepeatState(t, lane) {
    const raw = dspGet('t' + t + '_l' + lane + '_repeat_state');
    if (!raw) return;
    const v = raw.split(' ');
    if (v.length < 18) return;
    S.drumRepeatGate[t][lane] = parseInt(v[0], 10) & 0xFF;
    for (let s = 0; s < 8; s++) S.drumRepeatVelScale[t][lane][s] = parseInt(v[1 + s], 10) | 0;
    for (let s = 0; s < 8; s++) S.drumRepeatNudge[t][lane][s]    = parseInt(v[9 + s], 10) | 0;
    if (v.length >= 19) S.drumRepeatGateLen[t][lane] = parseInt(v[18], 10) || 8;
}
