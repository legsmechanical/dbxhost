/* ui_render.mjs
 * All OLED drawing: bank-header chrome, step-edit formatters, session
 * overview grid, Performance Mode screen, and the top-level drawUI dispatch
 * (the main per-tick render entry, including the drum position bar). Pure
 * S-state -> pixel-API translation; no input handling.
 * Extracted from ui.js (Phase 5 of the modularity refactor, module 5, final).
 */

import { drawSongScreen, drawSongModal, songModalUp, songClipEdLabel, songClipEdTrackMark } from './ui_song.mjs';
import { songFrameBegin, songFrameEnd } from './ui_song_frame.mjs';
import { inputBankCells, drawInputMeter } from './ui_audio_input.mjs';
import { auRecTag, auRecDrawModal, auRecBarText } from './ui_audio_rec.mjs';
import { lowBatteryUp, lowBatteryLines } from './ui_battery.mjs';
import { S, PERF_FACTORY_PRESETS, stepRevealAvailable, stepHoldEstablished, loopViewActive, knobAltOn } from './ui_state.mjs';
import { seqFollowOn, cardHoldShows } from './ui_prefs.mjs';
import { drawDaveBox, drawBannerDave, BANNER_H, drawDaveLoading } from './ui_daves.mjs';
import { devSnapOpen, devSnapHints, devSnapTitle } from './ui_devsnap.mjs';
/* ui_engine imports only `os`, so this edge creates no cycle. */
import { SESS_KNOB_MODES, SESS_COMP_MODE, sessModeIsEq, sessLevelReal, engineLoadedModule, engineGeneratorName, faderGainToTravel} from './ui_engine.mjs';
import { stripCell, STRIP_SPECS } from './ui_strip.mjs';
import { nowMs } from './ui_clock.mjs';
import { drawStripEqCard } from './ui_strip_render.mjs';
import { instrValueFor } from './ui_dsp_bridge.mjs';
import { fontPrint4x5, fontWidth4x5, fit4x5 } from './ui_fonts_pp.mjs';
import { chordLabel, noteNames, noteLabel, heldInputNotes, keyUsesFlats, keyRootName, fitHeldLabel } from './ui_chord.mjs';
import { chordIndicator, chordEditSlot, chordSlotCells } from './ui_chord_pads.mjs';
import { padModeBankCells, customCardSlot, customCardCells } from './ui_pad_mode.mjs';
import { triggerPhase } from './ui_trigger.mjs';
import { LGTO_KNOB, CROP_KNOB, ALL_LANES_CROP_KNOB, IMPORT_KNOB, arpStepsBank } from './ui_constants.mjs';
import { miActive, miRender } from './ui_midi_import.mjs';
import { moduleIdOf } from './ui_discover.mjs';
import { schSlotForTrack } from './ui_corun.mjs';
import {
    BANKS, BANK_RESPONDER, BANK_OCTAVE, BANK_WHEN, BANK_SOUND, BANK_STEP, BANK_MACROS, BANK_AUTOMATION, BANK_CHORD, BANK_CONFIG,
    INSTR_SCHWUNG, INSTR_MOVE_MAX, INSTR_MIDI_CH, INSTR_TRACK, INSTR_CONDUCT, INSTR_AUDIO, INSTR_SLICER,
    NOTE_KEYS, NUM_CLIPS, NUM_STEPS, NUM_TRACKS, PAD_MODE_CONDUCT, PAD_MODE_DRUM,
    SCALE_DISPLAY, SCENE_LETTERS, clipLetter, TPS_VALUES, STEP_ITER_LIST,
    col4, col5,
    fmtSign, fmtStretch, fmtLen, fmtRes, fmtPct, fmtBool, fmtGateMod,
    fmtArpRate, fmtVelOverride, fmtPlayDir, fmtRevStyle,
    fmtDly, fmtArpStyle, fmtArpSteps, fmtDiq, fmtPlain, fmtLgto, fmtCrop, fmtImport, fmtPitchRnd
} from './ui_constants.mjs';
import { drawAutoMarkAt,
    drawKitHeader, drawKitTouchedHeader, drawKitPageBar, drawKitBankHeader, kitBankGlyphWidth,
    kitUseLayout, kitStackBox, drawKitStackedList, drawKitCrumbs,
    drawKitCells, drawKitEnumOverlay, drawKitValueOverlay, drawKitListOverlay,
    drawVFader, mvPrint, mvWidth, rectOutline, plotLine,
    drawLevelCard, drawKitBackdropDim, drawKitBankMap,
    pf3Print, pf3Width, drawArcKnobAt, hdrPrint, hdrWidth, bigPrint, bigWidth, bigFit,
    MV_ROW0_Y, MV_ROW1_Y, MV_LBL1_Y, MV_LBL_H, MV_CELL_W, MV_KH, MV_BIG_H, MV_ZOOM_X, MV_ZOOM_Y, MV_ZOOM_W, MV_ZOOM_H,
    drawKitHintRow, enumOverlayWouldDraw, MV_FOOTER_Y, MV_BAR_Y,
    drawKitBigValue, drawKitPrompt, drawKitChip, kitChipWidth, drawBrackets, kitLaneFocusRowReset, drawKitList,
    kitHudTap,
} from './ui_movy.mjs';
import {
    drawGlobalMenu, drawStateWipeConfirm, drawExitConfirm, drawTypeChangeConfirm, drawModuleSwapConfirm, drawRecordBlockedDialog, drawBpmMoveInfo,
    drawConvertToDrumConfirm, drawConvertToConductConfirm, drawMenuInfo,
    drawMacroClearConfirm, drawBakeConfirm, drawSnapshotPicker,
    drawBakeSceneConfirm, drawXposeConfirm,
    drawProjectPadPicker,
    drawProjectOpenFailed,
    drawProjectListFailed,
    drawTemplateManager, templateTextEntryUp,
} from './ui_dialogs.mjs';
import { isBooleanPair } from './ui_cells.mjs';
import { ensureGlobalMenuFresh } from './ui_menu.mjs';
import { bankCyclePos, bankCycleForMode, bankListForMode, bankIsDoor, bankWalkCategoriesForMode, bankCategoriesForMode, bankDisplayName,
    bankPadMapForMode, bankMapJoins, SESS_PAD_MAP } from './ui_pure.mjs';
import { syncDrumRepeatState } from './ui_drummodel.mjs';
import {
    effectiveClip,
    bankHasAltParams, altIndicatorActive, autoLanePlayStep
} from './ui_leds.mjs';
import { soundRender, renderTrackGatewayCard, renderConfigCardPeek, renderMacrosPeek } from './ui_sound.mjs';
import { drawAutomationBankBody, autoBankMenuOpen, autoMenuUp, autoHoldJumpActive, autoHoldJumpStep, autoLaneFocus, autoHeldValue, autoMapEditorComp, autoMapMarkedBank,
         autoOpsOpen, drawAutomationOpsGraph, drawLaneFocusOverlay } from './ui_automation_bank.mjs';
import { automationStateFor, autoShiftHint, heldStepHints } from './ui_automation.mjs';
import { seqAutoTargetForKnob, fmtInstr, BANK_REMIX, BANK_INPUT, PAD_MODE_AUDIO } from './ui_constants.mjs';
import { sessStripTargets } from './ui_engine.mjs';
import { registerRingCells, knobRingNorm } from './ui_knob_leds.mjs';
import { drawSampleMenu, drawResampleOptions } from './ui_resample.mjs';
import { isSampledTrack, audioSliceMode, auClipOf, auInfo, auSampleName, auWaveColumns, auMarks,
         auPos, auLazyState, auSelSlice, auSampleP2Cells, AU_P2_TEMPO, AU_P2_BARS, AU_P2_OFFSET, auOffsetText, auClipWaveKnob, bankAutoTarget, auSamplePageCells, auSampleFieldCell, auSampleWaveKnob, AU_SAMPLE_PAGES, auPanelCells, auPanelTitle, auPanelPages, auLoopBankCells, rmxBankCells, rmxPresetLongName, rmxOrderMoved, RMX_CHOPS, rmxChopIndex, knobAltOnTrack, auAltBit,
         auPadModeCells, AU_NOTE_BASE,
         auFmtTime, auEnd, auPlayedEnd, auBpm, auFpt, auLenTicks, auOffsetFrame, auIsFree, auSpeedText, auBarsText, auBarsOf, isSlicerTrack, auIsSlice, auIsLoop, AU_LAZY_ARMED, AU_LAZY_RUN, AU_EVEN_MAX } from './ui_audio.mjs';
import { auEdHome, auWaveSub, auWaveView, auPickRows, isSlicerEd, slcPageCells, slcStripView, slcWaveKnob, SLC_STRIP_W } from './ui_audio_editor.mjs';
import { drawAudioAsk } from './ui_dialogs.mjs';
import { drawAudioChooser } from './ui_audio_chooser.mjs';
import { hudScreen, hudLayer, hudFrameOpen, hudFrameScreen, hudBodyToKnobs, hudKnobsToBody, hudFrameKnobs } from './hud/hud_frame.mjs';
import { describeLayer } from './hud/contrib/layer.mjs';
import { hudFrameStart, hudFrameFinish } from './hud/hud_publish.mjs';

/* ---- AUDIO: the waveform (ui_audio) ----
 * The clip's sample in a rect: its body, every slice start a dotted tick,
 * the selected slice bracketed (its start and its end), Start..End's outside
 * hatched off, the playhead a solid line, the editor's cursor a line with a
 * notch. Marks are drawn in both inks (a dotted mark alternates white and
 * black, a solid one is edged in black) so they read over a loud passage as
 * well as a quiet one (found on the device). `A`/`B` = the frames shown
 * (default the whole sample). */
function drawAudioWave(t, c, x, y, w, h, opts) {
    const o = opts || {};
    const i = auInfo(t, c);
    const fr = i.nframes | 0;
    const A = o.A != null ? o.A : 0, B = o.B != null ? o.B : fr;
    /* The audio in its own order, always: Offset turns the clip, never the
     * waveform (Josh, 2026-11-13: "offset shouldn't reorder the wave in
     * track overview"; it rotated since 2026-10-30) — it is the point the
     * clip plays from, marked and rested on by the playhead (below) */
    const ofr = (o.clipTime || o.offset || o.restAt) ? auOffsetFrame(t, c, i) : -1;
    /* a view running past the file's end (SAMPLE's clip window when the Length
     * outlasts the sample) is empty there: only the columns inside are read —
     * and in the clip's time, past a Loop clip's End too (silent there) */
    /* `edges` (SAMPLE's editor): the file runs on past End, dithered with
     * the rest outside Start..End, for reference (Josh, 2026-11-13: "we need
     * it for reverence. maybe dither it outside of start/end and add
     * start/end vertical lines on the waveform") */
    const fe = o.clipTime && auIsLoop(i) && i.cut > 0 && !o.edges ? Math.min(fr, i.cut) : fr;
    const colsFor = (n, a, b) => {
        const nIn = b > fe ? Math.max(0, Math.min(n, Math.floor((fe - a) / (b - a) * n))) : n;
        const cc = nIn > 0 ? auWaveColumns(t, c, nIn, a, Math.min(b, fe)) : [];
        return cc ? Array.from({ length: n }, (_, k) => (k < nIn ? cc[k] : null)) : null;   /* null: past the file, empty */
    };
    let wIn = w, cols = null;
    if (fr) {
        wIn = B > fe ? Math.max(0, Math.min(w, Math.floor((fe - A) / (B - A) * w))) : w;
        cols = wIn > 0 ? auWaveColumns(t, c, wIn, A, Math.min(B, fe)) : [];
    }
    if (cols) wIn = Math.min(w, cols.length);
    /* the Screen view's copy never breaks the OLED's drawing */
    if (hudFrameOpen()) {
        try {
            /* the playhead too, where the OLED draws it below (Josh, 2026-11-09:
             * "waveforms in audio track overview should have playhead") */
            const pp = auPos();
            const rest = (!S.playing || !S.trackClipPlaying[t]) ? ofr : -1;
            const ho = (pp.t === t && pp.on) ? Object.assign({}, o, { playAt: pp.frame }) : rest >= 0 ? Object.assign({}, o, { playAt: rest }) : o;
            kitHudTap('Wave', hudWaveOf(t, c, i, A, B, cols, ho));
        } catch (e) { /* skip this frame's wave */ }
    }
    const mid = y + Math.floor(h / 2);
    const fx = (f) => x + Math.floor((f - A) / (B - A) * w);
    const inView = (px) => px >= x && px < x + w;
    if (!cols) {
        const msg = i.state === 1 ? 'LOADING' : i.name ? '' : 'NO SAMPLE';
        if (msg) ovwPrint(x + Math.floor((w - ovwWidth(msg)) / 2), mid - 2, msg, 1);
        else fill_rect(x, mid, w, 1, 1);
        return;
    }
    /* `gain` (dB): drawn as it will play, the loudest at the frame's edge */
    const g = o.gain ? Math.pow(10, o.gain / 20) : 1;
    for (let k = 0; k < wIn; k++) {
        if (cols[k] == null) continue;
        const hh = Math.max(0, Math.min(Math.floor((h - 1) / 2), Math.round(cols[k] * g * (h - 1) / 2)));
        fill_rect(x + k, mid - hh, 1, hh * 2 + 1, 1);
    }
    /* outside Start..End (a Slicer's Trim screen: its two handles): hatched off */
    const rs = o.trim ? o.trim[0] : i.rstart, re = o.trim ? o.trim[1] : o.edges && auIsLoop(i) ? auPlayedEnd(t, c, i) : auEnd(i);
    for (let k = 0; k < w; k++) {
        const f = A + (B - A) * (k + 0.5) / w;
        if (f < rs || f > re) for (let j = y; j < y + h; j++) if (((k + j) & 1) === 0) set_pixel(x + k, j, 0);
    }
    if (o.edges) {
        /* Start and End: a line each, edged in black to read over the audio */
        const ln = (f) => {
            const px = x + Math.floor((f - A) / (B - A) * w + 1e-6);
            if (px >= x && px < x + w) { fill_rect(px - 1, y, 3, h, 0); fill_rect(px, y, 1, h, 1); }
        };
        ln(rs);
        ln(Math.min(re, fr));                        /* End, or where the file runs out */
    }
    if (!o.noMarks && o.faint) {
        /* SAMPLE on a Slice clip: the chops are SLICES' to edit — shown, not
         * offered: a short tick top and bottom (Josh, 2026-10-29) */
        for (const m of auMarks(t, c)) {
            const px = fx(m[0]);
            if (!inView(px)) continue;
            fill_rect(px, y, 1, 3, 1); fill_rect(px, y + h - 3, 1, 3, 1);
        }
    } else if (!o.noMarks) {                   /* the chops, in either mode */
        const mk = auMarks(t, c);
        const sel = o.sel != null ? o.sel : -1;
        for (let k = 0; k < mk.length; k++) {
            const px = fx(mk[k][0]);
            if (!inView(px) || k === sel) continue;
            for (let j = y; j < y + h; j++) set_pixel(px, j, (j - y) & 1 ? 0 : 1);
        }
        if (sel >= 0 && sel < mk.length) {
            const pa = fx(mk[sel][0]), pb = Math.min(x + w - 1, fx(mk[sel][1]));
            if (inView(pa)) {
                fill_rect(pa - 1, y, 3, h, 0);
                fill_rect(pa, y, 1, h, 1);
                fill_rect(pa, y, 3, 1, 1); fill_rect(pa, y + h - 1, 3, 1, 1);
            }
            if (inView(pb)) {
                fill_rect(pb - 1, y, 3, h, 0);
                fill_rect(pb, y, 1, h, 1);
                fill_rect(pb - 2, y, 3, 1, 1); fill_rect(pb - 2, y + h - 1, 3, 1, 1);
            }
        }
    }
    if (o.trim) {
        /* the Trim handles: a bracket each, opening inward */
        const pa = fx(o.trim[0]), pb = Math.min(x + w - 1, fx(o.trim[1]));
        if (inView(pa)) { fill_rect(pa - 1, y, 3, h, 0); fill_rect(pa, y, 1, h, 1); fill_rect(pa, y, 3, 1, 1); fill_rect(pa, y + h - 1, 3, 1, 1); }
        if (inView(pb)) { fill_rect(pb - 1, y, 3, h, 0); fill_rect(pb, y, 1, h, 1); fill_rect(pb - 2, y, 3, 1, 1); fill_rect(pb - 2, y + h - 1, 3, 1, 1); }
    }
    if (o.cur != null) {
        const px = fx(o.cur);
        if (inView(px)) {
            for (let j = y; j < y + h; j++) set_pixel(px, j, ((j - y) >> 1) & 1 ? 0 : 1);
            fill_rect(px - 1, y - 3, 3, 1, 1);
            set_pixel(px, y - 2, 1);
        }
    }
    /* `offset`: the Offset, an arrow on top where the sample's Start lands in
     * the clip (Josh, 2026-11-13: "have an arrow on the waveform indicate
     * where it is"); at the window's left edge while there is none */
    if (o.offset && ofr >= 0 && ofr >= A && ofr <= B) {
        const px = Math.max(x + 2, Math.min(x + w - 3, Math.floor((ofr - A) / (B - A) * w + 1e-6) + x));
        fill_rect(px - 3, y, 7, 4, 0);
        fill_rect(px - 2, y, 5, 1, 1); fill_rect(px - 1, y + 1, 3, 1, 1); set_pixel(px, y + 2, 1);
    }
    /* bar and beat ticks under it, from Start at the sample's Tempo — where
     * the clip's beats fall (Josh, 2026-10-29: "for loop mode, giving that
     * context should show bar indicators under it"); a bar 3 rows, a beat 1 */
    if (o.beats && o.beats.fpb > 0) {
        /* the clip's bar starts at the Offset point: the beats count from
         * there, both ways, inside the audio from Start on */
        const fpb = o.beats.fpb, org = ofr >= 0 ? ofr : o.beats.origin, lo = ofr >= 0 ? (i.rstart | 0) : org;
        const b0 = Math.ceil((Math.max(A, lo) - org) / fpb), b1 = Math.floor((B - org) / fpb);
        if (b1 - b0 <= w / 2) {                       /* only while they stay apart */
            for (let b = b0; b <= b1; b++) {
                const px = Math.min(x + w - 1, fx(org + b * fpb));
                if (!inView(px)) continue;
                const bar = ((b % 4) + 4) % 4 === 0;
                /* compact (the overview strip, a footer under it): a bar 2 rows, a beat 1 */
                if (o.beats.compact) fill_rect(px, y + h + (bar ? 0 : 1), 1, bar ? 2 : 1, 1);
                else fill_rect(px, y + h + 1, 1, bar ? 3 : 1, 1);
            }
        }
    }
    /* the playhead: where it plays, or — stopped — resting at the Offset
     * point it will play from */
    const p = auPos();
    const at = (p.t === t && p.on) ? p.frame : (!S.playing || !S.trackClipPlaying[t]) && ofr >= 0 ? ofr : -1;
    if (at >= 0) {
        const px = fx(at);
        if (inView(px)) {
            fill_rect(px, y - 1, 1, h + 2, 0);
            fill_rect(px + 1, y - 1, 1, h + 2, 1);
        }
    }
}

/* Track View at rest on an Audio track: the clip's sample — its waveform,
 * slice marks and playhead (v1 default, Josh 2026-10-27). */
/* The waveform as the Screen view needs it: the amplitude columns (at 480
 * where the view is inside the file, the OLED's own otherwise), and every mark as a
 * fraction of the view — region, chops, the selected chop, trim handles.
 * Built only while a frame is being recorded (it costs a peaks walk). */
function hudWaveOf(t, c, i, A, B, cols, o) {
    const fr = i.nframes | 0, span = Math.max(1, B - A), at = (f) => Math.round((f - A) / span * 10000) / 10000;
    let amp = cols;
    if (fr && B <= fr) { const hi = auWaveColumns(t, c, 480, A, B); if (hi) amp = hi; }
    const rs = o.trim ? o.trim[0] : i.rstart, re = o.trim ? o.trim[1] : auEnd(i);
    const out = {
        amp: amp ? amp.map((v) => v == null ? -1 : Math.round(Math.min(1, v * (o.gain ? Math.pow(10, o.gain / 20) : 1)) * 1000) / 1000) : null,
        region: [at(rs), at(re)],
        msg: amp ? undefined : (i.state === 1 ? 'Loading' : i.name ? '' : 'No sample'),
    };
    if (!o.noMarks) {
        out.marks = auMarks(t, c).map((m) => at(m[0]));
        if (o.sel != null && o.sel >= 0) { const m = auMarks(t, c)[o.sel]; if (m) out.sel = [at(m[0]), at(m[1])]; }
    }
    if (o.trim) out.trim = [at(o.trim[0]), at(o.trim[1])];
    if (o.playAt != null) { const f = at(o.playAt); if (f >= 0 && f <= 1) out.play = f; }
    return out;
}
/* SAMPLE / SLICES for the Screen view, which has room the OLED has not
 * (Josh, 2026-11-09: "we should be able to expose all knobs in sample view
 * for slicer/audio tracks. we didn't on the olded just b/c there wasn't space,
 * but we have space on the virtual display"): every knob the page answers, as
 * cells under the waveform — what the OLED shows only while one is touched.
 * Recorded only, never drawn. Mirrors the knob dispatch in ui_audio_editor.mjs
 * (auWaveInput): K1 / K3 Start and Length or End where `ends` holds, K2 Zoom,
 * K4-K8 the clip's Offset (a Loop or Shot clip's), Pitch, Detune, Tempo, Gain —
 * or, on SLICES, the slice's own (auPanelCells). */
function hudSampleKnobs(ed, i, sub, kind, sl) {
    if (!hudFrameOpen()) return;
    const t = ed.t, c = ed.c, rt = i.rate, B = { kind: 'blank', label: '' };
    const val = (label, name, text) => ({ kind: 'valsq', label, name, text: String(text) });
    const fr = i.nframes | 0, span = Math.max(1, (ed.B | 0) - (ed.A | 0));
    const z = fr ? fr / span : 1;
    const zoomCell = val('Zoom', 'Zoom', (z < 1.05 ? 1 : z < 10 ? Math.round(z * 10) / 10 : Math.round(z)) + 'x');
    const hand = kind === 'manual' && sub === 'chop';
    const plain = (sub === 'loop' || sub === 'chop') && !kind;
    let k1 = B, k3 = B;
    if (sub === 'loop') {
        k1 = val('Start', 'Start', auFmtTime(i.rstart, rt)); k3 = val('End', 'End', i.cut > 0 ? auFmtTime(auEnd(i), rt) : 'Off');
    } else if (hand || (sl && !kind)) {
        const sel = auSelSlice(t), m = auMarks(t, c)[sel];
        if (m) { k1 = val('Start', 'Start', auFmtTime(m[0], rt)); k3 = val('End', 'End', m[1] === auEdHome(ed, sel) ? 'Next' : auFmtTime(m[1], rt)); }
    }
    let rest;
    if (isSlicerEd(ed)) rest = slcPageCells(ed).slice(3).map((x) => x || B);   /* the SLICER editor's page 1 order */
    else if (sl && !kind) { const pc = auPanelCells({ t, page: S.shiftHeld ? 0 : 1 }); rest = [pc[3], pc[4], pc[5], pc[6], pc[7]].map((x) => x || B); }
    else rest = [sub === 'loop' ? auSampleFieldCell(t, c, 'offset') : B].concat(['pitch', 'detune', 'tempo', 'gain'].map((f) => auSampleFieldCell(t, c, f)));
    /* the SLICER's Shift: every slice's knobs only — Start, Zoom and End blank, as on the OLED */
    const slcAll = isSlicerEd(ed) && S.shiftHeld;
    kitHudTap('KitCells', { cells: (slcAll ? [B, B, B] : [k1, zoomCell, k3]).concat(rest), touched: S.knobTouched });
}
/* SAMPLE's page 2 is a knob page on the OLED; the Screen view keeps the
 * waveform over it, as page 1 has it */
function hudSampleWave(ed, i, opts) {
    if (!hudFrameOpen()) return;
    try {
        const pp = auPos(), o = Object.assign({ gain: i.gain | 0 }, opts || {});
        if (pp.t === ed.t && pp.on) o.playAt = pp.frame;
        /* the OLED's own 128 columns while the finer read is not in yet */
        const fr = i.nframes | 0, A = ed.A | 0, B = ed.B | 0;
        const cols = fr && B > A ? auWaveColumns(ed.t, ed.c, 128, A, Math.min(B, fr)) : null;
        kitHudTap('Wave', hudWaveOf(ed.t, ed.c, i, A, B, cols, o));
    } catch (e) { /* the picture is a nicety */ }
}
function drawAudioTrackRest(t) {
    const c = auClipOf(t), i = auInfo(t, c);
    (S.activeBank === 5 ? drawBankHeadingInverted : drawBankHeading)(bankHeaderName(t, S.activeBank), false, true);
    /* a Loop clip says its sample's Tempo too (Josh, 2026-10-29: "LOOP 112") */
    const bpm = auBpm(i);
    const head = auIsSlice(i) ? 'Slice ' + (auSelSlice(t) + 1) + '/' + i.n + '  '
        : (i.shot ? 'Shot ' : 'Loop ') + (auIsFree(i) ? 'Free ' + auSpeedText(i.speed) + '  '      /* Shot says so (Josh, 2026-11-13) */
                                          : bpm ? (Number.isInteger(bpm) ? bpm : bpm.toFixed(1)) + '  ' : ' ');
    ovwPrint(4, 9, head + auSampleName(t, c), 1);
    kitHudTap('Info', { left: head.trim() + ' · ' + auSampleName(t, c) });
    drawInfoRow2();
    drawOverviewTracks(overviewHints());
    /* the sample where a drum track has its position bar, under the tracks
     * (found on the device: a taller one ran into the track numbers) */
    /* the waveform in Loop mode only; slices are sequenced, so Slice mode
     * shows the page bar and playhead like any track (Josh, 2026-10-28) */
    if (auIsSlice(i)) drawPositionBar(t);
    else if (S.activeBank === BANK_INPUT) {
        /* the INPUT bank: the input's level where the waveform sits, sample
         * or not (Josh, 2026-11-12: "let's go back to it behaving that way.
         * always there on input"; every other bank keeps the waveform) */
        drawInputMeter(4, 47, 120, 9, S.clockMs);
    } else {
        /* the clip, as SAMPLE shows it zoomed out: its bars across, the audio
         * where it lands at the sample's Tempo, empty past the file, the beats
         * under it and the playhead (Josh, 2026-10-29: "yep") */
        /* (Free: Start..End, no beats — its own loop) */
        const free = auIsFree(i);
        const lo = i.rstart | 0, hi = free ? auPlayedEnd(t, c, i) : Math.round(lo + auLenTicks(t, c, i) * auFpt(i));
        drawAudioWave(t, c, 4, 49, 120, 6, { noMarks: true, clipTime: !free, restAt: free, A: lo, B: Math.max(lo + 1, hi),   /* Josh, 2026-10-28: "no need to show slice points on the track overview waveform preview" */
                                             beats: free ? null : { origin: lo, fpb: 96 * auFpt(i), compact: true } });
    }
}

/* The AUDIO editor (ui_audio_editor): the clip's audio on the kit page, a
 * page per jog detent. */

/* The WAVE editor (ui_audio_editor): the clip's sample — CLICK TO LOAD
 * SAMPLE in the click corners with none, the clip's Start / End and Pitch /
 * Gain (Slice mode: its chops drawn), the CHOP editor (Even, Transient,
 * Manual), a Lazy chop, the picker, and the questions over it. */
/* THE SLICER EDITOR's pages (ui_audio_editor's SLICER EDITOR section):
 *   1 SLICES  the waveform, the picked slice bracketed, the range's outside
 *             dotted; the corner brackets say a click enters the slice editor,
 *             which adds the cursor (and drops the brackets)
 *   2 SHAPE   a knob page: the picked slice's Attk / Decay
 *   3 SAMPLE  a strip of the whole file over K1-K3, the range a window in it
 *             (dotted outside), a magnifier over K2 for Zoom; the sample's
 *             knobs below (Josh, 2026-11-14: this layout so it reads apart from
 *             page 1 at a glance) */
/* The SLICER editor's footer, page by page — what each gesture does NOW
 * (Josh, 2026-11-15: "make sure the hints are updated on slice pages to
 * account for the new gestures"). Shift + click opens the SLICE menu on pages
 * 1 and 2 (the slice editor inside page 1 too), Shift + a knob sets every
 * slice there, and Shift + the jog is a shortcut that LEAVES — so while Shift
 * is held the footer says what Shift does, never JOG PAGE. Page 3's click
 * opens SAMPLE's menu (touch Tempo: Tempo's), Shift a knob's fine step. */
export function slcHints(pg, inside, shift, tempoTouched) {
    if (pg === 2) {
        const clk = ['clk', tempoTouched ? 'tempo' : 'menu'];
        /* a knob TURNED with Shift is the fine step (TCH is a touch) */
        return shift ? [clk, ['knb', 'fine']] : [clk, ['jog', 'page']];
    }
    /* SHFT, the canon key (was SH); Back out of the slice editor is OUT —
     * it goes up to page 1 of the same editor (hints audit, 2026-11-16) */
    if (shift) return inside ? [['knb', 'edit all'], ['back', 'out']] : [['clk', 'menu'], ['knb', 'edit all']];
    if (pg === 1) return [['shft', 'menu'], ['jog', 'page']];
    return inside ? [['clk', 'add'], ['shft', 'all'], ['back', 'out']] : [['clk', 'edit'], ['shft', 'menu'], ['jog', 'page']];
}
function drawSlicerPage(ed, i, ends, mid, zoomTxt, lit) {
    const t = ed.t, c = ed.c, rt = i.rate, inside = ed.mode === 'chop';
    const pg = inside ? 0 : (ed.page | 0);
    const mk = auMarks(t, c), sel = auSelSlice(t), n = Math.max(1, mk.length);
    const cells = slcPageCells(ed);
    void lit;
    if (pg === 1) {
        const title = 'SLICE ' + (sel + 1) + '/' + n;
        drawKitPage(title, cells, false, slcHints(1, false, !!S.shiftHeld, false));
        if (S.knobTouched < 0) drawBankHeading(title, false, false, '2/3');
        return;
    }
    if (pg === 2) {
        const name = auSampleName(t, c);
        const tempoTouched = S.knobTouched === 6;
        /* the strip over K1-K3 FIRST: Start / End readouts (lit while their
         * knob is in hand), the magnifier for K2, the whole file with the
         * range — then the knob page, so a pop-up it opens (Sync's options)
         * lands over the strip, not under it */
        const [sA, sB] = slcStripView(ed);
        const rs = i.rstart | 0, re = auEnd(i);
        const sTxt = 'S ' + auFmtTime(rs, rt), eTxt = 'E ' + auFmtTime(re, rt);
        if (S.knobTouched === 0) fill_rect(0, 10, ovwWidth(sTxt) + 3, 7, 1);
        ovwPrint(2, 11, sTxt, S.knobTouched === 0 ? 0 : 1);
        const ex = SLC_STRIP_W - ovwWidth(eTxt);
        if (S.knobTouched === 2) fill_rect(ex - 2, 10, ovwWidth(eTxt) + 3, 7, 1);
        ovwPrint(ex, 11, eTxt, S.knobTouched === 2 ? 0 : 1);
        if (S.knobTouched !== 1) {
            for (const [dx, dy] of [[1, 0], [2, 0], [3, 0], [0, 1], [4, 1], [0, 2], [4, 2], [0, 3], [4, 3], [1, 4], [2, 4], [3, 4], [4, 5], [5, 6]])
                set_pixel(45 + dx, 10 + dy, 1);
        } else {
            const zt = 'ZOOM';
            const zx = 47 - Math.floor(ovwWidth(zt) / 2);
            fill_rect(zx - 2, 10, ovwWidth(zt) + 3, 7, 1);
            ovwPrint(zx, 11, zt, 0);
        }
        drawAudioWave(t, c, 1, 18, SLC_STRIP_W, 13, { A: sA, B: sB, trim: [rs, re], faint: true });
        fill_rect(0, 17, SLC_STRIP_W + 2, 1, 1); fill_rect(0, 31, SLC_STRIP_W + 2, 1, 1);
        fill_rect(0, 17, 1, 15, 1); fill_rect(SLC_STRIP_W + 1, 17, 1, 15, 1);
        drawKitPage(name, cells, false, slcHints(2, false, !!S.shiftHeld, tempoTouched));
        /* the Screen view has no strip over K1-K3: they are knobs there, with
         * the strip's values (the card's: Zoom by how much of the file the
         * window holds). Before the card, which is a pop-up over this page. */
        if (hudFrameOpen()) {
            const val = (label, text) => ({ kind: 'valsq', label, name: label, text: String(text) });
            const z = Math.max(1, (i.nframes | 0) / Math.max(1, sB - sA));
            kitHudTap('KitCells', { cells: [val('Start', auFmtTime(rs, rt)), val('Zoom', 'x' + (z < 10 ? z.toFixed(1) : Math.round(z))),
                                            val('End', auFmtTime(re, rt))].concat(cells.slice(3)), touched: S.knobTouched });
        }
        if (S.knobTouched < 0) drawBankHeading(name, false, false, '3/3');
        /* a knob that changes how the sample draws shows it, large, while touched */
        if (slcWaveKnob(S.knobTouched)) drawSlicerWaveCard(ed, i, cells[S.knobTouched]);
        return;
    }
    /* page 1, and the slice editor inside it */
    drawBankHeading('SLICE ' + (sel + 1) + '/' + n, false, false, inside ? undefined : '1/3');
    const m = mk[sel];
    /* Shift: every slice's Play / Revrs — Start, Zoom and End are not "all" knobs, so not shown */
    const allMode = !!S.shiftHeld;
    if (m && !allMode) ends('S ' + auFmtTime(m[0], rt), m[1] === auEdHome(ed, sel) ? 'E NEXT' : 'E ' + auFmtTime(m[1], rt));
    if (S.knobTouched >= 3) {
        const cell = cells[S.knobTouched];
        if (cell && cell.label) mid((S.shiftHeld ? 'ALL ' : '') + (cell.label + ' ' + cell.text).toUpperCase());
    } else if (zoomTxt && !allMode) mid(zoomTxt);
    drawAudioWave(t, c, 0, 20, 128, 30, inside ? { A: ed.A, B: ed.B, sel, cur: ed.cur, gain: i.gain | 0 }
                                               : { A: ed.A, B: ed.B, sel, gain: i.gain | 0 });
    if (!inside) drawBrackets(0, 19, 128, 32);          /* click to enter the slice editor */
    hudSampleKnobs(ed, i, 'chop', inside ? 'manual' : null, true);
    drawKitHintRow(MV_FOOTER_Y, slcHints(0, inside, !!S.shiftHeld, false));
}

function drawAudioWaveEditor() {
    const ed = S.auEditor, t = ed.t, c = ed.c, i = auInfo(t, c);
    if (ed.ask) {
        if (ed.ask.kind === 'edit') {
            /* a Slicer's Trim cuts the file to its range and keeps the slices */
            const slcTrim = ed.ask.op === 'trim' && isSlicerEd(ed);
            drawAudioAsk(ed.ask.op === 'norm' ? 'NORMALIZE' : 'TRIM',
                         ed.ask.op === 'norm' ? ['Raise the peak', 'to full scale.']
                         : slcTrim ? ['Cut the file to', 'Start-End. Slices stay.']
                         : ['Cut the file to', 'what the clip plays.'],
                         ed.ask.sel, ['Overwrite', 'New']);
        } else drawAudioAsk('SLICES', ['Clear all slices?', 'One slice, Start to End.'], ed.ask.sel);
        return;
    }
    clear_screen();
    if (ed.pick) {
        drawBankHeading(ed.pick.tempo ? 'TEMPO' : ed.pick.menu === 'slices' ? 'SLICES' : ed.pick.level === 1 ? 'SAMPLE' : 'CHOP SAMPLE', false);
        drawKitList(auPickRows(ed), ed.pick.sel, { h: MV_FOOTER_Y - 11 });
        /* both menus close onto their editor: the chop types have no level
         * above them since chopping left SAMPLE */
        drawKitHintRow(MV_FOOTER_Y, [['clk', 'pick'], ['back', 'out']]);   /* Back closes the menu onto its editor: OUT */
        return;
    }
    auWaveView(ed);
    const sel = auSelSlice(t);
    const rt = i.rate;
    const right = (txt) => { kitHudTap('Readout', { text: txt, pos: 'right' }); ovwPrint(124 - ovwWidth(txt), 10, txt, 1); };
    /* The Start / End readouts light while K1 / K3 is touched or turning; K2
     * shows ZOOM + / - (plain ZOOM on a touch) between them (Josh, 2026-10-28). */
    const lit = (x, txt, on, pos) => {
        kitHudTap('Readout', { text: txt, on: !!on, pos: pos || (x <= 8 ? 'left' : 'right') });
        if (on) fill_rect(x - 2, 9, ovwWidth(txt) + 3, 7, 1);
        ovwPrint(x, 10, txt, on ? 0 : 1);
    };
    const ends = (s, e) => { lit(4, s, S.knobTouched === 0); lit(124 - ovwWidth(e), e, S.knobTouched === 2); };
    const sgn = (v) => (v > 0 ? '+' : '') + v;
    /* K2 Zoom, K4 Offset, K5 Pitch, K6 Detune, K7 the sample's Tempo, K8
     * Gain: what the knob in hand is doing */
    const bpm = auBpm(i);
    const offOn = auWaveSub(ed) === 'loop' && !isSlicerTrack(t);
    const zoomTxt = S.knobTouched === 1 ? 'ZOOM' + (ed.zoomDir > 0 ? ' +' : ed.zoomDir < 0 ? ' -' : '')
        : S.knobTouched === 3 && offOn ? 'OFFSET ' + auOffsetText(t, c, i)
        : S.knobTouched === 4 ? 'PITCH ' + sgn(i.pitch | 0)
        : S.knobTouched === 5 ? 'DETUNE ' + sgn(i.detune | 0)
        : S.knobTouched === 6 && auIsFree(i) ? 'SPEED ' + auSpeedText(i.speed)
        : S.knobTouched === 6 ? 'TEMPO ' + (bpm ? (Number.isInteger(bpm) ? bpm : bpm.toFixed(1)) + ' BPM' : '--')
        : S.knobTouched === 7 ? 'GAIN ' + sgn(i.gain | 0) + 'DB' : '';
    /* the middle readout, lit like Start / End (it is only there while its
     * knob is in hand — Josh, 2026-10-28: "nothing in the middle when no
     * knob is touched"); its strip clears what is under it, so a long one
     * sits over minutes-long Start / End times rather than into them */
    const mid = (txt) => {
        const x = 64 - Math.floor(ovwWidth(txt) / 2);
        fill_rect(x - 3, 8, ovwWidth(txt) + 5, 9, 0);
        lit(x, txt, true, 'mid');
    };
    if (ed.mode === 'lazy') {
        const lz = auLazyState();
        drawBankHeading('LAZY CHOP', false);
        ovwPrint(4, 10, lz.state === AU_LAZY_RUN ? 'TAP THE WHITE PAD' : 'TAP PAD 1 TO START', 1);
        kitHudTap('Readout', { text: lz.state === AU_LAZY_RUN ? 'Tap the white pad' : 'Tap pad 1 to start', pos: 'left' });
        if (lz.state === AU_LAZY_RUN) right(lz.n + ' SLICE' + (lz.n === 1 ? '' : 'S'));
        drawAudioWave(t, c, 0, 20, 128, 30, { A: 0, B: i.nframes, sel: -1 });
        drawKitHintRow(MV_FOOTER_Y, [['pad', lz.state === AU_LAZY_ARMED ? 'start' : 'chop'], ['clk', 'done']]);   /* two fit; a click or Back ends it, keeping the chops */
        return;
    }
    const sub = auWaveSub(ed);
    if (sub === 'empty') {
        /* the click corners round the empty waveform (Josh: "the waveform
         * view should show the "click" corners and say click to load sample") */
        drawBankHeading('SAMPLE', false);
        drawBrackets(6, 18, 116, 34);
        const msg = i.state === 1 ? 'LOADING' : 'CLICK TO LOAD SAMPLE';
        ovwPrint(64 - Math.floor(ovwWidth(msg) / 2), 33, msg, 1);
        kitHudTap('Message', { big: '', lines: [i.state === 1 ? 'Loading' : 'Click to load a sample'] });
        drawKitHintRow(MV_FOOTER_Y, [['clk', 'load'], ['back', 'exit']]);
        return;
    }
    /* THE SLICER EDITOR: its pages and the slice editor inside page 1 (the
     * chopping tools and Lazy draw below, as they always have) */
    if (isSlicerEd(ed) && sub === 'chop' && (!(ed.mode === 'chop' && ed.chop) || ed.chop.kind === 'manual')) {
        drawSlicerPage(ed, i, ends, mid, zoomTxt, lit);
        return;
    }
    /* SAMPLE's second page: Sync, Pitch, Detune, Gain, Tempo, Revrs (Josh, 2026-10-29: "the
     * waveform on page 1 and the params on page 2") */
    const plain = (sub === 'loop' || sub === 'chop') && !(ed.mode === 'chop' && ed.chop);
    const sl = ed.ed === 'slices' && sub === 'chop';
    if (sl && plain && ed.page === 1) {
        /* SLICES page 2: slice n's sound, every slice's with Shift held (Josh,
         * 2026-10-29: "a shift+turn with an appropriate hint on page 2") */
        const ped = { t, page: S.shiftHeld ? 0 : 1 };
        hudSampleWave(ed, i, { sel: auSelSlice(t) });
        drawKitPage(auPanelTitle(ped), auPanelCells(ped), false,
                    S.shiftHeld ? [['jog', 'page']] : [['sh', 'all slices'], ['jog', 'page']]);
        if (S.knobTouched < 0) drawBankHeading(auPanelTitle(ped), false, false, '2/2');
        return;
    }
    if (plain && (ed.page | 0) >= 1) {
        /* SAMPLE's pages after the waveform: 2 TIME, 3 SOUND (Josh,
         * 2026-11-14; auPageFields) */
        const pg = ed.page | 0, cells = auSamplePageCells(t, c, pg);
        hudSampleWave(ed, i, sub === 'loop' ? { noMarks: true } : { faint: true });
        /* Tempo and Bars framed together: the sample's own (Josh, 2026-11-13:
         * "they should both be in a shatter box or something that indicates
         * this is the original samples bars/tempo") — drawn BEFORE the knob
         * page, so a pop-up it opens (Warp's options) lands over the frame;
         * the frame reads the kit's layout, which the page would set */
        kitUseLayout('bank');
        if (pg === 1 && !cells[AU_P2_BARS].na && !cells[AU_P2_TEMPO].na) {
            const hold = i.span > 0 ? AU_P2_BARS : AU_P2_TEMPO;
            /* the label as the kit draws it: a touched cell's shows its value */
            const hc = cells[hold];
            drawSampleOwnFrame(AU_P2_TEMPO, 2, hold, hc && (S.knobTouched === hold && hc.text != null ? hc.text : hc.label));
        }
        drawKitPage(pg === 1 ? 'TIME' : 'SOUND', cells, false,
                    pg === 1 && S.knobTouched === AU_P2_TEMPO && !auIsFree(i) ? [['clk', 'tempo']]
                    : S.shiftHeld ? [] : [['jog', 'page']]);   /* Shift + jog LEAVES (shortcutLeaves) */
        if (S.knobTouched < 0) drawBankHeading(pg === 1 ? 'TIME' : 'SOUND', false, false, (pg + 1) + '/' + AU_SAMPLE_PAGES);
        /* a knob that moves the waveform shows it while touched */
        if (S.knobTouched >= 0 && auSampleWaveKnob(t, c, pg, S.knobTouched)) drawClipWaveCard(t, c, cells[S.knobTouched]);
        return;
    }
    if (sub === 'loop') {
        /* the sample's name (Josh, 2026-10-28: "in loop mode, can we show the
         * sample name in the header of "sample" instead of "loop"") */
        drawBankHeading(auSampleName(t, c), false, false, '1/' + AU_SAMPLE_PAGES);
        /* End reads as End alone — a time, or OFF (Josh, 2026-11-13: "i still
         * don't get end having a bars readout") */
        ends('S ' + auFmtTime(i.rstart, rt), i.cut > 0 ? 'E ' + auFmtTime(auEnd(i), rt) : 'E OFF');
        if (zoomTxt) mid(zoomTxt);
        /* no cursor and no chops: they are Slice's (Josh, 2026-10-29: "chops
         * should just be completely invisible in loop mode") */
        /* Free: Start..End alone, no beats — it keeps no clip's time */
        const free = auIsFree(i);
        drawAudioWave(t, c, 0, 20, 128, 30, { A: ed.A, B: ed.B, gain: i.gain | 0, noMarks: true, clipTime: !free, edges: true, offset: true,
                                              beats: free ? null : { origin: i.rstart, fpb: 96 * auFpt(i) } });
        hudSampleKnobs(ed, i, sub, null, false);
        /* touch Tempo: a click opens its menu (Fit to clip · Original tempo) */
        /* Shift + jog LEAVES the screen (shortcutLeaves): no JOG PAGE under Shift */
        const _clk = S.knobTouched === 6 && !free ? ['clk', 'tempo'] : ['clk', 'menu'];
        drawKitHintRow(MV_FOOTER_Y, S.shiftHeld ? [_clk] : [_clk, ['jog', 'page']]);
        return;
    }
    const mk = auMarks(t, c);
    const kind = ed.mode === 'chop' && ed.chop ? ed.chop.kind : null;
    /* the jog's value, lit while it turns (as a knob's readout is) */
    const jogLit = (S.clockMs | 0) - (ed.jogAt | 0) < 600;
    if (kind === 'even' || kind === 'transient') {
        /* the count top right; Transient's says when it kept only the first
         * 128 (Josh, 2026-10-28: "keep the first 128") */
        const capped = kind === 'transient' && (i.hits | 0) > AU_EVEN_MAX;
        drawBankHeading(kind === 'even' ? 'EVEN' : 'TRANSIENT', false, false,
                        (capped ? AU_EVEN_MAX + '+' : i.n) + ' SLICES');
        if (zoomTxt) mid(zoomTxt);
        else if (jogLit) mid(kind === 'even' ? 'COUNT ' + (i.n | 0) : 'SENS ' + (i.sens | 0));
        drawAudioWave(t, c, 0, 20, 128, 30, { A: ed.A, B: ed.B, sel: -1, gain: i.gain | 0 });
        hudSampleKnobs(ed, i, sub, kind, sl);
        /* two fit; Back keeps the cut, a click (a Slicer's) keeps it and goes
         * straight into the slice editor at this view */
        const _ck = ['clk', isSlicerEd(ed) ? 'edit' : 'done'];
        drawKitHintRow(MV_FOOTER_Y, S.shiftHeld ? [_ck] : [['jog', kind === 'even' ? 'count' : 'sens'], _ck]);   /* Shift + jog leaves */
        return;
    }
    if (kind === 'manual') drawBankHeading('SLICE ' + (sel + 1) + '/' + mk.length, false);
    else if (sl) drawBankHeading('SLICE ' + (sel + 1) + '/' + mk.length, false, false, '1/2');
    else drawBankHeading(auSampleName(t, c), false, false, '1/' + AU_SAMPLE_PAGES);
    if (kind === 'manual') {
        const m = mk[sel];
        if (m) {
            /* at home the end follows the next slice's start: "NEXT" (Josh) */
            ends('S ' + auFmtTime(m[0], rt), m[1] === auEdHome(ed, sel) ? 'E NEXT' : 'E ' + auFmtTime(m[1], rt));
        }
        if (zoomTxt) mid(zoomTxt);
        drawAudioWave(t, c, 0, 20, 128, 30, { A: ed.A, B: ed.B, sel, cur: ed.cur, gain: i.gain | 0 });
        hudSampleKnobs(ed, i, sub, kind, sl);
        /* two hints fit (found on the device: a third was cut off); Clear
         * all is the one nobody would guess (Josh, 2026-10-28) */
        drawKitHintRow(MV_FOOTER_Y, [['clk', 'add'], ['del+clk', 'clear']]);
        return;
    }
    if (sl) {
        /* SLICES page 1: the picked slice's start / end, its bracket, no cursor */
        const m = mk[sel];
        if (m) ends('S ' + auFmtTime(m[0], rt), m[1] === auEdHome(ed, sel) ? 'E NEXT' : 'E ' + auFmtTime(m[1], rt));
        if (S.knobTouched >= 3) {
            /* K4-K8: the slice's (every slice's with Shift), as on page 2 */
            const cell = auPanelCells({ t, page: S.shiftHeld ? 0 : 1 })[S.knobTouched];
            if (cell && cell.label) mid((S.shiftHeld ? 'ALL ' : '') + (cell.label + ' ' + cell.text).toUpperCase());
        } else if (zoomTxt) mid(zoomTxt);
        drawAudioWave(t, c, 0, 20, 128, 30, { A: ed.A, B: ed.B, sel, gain: i.gain | 0, beats: { origin: i.rstart, fpb: 96 * auFpt(i) } });
        hudSampleKnobs(ed, i, sub, kind, sl);
        drawKitHintRow(MV_FOOTER_Y, [['clk', 'chop'], ['jog', 'page']]);
        return;
    }
    /* SAMPLE on a Slicer: the whole sample, its chops faint, no cursor — no
     * Start or Length (what plays is its chops): its length and how many,
     * never lit — K1 and K3 do nothing here */
    lit(4, 'LEN ' + auFmtTime(i.nframes | 0, rt), false);
    { const e = i.n + ' SLICE' + (i.n === 1 ? '' : 'S'); lit(124 - ovwWidth(e), e, false); }
    if (zoomTxt) mid(zoomTxt);
    drawAudioWave(t, c, 0, 20, 128, 30, { A: ed.A, B: ed.B, faint: true, gain: i.gain | 0, beats: { origin: i.rstart, fpb: 96 * auFpt(i) } });
    hudSampleKnobs(ed, i, sub, kind, sl);
    drawKitHintRow(MV_FOOTER_Y, [['clk', 'menu'], ['jog', 'page']]);
}

/* An Audio track's banks (Josh, 2026-10-27): the CLIP bank mirrors ALL LANES
 * in Slice mode over the melodic clip's own data, and holds Mode · Strch ·
 * Shift (alt Nudge) in Loop mode (auLoopBankCells) — Mode on K1 in both (Josh,
 * 2026-10-28: "loop vs slice mode should be a clip bank setting"); NOTE FX
 * loses what moves a pitch (a pitch is a slice):
 * its drum form. `cells` are the melodic bank's. */
/* REMIX after a knob turns (Josh, 2026-11-11: "make the params easier to
 * understand ... as it is now, you don't really know what you're going to
 * get" · "maybe put it in a large pop-up overlay to avoid confusion"): a card
 * over the knob page with the bar the setting makes, a column per 1/16 — its
 * height the slot heard (the original order is a rising stair), hollow when
 * reversed, dotted when rolled, narrow when cut short, empty when silent, a
 * caret over it when pitched; a tick under each piece's start — and, under it,
 * the knob's value, the preset and the Type. */
function drawRemixCard(cells) {
    const t = S.activeTrack, c = cells[S.knobTouched];
    /* the pop-up convention: the screen dithered behind, the stack's box over
     * it (as the LFO's waveform draws inside its own) */
    const B = kitStackBox(1);
    drawKitBackdropDim();
    fill_rect(B.x, B.y, B.w, B.h, 0);
    rectOutline(B.x, B.y, B.w, B.h, 1);
    /* the knob in hand, named, with its value (Josh, 2026-11-11: "rework the
     * overlay so that it shows the param we're changing") — a title strip
     * like the screen's own header */
    fill_rect(B.x + 1, B.y + 1, B.w - 2, 8, 1);
    if (c) {
        const name = String(c.name || c.label || '').toUpperCase(), val = String(c.cardText != null ? c.cardText : (c.text == null ? '' : c.text)).toUpperCase();
        const vw = fontWidth4x5(val);
        fontPrint4x5(B.x + 4, B.y + 3, fit4x5(name, B.w - vw - 14), 0);
        fontPrint4x5(B.x + B.w - 4 - vw, B.y + 3, val, 0);
    }
    const map = S.rmxMap && S.rmxMapT === t ? S.rmxMap : null;
    const cw = 6, x0 = B.x + Math.floor((B.w - 16 * cw) / 2), base = B.y + B.h - 11, top = B.y + 15;
    fill_rect(x0 - 1, base + 1, 16 * cw + 1, 1, 1);
    if (map) for (let i = 0; i < 16 && i < map.length; i++) {
        const m = map[i], x = x0 + i * cw;
        if (m.fl & 16) fill_rect(x, base + 2, 1, 2, 1);
        if (m.fl & 8 || m.src < 0) { fill_rect(x + 2, base - 1, 2, 1, 1); continue; }
        const h = 3 + Math.round(m.src * (base - top - 5) / 15), y = base - h + 1;
        const w = (m.fl & 4) ? 2 : 4, xb = x + 1;
        if (m.fl & 1) rectOutline(xb, y, w, h, 1);
        else if (m.fl & 2) { for (let yy = y; yy <= base; yy += 2) fill_rect(xb, yy, w, 1, 1); }
        else fill_rect(xb, y, w, h, 1);
        if (m.pit) {
            const cy = y - 4, cx = xb + Math.floor(w / 2);
            if (m.pit > 0) { set_pixel(cx, cy, 1); set_pixel(cx - 1, cy + 1, 1); set_pixel(cx + 1, cy + 1, 1); }
            else { set_pixel(cx - 1, cy, 1); set_pixel(cx + 1, cy, 1); set_pixel(cx, cy + 1, 1); }
        }
    }
    /* the context: on or off, the Chop, and how much of the bar the Order moves */
    const r = S.rmxSet[t] || [0, 0, 0];
    const mv = rmxOrderMoved(t);
    const line = fit4x5((r[0] ? '' : 'OFF  ') + RMX_CHOPS[rmxChopIndex(r[1])].full.toUpperCase() + '  ' + (mv ? mv + '/16 MOVED' : 'AS WRITTEN'), B.w - 6);
    fontPrint4x5(Math.round(B.x + (B.w - fontWidth4x5(line)) / 2), base + 4, line, 1);
}

/* THE WAVEFORM CARD: a knob that moves the waveform — CLIP's Strch, TIME's
 * Offset, Tempo and Bars — shows it while touched (Josh, 2026-11-13: "i'd
 * like to be able to see what i'm editing on the waveform where it changes how
 * the waveform displays or the info on it, including offset, tempo, bars";
 * 2026-11-14: on the pages after the waveform, "a waveform visual popup like
 * the one you just built"): the REMIX card's box, the knob and its value on
 * its strip, the clip's window as SAMPLE shows it — Start and End lines, the
 * audio outside them dotted, the Offset arrow, the beats — and the Tempo and
 * Bars under it. A Free clip: Start..End alone, its Speed under it. */
function drawClipWaveCard(t, c, cell) {
    const i = auInfo(t, c), free = auIsFree(i);
    const B = kitStackBox(1);
    drawKitBackdropDim();
    fill_rect(B.x, B.y, B.w, B.h, 0);
    rectOutline(B.x, B.y, B.w, B.h, 1);
    fill_rect(B.x + 1, B.y + 1, B.w - 2, 8, 1);
    if (cell) {
        const name = String(cell.name || cell.label || '').toUpperCase(), val = String(cell.text == null ? '' : cell.text).toUpperCase();
        const vw = fontWidth4x5(val);
        fontPrint4x5(B.x + 4, B.y + 3, fit4x5(name, B.w - vw - 14), 0);
        fontPrint4x5(B.x + B.w - 4 - vw, B.y + 3, val, 0);
    }
    const lo = i.rstart | 0;
    const hi = Math.max(lo + 128, free ? auPlayedEnd(t, c, i) : Math.round(lo + auLenTicks(t, c, i) * auFpt(i)));
    const wy = B.y + 12, wh = B.h - 23;
    drawAudioWave(t, c, B.x + 2, wy, B.w - 4, wh, { A: lo, B: hi, gain: i.gain | 0, noMarks: true, clipTime: !free, edges: true, offset: true,
                                                    beats: free ? null : { origin: lo, fpb: 96 * auFpt(i), compact: true } });
    const bpm = auBpm(i);
    const bars = auBarsText(auBarsOf(i));
    const line = fit4x5(free ? 'SPEED ' + auSpeedText(i.speed)
        : (bpm ? (Number.isInteger(bpm) ? bpm : bpm.toFixed(1)) : '--') + ' BPM   ' + bars + (bars === '1' ? ' BAR' : ' BARS'), B.w - 6);
    fontPrint4x5(Math.round(B.x + (B.w - fontWidth4x5(line)) / 2), B.y + B.h - 7, line, 1);
    kitHudTap('Message', { big: cell ? (cell.name || cell.label) + ' ' + (cell.text || '') : '', lines: [line] });
}

/* THE SLICER's WAVEFORM CARD (page 3, Start / Zoom / End / Gain in hand):
 * SAMPLE's card for a Slicer — the knob and its value on the card's strip,
 * the strip's own window of the file (so Zoom zooms it) drawn large: the
 * range's two handles, the audio outside it dotted, the slices' ticks, at the
 * sample's Gain; Start and End under it. */
function drawSlicerWaveCard(ed, i, cell) {
    const t = ed.t, c = ed.c, k = S.knobTouched;
    const [sA, sB] = slcStripView(ed);
    const rs = i.rstart | 0, re = auEnd(i);
    const tm = (f) => auFmtTime(f, i.rate).toUpperCase();
    /* K1-K3 are the strip's, not cells: named here (Zoom by how much of
     * the file the window holds, as a factor) */
    if (k === 0) cell = { name: 'Start', text: tm(rs) };
    else if (k === 2) cell = { name: 'End', text: tm(re) };
    else if (k === 1) {
        const z = Math.max(1, (i.nframes | 0) / Math.max(1, sB - sA));
        cell = { name: 'Zoom', text: 'x' + (z < 10 ? z.toFixed(1) : Math.round(z)) };
    }
    const B = kitStackBox(1);
    drawKitBackdropDim();
    fill_rect(B.x, B.y, B.w, B.h, 0);
    rectOutline(B.x, B.y, B.w, B.h, 1);
    fill_rect(B.x + 1, B.y + 1, B.w - 2, 8, 1);
    if (cell) {
        const name = String(cell.name || cell.label || '').toUpperCase(), val = String(cell.text == null ? '' : cell.text).toUpperCase();
        const vw = fontWidth4x5(val);
        fontPrint4x5(B.x + 4, B.y + 3, fit4x5(name, B.w - vw - 14), 0);
        fontPrint4x5(B.x + B.w - 4 - vw, B.y + 3, val, 0);
    }
    drawAudioWave(t, c, B.x + 2, B.y + 12, B.w - 4, B.h - 23, { A: sA, B: sB, trim: [rs, re], faint: true, gain: i.gain | 0 });
    const line = fit4x5('S ' + tm(rs) + '   E ' + tm(re), B.w - 6);
    fontPrint4x5(Math.round(B.x + (B.w - fontWidth4x5(line)) / 2), B.y + B.h - 7, line, 1);
    kitHudTap('Message', { big: cell ? (cell.name || cell.label) + ' ' + (cell.text || '') : '', lines: [line] });
}

/* REMIX › Presets…: the RS7000's 80 remixes, a list over the bank (touch K3
 * + click opens it; the jog picks, a click loads, Back leaves it as it was) */
function drawRemixPresets() {
    const rows = [];
    for (let i = 0; i < 80; i++) rows.push(rmxPresetLongName(i));
    drawKitBackdropDim();
    drawKitStackedList(1, rows, S.rmxPresets.sel, {});
    drawKitCrumbs(['Remix', 'Presets']);
}

/* An Audio / Slicer track's bank as drawn: a knob whose value is text is
 * `ringBound` — its ring lit at the floor, as the kit pages' are; one with
 * nothing to set here (`na`: no sample, a Free clip's REMIX) stays dark. */
function audioBankCells(bank, cells) {
    const out = audioBankCellsRaw(bank, cells);
    if (!isSampledTrack(S.activeTrack)) return out;
    return out.map((c) => (c && c.kind !== 'blank' && !c.na) ? Object.assign({ ringBound: true }, c) : c);
}
/* ⭐ ...and the knob rings read the same cells, whatever screen is up (Josh,
 * 2026-11-12: "clip bank knob led rings are lit on empty knobs, which they
 * shouldn't be per the general UI conventions"). An Audio track's banks are
 * not the MIDI bank table the param rings walk: the MIDI ring values go in as
 * the cells, through the same per-bank mapping the page uses, so a knob the
 * page leaves blank comes out dark. A MIDI track: null (the param rings). */
function audioRingCells(bank) {
    if (!isSampledTrack(S.activeTrack)) return null;
    const t = S.activeTrack, b = BANKS[bank];
    const base = [];
    for (let k = 0; k < 8; k++) {
        const pm = b && b.knobs ? b.knobs[k] : null;
        const v = S.bankParams[t] && S.bankParams[t][bank] ? S.bankParams[t][bank][k] : 0;
        const n = pm ? knobRingNorm(pm, v) : null;
        const cell = n == null ? { kind: 'blank', label: '' } : { kind: 'valsq', label: '', text: '', ringNorm: n };
        if (n != null) markSeqAuto(cell, bank, k, knobAltOn(k), null);     /* an active lane blinks it */
        base.push(cell);
    }
    return audioBankCells(bank, base);
}
for (const _b of [0, 1, 2, 3, 4, 5, 7, BANK_REMIX, BANK_INPUT]) registerRingCells(_b, () => audioRingCells(_b));
function audioBankCellsRaw(bank, cells) {
    const t = S.activeTrack;
    if (!isSampledTrack(t)) return cells;
    const B = { kind: 'blank', label: '' };
    if (bank === BANK_REMIX) return rmxBankCells(t);
    if (bank === BANK_INPUT) return S.trackPadMode[t] === PAD_MODE_AUDIO ? inputBankCells(t) : cells.map(() => B);
    if (bank === 0) {
        if (!audioSliceMode(t)) return auLoopBankCells(t);
        /* a Slicer's clip is a sequence like a MIDI clip's: its CLIP bank,
         * Legato left out (a step holds one chop), >Seq where Import was */
        const seq = { kind: 'action', oneWay: true, label: '>Seq', name: 'Slices to Sequence', text: '->', opens: true,
                      btnPhase: triggerPhase('seq', S.knobTouched === 7) };
        return [cells[0], cells[1], cells[2], B, cells[4], cells[5], cells[6], seq];
    }
    if (bank === 1) return cells.map((c, k) => ((k === 0 || k === 1 || k === 7) ? B : c));
    /* LIVE ARP: Oct is Step, a chop per repeat (Josh, 2026-10-28) */
    if (bank === 5 && cells[2]) {
        const v = S.bankParams[t][5][2] | 0;
        cells = cells.slice();
        /* its own -15..+15 list: Oct's -4..+4 left the arc and the ring
         * pinned at the ends while the value went on (Josh, 2026-10-28) */
        const opts = [];
        for (let i = -15; i <= 15; i++) opts.push(i === 0 ? '--' : (i > 0 ? '+' : '') + i);
        cells[2] = withTouchArc(Object.assign({}, cells[2], { label: 'Step', name: 'Step (slices per repeat)',
                                                 kind: 'valsq', text: v === 0 ? '--' : (v > 0 ? '+' : '') + v,
                                                 options: opts, sel: v + 15, ringNorm: (v + 15) / 30 }), true);
    }
    return cells;
}

/* ------------------------------------------------------------------ */
/* Parameter bank definitions                                           */
/* ------------------------------------------------------------------ */

/* THE BANK HEADER (Josh, 2026-09-05): [glyph] NAME ............ T3[OB]
 *
 * The glyph on the left says what the bank CONTROLS; the far right names the
 * TRACK and, in brackets, its INSTRUMENT. The track is there because of the
 * LATCH — a latched card holds the screen indefinitely and the track row is
 * out of sight (2026-08-25); it used to be a 'Tr3 - ' prefix on the left. The
 * alt-param chevron that sat at x=121 is gone, and with it the fixed text
 * budget: drawKitBankHeader measures the right label and gives the name the
 * rest. The STEP, SOUND + CONFIG and MACROS pages wear the same header
 * (2026-09-03: "just like pre-existing ones"). */
export function bankHeaderGlyph(bank, padMode) {
    const mode = padMode === undefined ? S.trackPadMode[S.activeTrack] : padMode;
    if (bank === BANK_SOUND) return 'audio';
    /* CONFIG wears no glyph, like the TRACK CONFIG menu it shows (Josh,
     * 2026-09-25: "get rid of the little icon on the header left"). */
    if (bank === BANK_CONFIG) return null;
    if (bank === BANK_MACROS || bank === BANK_AUTOMATION) return 'perf';
    /* Bank 0 is CLIP on a melodic track and DRUM LANE on a drum one; bank 7 is
     * ALL LANES (a Conductor's bank 0 is CONDUCT and keeps the note pair). */
    if (mode === PAD_MODE_DRUM && bank === 7) return 'lanes';
    if (mode === PAD_MODE_DRUM && bank === 0) return 'drum';
    if (mode !== PAD_MODE_CONDUCT && mode !== PAD_MODE_DRUM && bank === 0) return 'clip';
    return 'seq';        /* note fx, harmony, delay, arps, step, rpt groove, conductor */
}
/* The HEADER's glyph: ALL LANES blinks its icon (the list never blinks). */
function headerGlyphNow(bank) {
    const g = bankHeaderGlyph(bank);
    return (g === 'lanes' && Math.floor(S.clockMs / 220) % 2 !== 0) ? 'lanesOff' : g;
}
/* The right label. `bare` = the resting track overview, whose TRACK ROW already
 * names the track (Josh, 2026-08-31: "it's redundant") — it keeps only the
 * instrument. Session view has no track to name. */
/* A bank with jog pages says which page in its header, as MIX does: "T3[OB-Xd]
 * 2/3". SEQ ARP / LIVE ARP: settings, Arp Steps pitch, Arp Steps velocity.
 * RPT GROOVE: Velocity, Nudge. null (the plain header) for any other bank. */
export function bankPagesRight(bank) {
    if (S.sessionView) return null;
    const t = S.activeTrack;
    let mark = null;
    if (arpStepsBank(S.trackPadMode[t], bank)) mark = (!S.stepIntervalMode ? 1 : S.arpVelPage ? 3 : 2) + '/3';
    else if (bankHasAltParams(t, bank)) mark = (S.altMode ? 2 : 1) + '/2';
    if (!mark) return null;
    const r = bankHeaderRight(false);
    return (r ? r + ' ' : '') + mark;
}
export function bankHeaderRight(bare) {
    if (S.sessionView) return '';
    /* A hold-jump from the AUTOMATION bank: this bank is TEMPORARY — say so,
     * and which step of the lane the knob will set ("<AUTO S7"). */
    if (autoHoldJumpActive()) {
        const cy = S.autoCycle;
        return '<AUTO S' + (autoHoldJumpStep() - (cy ? cy.off : 0) + 1);
    }
    /* a region's clip editor: the region, in place of the instrument */
    const region = songClipEdLabel();
    if (region) return region;
    const instr = '[' + (S.instrAbbrev || '--') + ']';
    return bare ? instr : 'T' + (S.activeTrack + 1) + instr;   /* T3[OB-Xd] — no space (Josh) */
}
/* The instrument mark for the active track — a Schwung track's module by its
 * full NAME (drawKitBankHeader shortens it to the room the bank name leaves),
 * else the route's mark (MV3, CH5, TR2, CNDT…) — a CACHE, refreshed by the
 * tick once a second and forced (`S.instrAbbrevAt = 0`) on a track switch or
 * an instrument change. The header draws every frame; the module id is a
 * shadow_get_param round-trip (~2.9 ms), which must never sit on a draw path. */
export function refreshInstrAbbrev() {
    const t = S.activeTrack;
    const v = instrValueFor(t) | 0;
    let a = '--';
    if (v === INSTR_SCHWUNG) {
        const ref = engineLoadedModule(schSlotForTrack(t), 'synth');
        a = ref ? engineGeneratorName(moduleIdOf(ref)) : '--';
    } else if (v >= 0 && v <= INSTR_MOVE_MAX)                a = 'MV' + (v + 1);
    else if (v >= INSTR_MIDI_CH && v <= INSTR_MIDI_CH + 15)  a = 'CH' + (v - INSTR_MIDI_CH + 1);
    else if (v >= INSTR_TRACK && v <= INSTR_TRACK + 7)       a = 'TR' + (v - INSTR_TRACK + 1);
    /* ⚠ A Conductor keeps its PARKED route, so without this the header named
     * whatever instrument it used to point at — e.g. [OBXD] on a track that
     * plays nothing. */
    else if (v === INSTR_CONDUCT)                            a = 'CNDT';
    else if (v === INSTR_AUDIO)                              a = 'AUD';
    else if (v === INSTR_SLICER)                             a = 'SLCR';
    S.instrAbbrev = String(a || '--');   /* as declared: the OLED's font uppercases, the Screen view does not */
    S.instrAbbrevAt = S.clockMs + 1000;
}

/* What track `t` plays, in full — the generator's own name on a Schwung track
 * ("no instrument" when it has none yet), else what the Instmt/Dest row says:
 * Move 3, MIDI Ch 5, Track 2, Conductor, None. One param read; for a moment
 * you were just told about, never a draw path. */
export function trackInstrName(t) {
    const v = instrValueFor(t) | 0;
    if (v !== INSTR_SCHWUNG) return fmtInstr(v);
    const id = moduleIdOf(engineLoadedModule(schSlotForTrack(t), 'synth'));
    return id ? engineGeneratorName(id) : 'No instrument';
}

/* The automation circle on a bank card's cell, for a knob on the seq: list. */
/* A bank knob's value while a step is held: what its lane plays at that step
 * (autoHeldValue), else `val`. */
function heldKnobVal(bank, k, alt, val) {
    const tg = seqAutoTargetForKnob(S.activeTrack, bank, k, alt);
    const hv = tg ? autoHeldValue(tg) : null;
    return hv ? Number(hv.wire) : val;
}
/* A bank knob's cell with the LANE IN FOCUS applied (autoLaneFocus): the lock
 * mark when it is the lane's knob; while a step is held, every knob with a
 * lane shows what it plays there instead of where the knob sits. `hi` =
 * highlight this cell (the focus lane's, while held). */
function kitFocusCell(knob, val, bank, k, focus) {
    const on = !!focus && seqAutoTargetForKnob(S.activeTrack, bank, k, false) === focus.target;
    const cell = kitCellForKnob(knob, heldKnobVal(bank, k, false, val));
    if (on) cell.lock = true;
    return { cell, hi: on && focus.wire != null };
}
function markSeqAuto(cell, bank, k, altMode, focus) {
    const t = S.activeTrack;
    const tg = bankAutoTarget(t, bank, k, altMode);
    if (!tg) return false;
    const st = automationStateFor(t, effectiveClip(t), tg);
    if (st) cell.auto = st.active ? 'auto' : 'auto-off';
    /* The lane a jump came from (autoLaneFocus): the lock mark, and true so
     * the caller can show the held step's value in the cell. */
    if (focus && focus.target === tg) { cell.lock = true; return true; }
    return false;
}

function drawBankHeading(name, showTrack, bareHdr, rightOverride) {
    /* bareHdr: the resting track overview draws the TRACK ROW, which already
     * names the active track (Josh, 2026-08-31: "it's redundant — you can see
     * active track on the track number row") — its right label keeps only the
     * instrument. Bank cards name the track: a latched card holds the screen
     * with no track row in sight (2026-08-25). */
    /* session view's mixer pages are AUDIO banks whatever the track's bank is */
    drawKitBankHeader(bankHeadingText(name), S.sessionView ? 'audio' : headerGlyphNow(S.activeBank),
                      rightOverride != null ? rightOverride : bankHeaderRight(bareHdr));
}
/* The heading STRING. The Conductor's blinking "C-" prefix is gone (Josh,
 * 2026-09-26: "get rid of conductor track "C-" append at front in heading and
 * overlay"), so this is the name as given; kept as the one seam the bank
 * header and the STEP page share. */
function bankHeadingText(name) {
    /* an Audio track's input take: REC / WAIT on every heading of its track */
    return S.sessionView ? name : name + (auRecTag(S.activeTrack) || '');
}

/* Vestigial: secondary banks (LIVE ARP / AUTOMATION / REPEAT GROOVE) now use
 * the same filled black-on-white header as everything else (Josh's call,
 * 2026-07-18). Kept so call sites stay stable. */
function drawBankHeadingInverted(name, showTrack, bareHdr) {
    drawBankHeading(name, showTrack, bareHdr);
}

/* Conductor bank render: standard white bank header + a 2x4 (2 rows x 4 cols)
 * grid of per-track cells labeled Tr1..Tr8, value rendered under each label.
 * Column/row metrics + col4() fixed-width cells + touched-knob highlight match
 * the standard 8-knob bank overview (colX = 4 + (i%4)*30, rowY = 12 | 36, value
 * at rowY+12; cell i is filled and rendered inverted when S.knobTouched === i —
 * same idiom as the drum-lane / ALL-LANES overviews). valFn(trackIdx) -> short
 * string. The Conductor's own track cell shows inertLabel instead of a value. */
function drawConductTrackGrid(header, valFn, inertLabel, footer) {
    /* Canvaskit grid: one value square per track, Tr# label strips, touched
     * cell swaps its label to the value and the header to "TRACK N". */
    const cells = [];
    for (let i = 0; i < 8; i++) {
        if (i === S.activeTrack) {
            /* activeTrack is the Conductor whenever these banks render */
            cells.push({ kind: 'blank', label: inertLabel });
        } else {
            cells.push({ kind: 'valsq', label: 'Tr' + (i + 1),
                         name: 'Track ' + (i + 1), text: String(valFn(i)) });
        }
    }
    drawKitPage(header, cells, false, footer);
}

/* Conductor two-state grid (RESPONDER, WHEN): one two-state cell per track,
 * drawn by toggleCell — so RESPONDER's ON/off is a TOGGLE bar (like the DELAY
 * Retrig toggle) and WHEN's Now/Next, a pair of words, is an enum box that
 * prints the word inside the cell. (WHEN used to hand the words to the big
 * value face, which is sized for numbers: "Next" overflowed its 32px cell and
 * ran into the next one.) The Conductor's own cell and drum tracks (which
 * never respond) stay blank — distinct from an "off" track. */
function drawConductToggleGrid(header, onFn, footer, onText, offText) {
    if (onText == null) { onText = 'ON'; offText = 'off'; }
    const cells = [];
    for (let i = 0; i < 8; i++) {
        if (i === S.activeTrack) {
            cells.push({ kind: 'blank', label: 'Cndct' });
        } else if (S.trackPadMode[i] === PAD_MODE_DRUM) {
            cells.push({ kind: 'blank', label: 'Tr' + (i + 1) });
        } else {
            const on = !!onFn(i);
            cells.push(toggleCell('Tr' + (i + 1), 'Track ' + (i + 1), on, onText, offText));
        }
    }
    drawKitPage(header, cells, false, footer);
}

/* A two-state cell, drawn by the SPLIT rather than by whoever wrote the literal.
 *
 * ⭑ Every hand-written toggle on this screen family goes through here, so the
 * pill/bar decision is made once from the two strings the cell will actually
 * show. Written as a helper the moment the pill was adopted, because the
 * alternative was six literals each carrying a `kind` that an author had to get
 * right — and the one that gets it wrong is invisible: a pill on a word pair
 * still draws, still toggles, and just stops saying which word.
 *
 * See isBooleanPair in ui_cells.mjs for the rule and why both halves must
 * qualify. Track View's toggles are the reason the vocabulary is case-insensitive
 * — the Conductor grid spells its states 'ON' and 'off'.
 */
function toggleCell(label, name, on, onText, offText) {
    if (!isBooleanPair(onText, offText)) {
        /* A pair of WORDS takes the enum box, which PRINTS the word. The bar it
         * used to take showed a fill level and nothing else, so Reverse Style
         * read as "full" or "empty" and you had to hold the knob to find out
         * whether that meant Step or Audio. `options`/`sel` come with it so the
         * turn-to-reveal picker still works. */
        return { kind: 'enumsq', label, name, text: on ? onText : offText,
                 options: [offText, onText], sel: on ? 1 : 0 };
    }
    return { kind: 'pill', label, name, text: on ? onText : offText,
             norm: on ? 1 : 0 };
}

/* Full-height dithered (checkerboard) bar — the "Thru" state in the step
 * editors: velocity passes through, so the bar reads as present-but-soft. */
function drawThruBar(x, w, top, bot) {
    for (let yy = top; yy <= bot; yy++)
        for (let xx = x + ((x + yy) & 1); xx < x + w; xx += 2)
            set_pixel(xx, yy, 1);
}

/* The enum/dir option-list overlay covers the 3 cells away from the touched
 * knob, so it must NOT appear on a bare orienting touch — only once the knob is
 * actually turned. knobTurnedTick[t] is reset to -1 on each touch-down and set
 * on turn, so `>= 0` means "turned since this touch began". It then stays up
 * until the finger lifts: knobTouched persists while physically held (the
 * post-turn highlight timeout in ui_tick is gated on knobPhysIdx). Returns the
 * index for drawKitEnumOverlay, or -1 to suppress. */
function enumOverlayIdx(t) {
    return (t >= 0 && S.knobTurnedTick[t] >= 0) ? t : -1;
}

/* The merged Note/Oct box spanning the K1+K2 widget span — shared by the
 * melodic step editor and the drum NOTE FX lane box so both read the same.
 * `name` is the note name in the big font; `sub` is an optional qualifier
 * (the lane's MIDI number, or "+2" for a chord step) alongside it in the
 * label font, the pair centred as a group. Inverts while either knob is
 * held. Falls back to an all-small line if the group overruns the box. */
function drawNoteBox(name, sub, invert) {
    kitHudTap('NoteBox', { name, sub, hi: !!invert });
    const BX = 6, BW = 52, BY = MV_ROW0_Y, BH = MV_KH;
    if (invert) fill_rect(BX, BY, BW, BH, 1);
    else        rectOutline(BX, BY, BW, BH, 1);
    const fg = invert ? 0 : 1;
    const s  = sub ? String(sub) : '';
    const sW = s ? mvWidth(s) + 3 : 0;      /* 3px gap before the qualifier */
    const fit = bigFit(name, BW - 4 - sW);
    if (fit) {
        const x = BX + Math.round((BW - fit.w - sW) / 2);
        bigPrint(x, BY + Math.floor((BH - MV_BIG_H) / 2), name, fg, fit.cond);
        /* baseline-align the small text with the bottom of the big glyphs */
        if (s) mvPrint(x + fit.w + 3, BY + Math.floor((BH - MV_BIG_H) / 2) + MV_BIG_H - 5, s, fg);
        return;
    }
    const line = s ? name + ' ' + s : name;
    mvPrint(BX + Math.round((BW - mvWidth(line)) / 2),
            BY + Math.floor((BH - 5) / 2), line, fg);
}

/* Canvaskit step-editor page (drum + melodic step hold): "STEP N" filled
 * header (touched knob swaps in the param name), kit grid, enum overlay on
 * top. `noteBox` (melodic) draws the merged Oct/Note box over the K1+K2
 * widget span; cells === null renders the empty-step notice. */
/* The STEP bank at rest: the mode's step-edit layout with every value `--`. */
/* ⚠ `ringBound` on every cell that IS a knob, and on no cell that isn't.
 * These are the STEP bank's cells with nothing held — every value reads '--'
 * because holding a step is what gives them one. The knobs are still THERE, so
 * their rings light at the floor to say which is which (Josh, 2026-09-19); the
 * two empty cells on the drum page are genuinely absent and stay dark. The
 * rings read these very cells, so the page and the LEDs cannot disagree. */
function stepBankIdleCells(drum) {
    const dash = (label, name, kind) =>
        ({ kind: kind || 'valsq', label, name, text: '--', ringBound: true });
    if (drum) {
        return [dash('Leng', 'Length'), dash('Vel', 'Velocity', 'arc'), dash('Nudg', 'Nudge', 'arcbip'),
                { kind: 'blank', label: '' }, dash('Iter', 'Iteration'), dash('Prob', 'Probability', 'arc'),
                dash('Ratch', 'Ratchet'), { kind: 'blank', label: '' }];
    }
    const smp = isSampledTrack(S.activeTrack);
    return [{ kind: 'blank', label: smp ? 'Slice' : 'Note', name: smp ? 'Slice' : 'Note', bigText: '--', ringBound: true },
            smp ? { kind: 'blank', label: '' } : { kind: 'blank', label: 'Oct',  name: 'Note', bigText: '--', ringBound: true },
            dash('Leng', 'Length'), smp ? { kind: 'blank', label: '' } : dash('Vel', 'Velocity', 'arc'), dash('Nudg', 'Nudge', 'arcbip'),
            dash('Iter', 'Iteration'), dash('Prob', 'Probability', 'arc'), dash('Ratch', 'Ratchet')];
}

function drawStepEditKitPage(title, cells, noteBox, footer, noStepHeld) {
    /* The bank card's map, set explicitly: this page is drawn from two places
     * (the STEP bank, and the reveal over any screen) and must look the same
     * from both — the kit's layout binding is whatever the LAST draw chose. */
    kitUseLayout('bank');
    const t = S.knobTouched;
    const touched = cells && t >= 0 && cells[t] && cells[t].name ? cells[t] : null;
    if (touched) {
        drawKitTouchedHeader(touched.name);
    } else {
        /* The bank heading, Conductor blink included — `title` is the bank's
         * plain name; the Conductor's C- form comes from the walk. */
        drawKitBankHeader(bankHeadingText(bankDisplayName(S.trackPadMode[S.activeTrack], BANK_STEP)),
                          'seq', bankHeaderRight(false));
        fill_rect(0, 9, 128, 1, 1);   /* solid rule (no bank context here) */
    }
    if (!cells) {
        if (noStepHeld) {
            /* Nothing held at all: knobs edit NOTHING (Josh, 2026-09-15 —
             * "knobs should only appear on oled when a step is held").
             * No cells, one centred line in the cell area in place of them;
             * the footer hint row stays (it still says how to get here). */
            const _txt = 'Hold step to edit';
            print(Math.max(0, Math.floor((128 - _txt.length * 6) / 2)), 30, _txt, 1);
            kitHudTap('Message', { big: '', lines: [_txt] });
            if (footer) drawKitHintRow(MV_FOOTER_Y, footer);
            return;
        }
        /* A step IS held but is empty: every knob reads `--` — spec §2, the
         * STEP bank. The layout is the mode's own, so the cells say what the
         * knobs WOULD edit. */
        drawKitCells(stepBankIdleCells(S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM), -1);
        if (footer) drawKitHintRow(MV_FOOTER_Y, footer);
        return;
    }
    drawKitCells(cells, t);
    if (noteBox != null) drawNoteBox(noteBox.name, noteBox.sub, (t === 0 || t === 1));
    const _ovi = enumOverlayIdx(t);
    drawKitEnumOverlay(cells, _ovi);
    drawKitValueOverlay(cells, _ovi);
    if (footer && !enumOverlayWouldDraw(cells, _ovi)) drawKitHintRow(MV_FOOTER_Y, footer);
}

/* Session-view MIXER page: the selected mixer mode across ALL EIGHT tracks, in
 * the same 8-cell shape as a clip param bank, so the mixer reads as one more
 * bank rather than a screen of its own.
 *
 * The widget per mode comes from SESS_KNOB_MODES: a level is a vertical FADER,
 * pan a BIPOLAR arc (its meaning is distance from centre, so centre must look
 * like centre), the sends plain arcs.
 *
 * ⚠ Values come from the CACHED `S.sessVolLevel[]`, never a fresh read: tick
 * already maintains it for the selected mode, and eight `get_param`s here would
 * cost ~23 ms of SPI round-trips per frame — see the param-roundtrip rule.
 * A track with no mixer position (routed to MIDI/EXT, or a Schwung track with no
 * slot) has nothing to show, so its cell is BLANK — deliberately distinct from a
 * track sitting at zero, which draws an empty widget. */
function drawSessionMixerPage() {
    /* The bank card's map, set explicitly — the kit's layout binding is
     * whatever the LAST draw chose, and a module editor leaves it on its own. */
    kitUseLayout('bank');
    const mode = SESS_KNOB_MODES[S.sessKnobMode];
    const cells = sessMixerCells(mode);
    if (mode.widget === 'vbar') { drawSessionFaderRow(cells, mode); return; }

    /* Pan / sends: the kit grid of arcs, but WITHOUT drawKitPage's floating
     * zoom box (Josh: "we can lose the big knob pop-ups for pan and sends").
     * On a param bank that box is the read-out; here it is noise — it covers
     * three of the eight tracks the page exists to compare, to magnify a number
     * the header is already showing. So the header carries the value instead,
     * exactly as the fader row does, and all eight arcs stay visible.
     *
     * The enum overlay goes with it: these cells have no options, so it would
     * draw nothing anyway — calling neither is clearer than relying on that. */
    const t = S.knobTouched;
    const touched = (t >= 0 && cells[t] && cells[t].name) ? cells[t] : null;
    if (touched) drawKitTouchedHeader(touched.name + '  ' + touched.text);
    else drawBankHeading(mode.label, false, false, sessMixerPageMark(mode));
    drawKitCells(cells, t);
    drawKitHintRow(MV_FOOTER_Y, touched && touched.opens ? [['CLK', mode.label]]
                                                          : sessionMixerHints(mode));
    /* an EQ knob in hand: that track's EQ curve over the page */
    const _et = sessStripCardTrack();
    if (_et >= 0) drawStripEqCard(sessStripCardVals(_et), cells[_et], mode.key);
}
/* The track the Session mixer's EQ curve card is for, or -1: an EQ band's
 * page, that track's knob in hand or just turned / released, its strip read. */
export const SESS_STRIP_LINGER_MS = 700;
export function sessStripCardTrack() {
    const mode = SESS_KNOB_MODES[S.sessKnobMode];
    if (!S.sessionView || !mode || !mode.eq) return -1;
    const t = S.knobTouched >= 0 && S.knobTouched < NUM_TRACKS ? S.knobTouched
            : (S.sessStripTrack >= 0 && nowMs() - S.sessStripTurnAt < SESS_STRIP_LINGER_MS) ? S.sessStripTrack : -1;
    if (t < 0 || S.sessStripValsFor !== t || !S.sessStripVals) return -1;
    const c = sessMixerCells(mode)[t];
    return (c && c.kind !== 'blank' && c.kind !== 'xbox') ? t : -1;
}
/* Track t's EQ for the card: its strip as read on touch, the band on this page
 * live from the cache (the knob may be turning). */
function sessStripCardVals(t) {
    const mode = SESS_KNOB_MODES[S.sessKnobMode];
    const v = Object.assign({}, S.sessStripVals);
    if (mode && mode.strip && S.sessVolLevel[t] >= 0) v[mode.key] = sessLevelReal(mode, S.sessVolLevel[t]);
    return v;
}
/* The session mixer's eight cells for one mode: what drawSessionMixerPage
 * draws, and what the click asks (sessMixerCellOpens), so the gate and the
 * screen cannot disagree. */
export function sessMixerCells(mode) {
    const cells = [];
    for (let t = 0; t < NUM_TRACKS; t++) {
        const label = 'Tr' + (t + 1);
        const isMidi = S.trackRoute[t] === 2 && !(S.trackMidiTo[t] | 0) &&
                       (mode.key === 'volume' || mode.key === 'pan');
        const hasPos = (S.sessVolBus[t] > 0) || isMidi ||
                       (S.trackRoute[t] === 0 && (S.sessVolSlots[t] | 0) !== 0);
        const v = S.sessVolLevel[t];
        /* ⭑ A track ROUTED TO ANOTHER TRACK is INERT here BY DESIGN — its audio
         * is the destination's, so the destination's strip is its strip. That
         * is a different fact from "no position yet" (a Schwung track with no
         * slot), which stays blank: an X box says "nothing to mix HERE, on
         * purpose" (2026-09-04, the routed-track disabled-states check). */
        const _dest = S.trackRoute[t] === 2 ? (S.trackMidiTo[t] | 0) : 0;
        if (!hasPos && _dest > 0) {
            cells.push({ kind: 'xbox', label, name: 'TRACK ' + (t + 1) + ' > TRACK ' + _dest, text: 'ROUTED' });
            continue;
        }
        if (!hasPos || !(v >= 0)) { cells.push({ kind: 'blank', label }); continue; }
        /* THE CHANNEL STRIP: its own cell (an EQ gain bipolar about 0 dB; the
         * comp's gain reduction a dot on its arc). The cache holds an EQ gain
         * offset — sessLevelReal undoes it. */
        if (mode.strip) {
            const cell = stripCell(mode, sessLevelReal(mode, v), S.sessCompGr ? S.sessCompGr[t] : NaN);
            cell.label = label; cell.name = 'TRACK ' + (t + 1) + ' ' + mode.label;
            cell.text = String(cell.text).toUpperCase();
            const _stg = sessStripTargets(S, t, mode.key);
            if (_stg.length) {
                const st = automationStateFor(t, effectiveClip(t), _stg[0].target);
                if (st) cell.auto = st.active ? 'auto' : 'auto-off';
            }
            cells.push(cell);
            continue;
        }
        /* A MIDI track's volume reads as its CC value (0..127), not a gain. */
        const cell = { label, name: 'TRACK ' + (t + 1) + ' ' + mode.label,
                       text: (isMidi && mode.key === 'volume') ? String(Math.round((v / mode.max) * 127))
                                                              : String(mode.fmt(v)).toUpperCase() };
        /* The strip is automatable (2026-09-04): the circle, from the first
         * of its targets (a multi-slot track's slots move together). */
        const _tgs = sessStripTargets(S, t, mode.key);
        if (_tgs.length) {
            const st = automationStateFor(t, effectiveClip(t), _tgs[0].target);
            if (st) cell.auto = st.active ? 'auto' : 'auto-off';
        }
        /* A send: touch + click opens that send's effects (Josh, 2026-10-01),
         * so the cell wears the corner brackets that say so. */
        if (mode.key === 'send_a' || mode.key === 'send_b') cell.opens = true;
        if (mode.widget === 'arcbip') {
            /* -1..+1 around centre, which is what the bipolar arc draws from. */
            cell.kind = 'arcbip';
            cell.signed = (v - 0.5) * 2;
        } else {
            cell.kind = mode.widget;          /* 'vbar' (level) or 'arc' (sends) */
            /* ⭑ A FADER'S BAR SHOWS TRAVEL, NOT GAIN. Left linear, the bar
             * would sit at half height while the knob sits at 80% of its
             * throw, because unity is 1.0 of a 0..2 range. See THE FADER LAW
             * in ui_engine.mjs. */
            cell.norm = mode.fader ? faderGainToTravel(v)
                                   : (mode.max > 0 ? v / mode.max : 0);
        }
        cells.push(cell);
    }
    return cells;
}
/* On the SEND A / SEND B page: does track t's cell take touch + click to the
 * send's effects (Josh, 2026-10-01)? The cells that draw with brackets. */
export function sessMixerCellOpens(t) {
    const mode = SESS_KNOB_MODES[S.sessKnobMode];
    if (!mode || (mode.key !== 'send_a' && mode.key !== 'send_b')) return false;
    const c = sessMixerCells(mode)[t];
    return !!(c && c.opens);
}
/* The session mixer pages wear the bank-card chassis (Josh, 2026-09-05: "aligned
 * with track bank UI organization and aesthetics"): the glyph header, the kit
 * cells, and the footer canon. They show only while a knob is touched, which
 * keeps the bank map shut and the jog turn walks nothing — so Back is the one
 * pair (a touched SEND cell adds its CLK, above). */
function sessionMixerHints(mode) {
    /* EQ's four bands are pages the jog turns: JOG PAGE, as every paged screen.
     * No BACK OUT: the mixer shows only while a knob / the jog is touched, and
     * a Back tap in Session View does nothing (_backTap's "Session view home") */
    return (mode && mode.eq) ? [['JOG', 'PAGE']] : [];
}
/* A paged mixer bank's "n/N" for the header's right side (the audio editors'
 * mark), or undefined: EQ's four bands. */
export function sessMixerPageMark(mode) {
    if (!mode || !mode.eq) return undefined;
    const eqs = SESS_KNOB_MODES.filter((m) => m && m.eq);
    return (eqs.indexOf(mode) + 1) + '/' + eqs.length;
}

/* Levels get their OWN layout: eight tall faders in one row, not the 4x2 kit
 * grid. A mixer is read by comparing heights across tracks, and that comparison
 * only works when the strips are side by side on one axis — split over two rows
 * you are comparing four faders with four other faders somewhere else.
 * The kit grid stays right for pan and the sends, where each cell is a small
 * arc that is legible at 32px and meaningless at 16.
 *
 * 8 columns x 16px = the full 128. The fader is 8px wide, centred, leaving 4px
 * of air each side so adjacent strips never touch. A unity tick sits at the
 * halfway mark (levels are 0..2x, so unity is mid-throw by construction — see
 * SLOT_LEVEL_MAX) because "am I above or below unity" is the question a mixer
 * is actually asked. */
function drawSessionFaderRow(cells, mode) {
    const t = S.knobTouched;
    const touched = (t >= 0 && cells[t] && cells[t].name) ? cells[t] : null;
    if (touched) drawKitTouchedHeader(touched.name + '  ' + touched.text);
    else drawBankHeading(mode.label, false);
    drawKitHintRow(MV_FOOTER_Y, sessionMixerHints());

    /* BOT/LBL_Y moved up 7 rows on 2026-09-05 so the hint footer (row 57) fits
     * under the labels, as on every other bank card. */
    const COLW = 128 / 8, FW = 8, TOP = 14, BOT = 47, LBL_Y = 49;
    /* ⭑ Where the UNITY MARK sits on the rail. Under the old linear law this
     * was 0.5 — halfway up, which is the tell that the law was not a fader's.
     * The fader law puts it at 0.80, where a console's unity line is. */
    const unity = mode.fader ? faderGainToTravel(1.0)
                             : (mode.max > 0 ? (1.0 / mode.max) : -1);
    /* TURNING is what asks for a number. The strip being moved swaps its track
     * number for its VALUE and swaps back once the turn goes quiet; touch alone
     * keeps the label, which is what tells you WHICH strip you are on.
     * (Josh: "turn initiates value display, touch falls back to track label".) */
    const lk = S.sessVolLastKnob;
    /* Liveness is the PHYSICAL TOUCH, not a timer: the value shows while the
     * knob is held and the number is back the instant you let go (Josh). A
     * timeout left the reading hanging around after the hand had moved on, which
     * makes the row look stale rather than live.
     *
     * `knobTouched` persists for the whole hold (see the note above drawKitPage),
     * so this is exactly "while my finger is on it". A turn that somehow arrives
     * with no touch — injected MIDI, a knob not reporting capacitance — simply
     * shows no value; the page and its header still update, so nothing is lost. */
    const valueLive = lk >= 0 && S.knobTouched === lk;
    kitHudTap('KitCells', { cells: cells.map((c, i) => !c || c.kind === 'blank' ? null
        : c.kind === 'xbox' ? { kind: 'opaque', label: String(i + 1), name: 'Track ' + (i + 1), text: 'routed' }
        : Object.assign({}, c, { kind: 'vbar', label: String(i + 1) })),
        /* the strip a finger is on, as the OLED marks it (its number inverted)
         * — a touch alone counts; the turn only adds the live value */
        touched: t >= 0 && cells[t] ? t : -1 });

    for (let i = 0; i < cells.length && i < 8; i++) {
        const c = cells[i];
        const cx = Math.round(i * COLW);
        const fx = cx + Math.round((COLW - FW) / 2);
        if (c.kind === 'xbox') {
            /* The routed track's inert mark: a cross where its fader would
             * stand, drawn (not framed) so it cannot be read as a fader at
             * zero — see drawSessionMixerPage. */
            const xa = fx + 1, xb = fx + FW - 2, ya = TOP + 12, yb = BOT - 12;
            plotLine(xa, ya, xb, yb, 1);
            plotLine(xb, ya, xa, yb, 1);
        } else if (c.kind !== 'blank') {
            drawVFader(fx, TOP, FW, BOT - TOP, c.norm || 0, unity);
            /* The automation mark, as every kit cell carries it (filled =
             * active, empty = deactivated): the arc modes get it from the kit
             * grid; the fader row draws it above the fader (Josh, 2026-09-05:
             * session knobs at parity with the track-view knobs). */
            if (c.auto === 'auto' || c.auto === 'auto-off') drawAutoMarkAt(fx + (FW >> 1), TOP - 4, c.auto === 'auto');
        }
        if (valueLive && lk === i && c.kind !== 'blank' && c.kind !== 'xbox') continue;  /* drawn last */
        const lbl = String(i + 1);
        const lw = mvWidth(lbl);
        const lx = cx + Math.round((COLW - lw) / 2);
        if (t === i) {
            fill_rect(cx, LBL_Y - 1, Math.round(COLW), 9, 1);
            mvPrint(lx, LBL_Y, lbl, 0);
        } else {
            mvPrint(lx, LBL_Y, lbl, 1);
        }
    }

    /* The live value goes on LAST and on TOP. Centred on a 16px column it will
     * overhang for the wider readings ("1.25X"), so it needs to be painted over
     * its neighbours' numbers rather than under them — which only works if every
     * neighbour is already down. Its own patch of background is cleared first so
     * the overhang stays readable. */
    if (valueLive && lk >= 0 && lk < cells.length && cells[lk] && cells[lk].kind !== 'blank') {
        const txt = cells[lk].text || '';
        const w = mvWidth(txt);
        let x = Math.round(lk * COLW) + Math.round((COLW - w) / 2);
        if (x < 0) x = 0;
        if (x + w > 128) x = 128 - w;
        /* HIGHLIGHTED while live: inverted, the same "this one is active" idiom
         * the touched label strip uses. It has to win against seven other
         * numbers on the same line and it is transient, so plain white-on-black
         * left it reading as just another label. The 1px bleed around the text
         * is what makes it a block rather than an outline. */
        fill_rect(x - 1, LBL_Y - 1, w + 2, 9, 1);
        mvPrint(x, LBL_Y, txt, 0);
    }
}

/* Shared canvaskit page entry: touched non-blank cell inverts the header to
 * its full param name (label strip below swaps to the value); resting state
 * goes through the standard heading helpers (C- blink, page bar, alt arrow). */
/* The hint row for a TRACK-VIEW bank card.
 *
 * ⭑⭑ EVERY PAIR NAMES A GESTURE THE INPUT CODE ACTUALLY IMPLEMENTS, and the
 * two conditional ones are conditional because the gesture is:
 *
 *   HLD  BANKS   holding the jog shows the bank pad map (bankMapBegin) —
 *                not while a knob is touched (bankMapArmable), and never on a
 *                door bank. The jog TURN walks nothing since 2026-10-04.
 *   (SEQ ARP / LIVE ARP's Arp Steps and RPT GROOVE's Nudge are jog pages
 *   since 2026-11-20, marked n/N in the header like MIX: no hint.)
 *   CLK ZOOM ... the single-knob alts (Zoom, Nudge, Revrs, Algo, ClkFb) flip
 *                on touch + click and say so while their knob is touched.
 *                No plain jog click has a bank meaning here any more.
 *   BACK OUT     a Back TAP rises one level: it clears alt mode, then the
 *                latch/bank display, then leaves the card. OUT and not EXIT --
 *                see MV_FOOTER_CANON, where the two are deliberately different
 *                words for different destinations.
 *
 * ⚠ THE WORDS ARE CUT TO THE 86px FLOW BUDGET (see hintPairWidth). KNB+CLK
 * NUDGE is 67 and KNB+CLK VELOCITY 78, so beside either HLD BANKS does not
 * fit and is the pair dropped.
 *
 * ⭑ SHFT TRK WAS DROPPED 2026-08-30 (Josh): Shift+jog steps the active track in
 * EVERY view, so it is a property of the instrument rather than of this page,
 * and the footer is for what is true HERE. It never fit the budget anyway. Its
 * removal is also what buys the page-specific pairs room to survive the fit
 * rule.
 *
 * ⚠ NOT HINTED, deliberately, though they exist: Delete+jog (bank resets),
 * Shift+Delete+jog. They are destructive or
 * modal-adjacent chords, the row holds three pairs before BACK claims the
 * right edge, and a hint that has to be dropped by the fit rule is worse than
 * one never offered. Most-important-first is the ordering contract; these are
 * not the most important three.
 *
 * ⚠ The row is CHROME. Nothing here reads or changes input state. */
/* HLD BANKS where the held jog would show the bank map: no knob touched (a
 * touched knob owns the click) and not a door bank (its screen owns it). */
function mapClickHints(bank) {
    if (S.knobTouched >= 0 || S.sessionView || bankIsDoor(S.trackPadMode[S.activeTrack], bank)) return [];
    return [['HLD', 'BANKS']];
}
export function bankPageHints(bank) {
    /* A touched TRIGGER knob says how to fire it, as stock's footer does. A
     * Slicer's CLIP bank is a MIDI clip's with >Seq on K8, no Legato or
     * Import (found on the device: it read CLK LEGATO); an Audio clip's has
     * no triggers. */
    /* Shift held: every click below needs Shift UP (ui_input_cc's click
     * handlers), so none is named. Under a held step, releasing Shift is the
     * POINT/PUNCH tap — that is what the row says (hints audit, 2026-11-16). */
    if (S.shiftHeld && !S.sessionView)
        return stepHoldEstablished() && bank !== BANK_STEP ? [autoShiftHint()] : [];
    const au = isSampledTrack(S.activeTrack);
    if (au && bank === 0 && !S.sessionView) {
        if (audioSliceMode(S.activeTrack) && S.knobTouched === CROP_KNOB) return [['CLK', 'CROP']];
        if (audioSliceMode(S.activeTrack) && S.knobTouched === 7) return [['CLK', '>SEQ']];
    }
    if (!au && bank === 0 && S.knobTouched === LGTO_KNOB && !S.sessionView) return [['CLK', 'LEGATO']];
    if (!S.sessionView && ((!au && bank === 0 && S.knobTouched === CROP_KNOB) ||
            (bank === 7 && S.knobTouched === ALL_LANES_CROP_KNOB &&
             S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM))) return [['CLK', 'CROP']];
    if (!au && bank === 0 && S.knobTouched === IMPORT_KNOB && !S.sessionView) return [['CLK', 'IMPORT']];
    /* REMIX: K3 opens Presets…, K6 / K7 say what a click turns them to */
    if (!S.sessionView && bank === BANK_REMIX && isSampledTrack(S.activeTrack)) {
        if (S.knobTouched === 2) return [['CLK', 'PRESETS']];
        if (S.knobTouched === 5) return [['CLK', ['RATE', 'VEL', 'STUTR'][S.rmxK6 | 0]]];
        if (S.knobTouched === 6) return [['CLK', S.rmxK7 ? 'GAPS' : 'DEPTH']];
    }
    /* ...and a touched SINGLE-ALT knob says what a click switches it to. */
    if (!S.sessionView && S.knobTouched >= 0) {
        const a = knobAltOnTrack(S.activeTrack, S.trackPadMode[S.activeTrack], bank, S.knobTouched);
        if (a) return [['CLK', (knobAltOn(auAltBit(S.activeTrack, bank, S.knobTouched)) ? a[0] : a[1]).toUpperCase()]];
    }
    /* ⭑ While a step is HELD the jog means something else (spec §2): on any
     * other bank a right turn REVEALS the step's page — so the pair says so,
     * in the same slot, and HLD BANKS (which the hold suspends) is not shown.
     * On the STEP bank itself the jog does nothing under a hold: no pair. */
    const held = stepHoldEstablished();
    /* A held step's knob turn writes a lock: a PUNCH, or — Shift tapped — a
     * POINT. The pair names what a tap switches TO, and comes FIRST (it was
     * cut by the fit rule behind JOG STEP + BACK on every card). Not on the
     * STEP bank: its knobs edit the step itself and write no lock, and its
     * jog does nothing under a hold — no pair there. heldStepHints drops BACK. */
    const hints = held ? (bank !== BANK_STEP ? heldStepHints() : []) : mapClickHints(bank);
    if (!held) hints.push(['BACK', 'OUT']);
    return hints;
}

/* A knob with a single alt answers touch + click (KNOB_ALTS), so its cell
 * wears the corner brackets, as the trigger cells do (Josh, 2026-10-04: "the
 * alt knobs should have the corner indicators to indicate that they respond
 * to touch click"). Main or alt, the brackets stay: either way a click flips. */
function markKnobAlts(cells, bank) {
    const pm = S.trackPadMode[S.activeTrack];
    for (let k = 0; k < cells.length; k++)
        if (cells[k] && knobAltOnTrack(S.activeTrack, pm, bank, k)) cells[k].opens = true;
    return cells;
}

/* A frame round `n` cells of the bottom row from cell k: the params inside
 * belong together (SAMPLE page 2's Tempo and Bars, the sample's own). It
 * runs in the clear rows above the widgets and below the labels, so it
 * touches neither the top row's labels nor the hint row. */
function drawSampleOwnFrame(k, n, hold, label) {
    const x = (k % 4) * MV_CELL_W, w = n * MV_CELL_W;
    const y = MV_ROW1_Y - 1, h = MV_LBL1_Y + MV_LBL_H + 2 - y;
    rectOutline(x, y, w, h, 1);
    /* the one that holds when Start or End moves — the other follows it — an
     * arrow at its label, as the Octatrack marks its priority (Josh,
     * 2026-11-13: "do 2", show which holds) */
    if (hold >= 0 && label) {
        const tw = fontWidth4x5(String(label).toUpperCase());
        const tx = Math.round((hold % 4) * MV_CELL_W + MV_CELL_W / 2 - tw / 2);
        const ty = MV_LBL1_Y + Math.floor((MV_LBL_H - 5) / 2);
        const ax = tx + tw + 1;                     /* after the label, pointing at it */
        set_pixel(ax, ty + 2, 1); fill_rect(ax + 1, ty + 1, 1, 3, 1); fill_rect(ax + 2, ty, 1, 5, 1);
    }
}

function drawKitPage(name, cells, inverted, footer, focusIdx) {
    /* BANK's map: this is davebox's own track-view bank card, which has no page
     * strip and so starts its grid a row higher. Must be first — every kit draw
     * call below reads the layout bindings. */
    kitUseLayout('bank');
    const t = S.knobTouched;
    /* A held step on the lane a jump came from HIGHLIGHTS its cell (the
     * touched look) while the header keeps saying where you are (<AUTO S#). */
    const hi = t >= 0 ? t : (focusIdx >= 0 ? focusIdx : -1);
    const touched = t >= 0 && cells[t] && cells[t].name ? cells[t] : null;
    if (touched) drawKitTouchedHeader(touched.name);
    else drawBankHeading(name, false, false, bankPagesRight(S.activeBank));
    /* ⚠ NO BANK-POSITION INDICATOR HERE, and it is a decision rather than an
     * omission. One was wired in on 2026-08-30 and taken straight back out:
     * "let's just get rid of the indicator row altogether." The jog opens a
     * NAMED picker, so the card already says which bank it is in words, and a
     * position strip repeats that in a form you have to count.
     * bankCyclePos() still exists for sound mode's param pages. */
    drawKitCells(cells, hi);
    /* ⭑ NO value zoom on a bank page (Josh, 2026-08-26: "i've been meaning to
     * retire that"). Turning a knob widget no longer throws a magnified copy of
     * the cell over the middle of the screen — the cell itself already updates,
     * and the header already swaps to the param's full name, so the zoom was
     * covering six other params to repeat what two of them were saying.
     * The ENUM/picker overlays stay: those show a scrolling list of options that
     * is not on screen otherwise, which is a different job. */
    const _ovi = enumOverlayIdx(t);
    /* Stand the hints down under the picker — it is a modal that states its own
     * affordance, and a half-covered hint row is worse than none. See
     * drawKitBankPage, which makes the same call for the same reason. */
    if (footer && !enumOverlayWouldDraw(cells, _ovi)) {
        drawKitHintRow(MV_FOOTER_Y, footer);
    }
    drawKitEnumOverlay(cells, _ovi);
}

/* (drawAltArrow — the alt-param chevron — retired 2026-09-05 with the bank
 * header layout; alt mode itself is unchanged.) */

/* (drawStepEditHeader retired 2026-07-18 — the step editors now use the
 * canvaskit chrome via drawStepEditKitPage.) */

/* Per-step trig-condition formatters (v=34).
 *   formatStepIter(raw):  0 -> "—"; else "{idx}:{len}" with raw=(len<<4)|idx
 *   formatStepRand(raw):  0 -> "—" (100%); else "{n}%"
 *   formatStepRatch(raw): 0|1 -> "—"; else "x{n}" */
function formatStepIter(raw) {
    if (!raw) return '--';
    /* colon, not a slash: it isn't a fraction (it's "fire on pass 2 of 4"),
     * and the tight colon leaves room for both digits in the big read-out. */
    return (raw & 0xF) + ':' + ((raw >> 4) & 0xF);
}
function formatStepRand(raw) {
    if (!raw) return '--';
    return raw + '%';
}
function formatStepRatch(raw) {
    if (raw < 2) return '--';
    return 'x' + raw;
}

function drawRow2Labels() {
    /* The metronome label left this row (Josh, 2026-09-23: "just get rid of
     * the metronome indicator"); the mode is still in the Settings menu and
     * on Shift + Step 6. */
    if (S.sessionView) {
        /* ⚠ Was a parallel 4-entry literal — the gateway made sessKnobMode
         * reach 4, modeNames[4].length threw, and the WHOLE session draw died
         * right after this indicator (Josh, on device 2026-09-01: 'an
         * incomplete session view... only the count-in indicator'). Read the
         * mode table itself, the one owner; the gateway carries 'FX'. */
        const _sm = SESS_KNOB_MODES[S.sessKnobMode];
        /* On the MACROS bank the knobs are the global macros, not this mode
         * (device, 2026-11-22: the overview still said VOLUME there). */
        const ml = S.sessMacros ? 'MACROS' : ((_sm && _sm.label) || 'VOLUME');
        /* "< SEND A >", underlined (Josh, 2026-09-05): the arrows say this is what
         * the jog scrolls, the rule matches the key/scale rule in track view.
         * The full label, not the short one — there is room beside the metro. */
        const lab = '< ' + ml + ' >';
        kitHudTap('Info2', { right: ml, arrows: true });
        const lw = ovwWidth(lab), lx = 128 - 4 - lw;
        ovwPrint(lx, 17, lab, 1);
        fill_rect(lx, 23, lw, 1, 1);
    }
    /* Velocity input, right-aligned (track view only). The Fixed/Adaptive
     * word that sat here is gone (Josh, 2026-09-23). */
    /* (not on Audio or Slicer: neither has velocity) */
    if (!S.sessionView && !isSampledTrack(S.activeTrack)) {
        const _vel = 'Vel:' + fmtVelOverride(S.trackVelOverride[S.activeTrack]);
        kitHudTap('Info2', { right: 'Vel ' + fmtVelOverride(S.trackVelOverride[S.activeTrack]), follow: !!seqFollowOn() });
        const _vx = 128 - 4 - ovwWidth(_vel);
        ovwPrint(_vx, 17, _vel, 1);
        drawFollowGlyph(_vx - 5 - FOLLOW_GLYPH_W, 18);
    }
}

/* ⭐ SEQ FOLLOW on the overview (Josh, 2026-09-29): a play-to-bar glyph left
 * of Vel, on both the melodic and the drum overview. Steady = the page follows
 * the playhead; blinking = an arrow press paused it until the transport stops;
 * absent = the switch is off. The switch is Left/Right held + Play. */
export const FOLLOW_GLYPH_W = 5;
const FOLLOW_GLYPH = [0b10001, 0b11001, 0b11101, 0b11001, 0b10001];
export function drawFollowGlyph(x, y, ink) {
    if (!seqFollowOn()) return;
    if (S.followPaused && !S.flashEighth) return;
    const v = ink === 0 ? 0 : 1;          /* (0: on a filled header — the song screen's) */
    for (let r = 0; r < FOLLOW_GLYPH.length; r++)
        for (let c = 0; c < FOLLOW_GLYPH_W; c++)
            if (FOLLOW_GLYPH[r] & (1 << (FOLLOW_GLYPH_W - 1 - c))) set_pixel(x + c, y + r, v);
}

const PERF_MOD_NAMES = [
    'Oct↑','Oct↓','Sc↑','Sc↓','5th','Triton','Drift','Storm',
    'Decrsc','Swell','Cresc','Pulse','Sdchn','Stac','Lgto','RmpG',
    '½time','3Skip','Phnm','Sprs','Gltch','Stggr','Shfl','Back',
];

/* Note names follow Move: middle C (60) is C3. ONE naming for every screen —
 * this box used to say C4 while the held-note readout and the drum overview
 * said C3, so one pad had two names (Josh, 2026-09-26: C3 = 60, like Move). */
function midiNoteName(n) { return noteLabel(n, false); }

/* Bank header label. Identical to BANKS[bank].name except a Conductor track
 * relabels bank 0 (CLIP) to "CONDUCT" — the CLIP bank is reused as the Conduct
 * bank. Does NOT rename BANKS[0] globally (other track types keep "CLIP"). */
/* One source for what a bank is CALLED — see bankDisplayName in ui_pure. The
 * drum aliases used to live inline in the drum render branch below, which is
 * how the picker ended up listing different names than the header. */
function bankHeaderName(t, bank) {
    return bankDisplayName(S.trackPadMode[t], bank, t);
}

/* ------------------------------------------------------------------ */
/* Canvaskit cell mapping                                               */
/* ------------------------------------------------------------------ */

/* Formatters whose domain is a browsable option list (enum square + the
 * scrolling overlay while touched). fmtBool is special-cased to the hbar. */
const KIT_ENUM_FMTS = [fmtPlayDir, fmtArpStyle, fmtArpSteps, fmtRevStyle];

/* Every set whose values are true n/m fractions — resolutions, arp rates,
 * gate rates, input quantize, delay times. They render as STACKED fractions
 * (numerator over rule over denominator, triplet/dotted mark beside the
 * denominator). Members of these sets that AREN'T fractions ("1bar", "--")
 * fall through to the big read-out inside drawFracStack, so a set reads as
 * one hierarchy rather than two competing widgets. */
const KIT_FRAC_FMTS = [fmtDly, fmtRes, fmtArpRate, fmtGateMod, fmtDiq];

/* Numeric lengths that are NOT fractions — LEN_LABELS is "--/.25/.50/1/2/16",
 * decimals and counts. These keep the big read-out; stacking a decimal makes
 * no sense. (Step-edit Length and Iteration likewise: steps and "2:4" aren't
 * n/m fractions, so neither stacks.) */
const KIT_RATE_FMTS = [fmtLen];

/* Full option names for the picker overlays (the widget squares keep the
 * short forms from the fmt* tables). */
const KIT_DIR_NAMES = ['Forward', 'Backward', 'Ping Pong', 'Rev Ping Pong'];
const KIT_ARP_STYLE_NAMES = ['Off', 'Up', 'Down', 'Up/Down', 'Down/Up',
                             'Converge', 'Diverge', 'Ordered', 'Random', 'Rnd Order'];

/* knobDef (BANKS entry) + current value -> canvaskit cell descriptor.
 * Widget choice mirrors the kit's cell constructors: toggles -> hbar,
 * option lists -> enum square, small counts / small signed / one-shot
 * actions -> value square, signed continuous -> center-tick arc,
 * unsigned continuous -> arc. Stubs -> blank. */
/* Step-edit note length in steps. Trailing zeros are trimmed ("0.50" -> "0.5")
 * so more lengths clear the big read-out's 32px cell — with the tight decimal
 * point, everything under 10 steps now fits. */
/* A note in a song section's own clip may ring past the section's end (the
 * song carries it into the next one): how many steps past, else 0. */
export function songPastEnd(t, ac, step, gateSteps) {
    if (ac < 17) return 0;
    const len = S.clipLength[t][ac] | 0;
    const past = step + gateSteps - len;
    return len > 0 && past > 0 ? past : 0;
}
export function songPastText(past) {
    if (past >= 16) { const b = Math.round(past / 8) / 2; return '+' + b + (b === 1 ? ' BAR' : ' BARS'); }
    return '+' + fmtStepLen(past) + (past === 1 ? ' STEP' : ' STEPS');
}
/* the cell's own text has room for about four characters */
export function songPastShort(past) {
    return past >= 16 ? '+' + Math.round(past / 8) / 2 + 'B' : '+' + fmtStepLen(past);
}

export function fmtStepLen(steps) {
    if (steps % 1 === 0) return steps.toFixed(0);
    return steps.toFixed(2).replace(/0+$/, '').replace(/\.$/, '');
}

/* An "off"/null/empty value always reads as "--" in a big numeric read-out —
 * the word "OFF" competes with the numbers around it and, on a picker, with
 * the real named options. Applies to the value AND its option list, so the
 * scrolling picker matches the widget. */
const _offDash = (s) => {
    const t = s == null ? '' : String(s);
    return (t === '' || t.toLowerCase() === 'off') ? '--' : t;
};

/* Full formatted option list for a discrete numeric knob (min..max), so a
 * value-box param can drive the picker overlay just like a named enum. */
function _discreteOpts(knob) {
    const opts = [];
    for (let i = knob.min; i <= knob.max; i++) opts.push(_offDash(knob.fmt(i)));
    return opts;
}

/* Import MIDI (ui_midi_import), opened from K8 of the CLIP / DRUM LANE card. */
function drawMidiImport() { miRender(S.knobTouched, S.shiftHeld, enumOverlayIdx(S.knobTouched)); }

/* A numeric cell that would otherwise open the option list: while touched it
 * turns into an arc (ui_movy drawCellWidget) and never opens the list. The arc
 * reads the cell's position in its own range; `bip` centres it (a signed range
 * such as -4..+4). The list stays on the cell for the knob-ring LEDs. */
function withTouchArc(cell, bip) {
    const n = cell.options ? cell.options.length : 0;
    cell.touchArc = { norm: n > 1 ? Math.max(0, Math.min(1, (cell.sel | 0) / (n - 1))) : 0, bip: !!bip };
    return cell;
}

function kitCellForKnob(knob, val) {
    if (!knob || !knob.abbrev) return { kind: 'blank', label: '' };
    const v = val | 0;
    const text = knob.fmt(v);
    const base = { label: knob.abbrev, name: knob.full, text };
    /* fmtBool is literally ON/OFF, so it is the pill by the rule — but it is
     * asked rather than assumed, so that renaming those two strings moves the
     * widget with them instead of leaving a pill on a pair of words. */
    if (knob.fmt === fmtBool) {
        base.kind = isBooleanPair(fmtBool(1), fmtBool(0)) ? 'pill' : 'enumsq';
        base.norm = v ? 1 : 0;
        return base;
    }
    /* A trigger (ui_trigger): touch + jog click fires it; the cell wears the
     * click brackets and the stock button's flash. */
    if (knob.fmt === fmtLgto) {
        base.kind = 'action'; base.oneWay = true; base.opens = true;
        base.btnPhase = triggerPhase('lgto', S.knobTouched === LGTO_KNOB);
        return base;
    }
    if (knob.fmt === fmtImport) {
        base.kind = 'action'; base.oneWay = true; base.opens = true;
        base.btnPhase = triggerPhase('import', S.knobTouched === IMPORT_KNOB);
        return base;
    }
    if (knob.fmt === fmtCrop) {
        base.kind = 'action'; base.oneWay = true; base.opens = true;
        base.btnPhase = triggerPhase('crop', S.knobTouched === CROP_KNOB);
        return base;
    }
    /* ⭑⭑ THE BUTTON IS FOR FIRE-ACTIONS ONLY, and `scope: 'action'` is not that
     * test. Three params carry that scope and exactly ONE is a trigger:
     *
     *   Lgto   fmtLgto() returns '->' unconditionally — no value, one-shot,
     *          oneWay. A real button, and it keeps the button (above).
     *   Strch  its cell holds the last TURN DIRECTION (-1 / 0 / +1, reset to 0
     *          at rest by ui_dsp_bridge) and reads '/2' | '1x' | 'x2'.
     *   Shift  an ACCUMULATING signed counter (`+= dir`), reads '+0' | '-3'.
     *
     * The last two are signed VALUES, and a pushbutton is the wrong picture for
     * them (Josh, 2026-08-29: "stretch and shift don't make sense as trigger
     * button widgets bc they're bipolar"). A button says "press me and
     * something happens"; these say "here is where you have got to".
     *
     * ⚠ NOT arcbip, though they ARE bipolar. An arc needs a RANGE to point
     * along and these declare min = max = 0 — the value is a running total the
     * DSP owns, not a position on a scale, so there is nothing to normalise
     * against and an arc would be inventing bounds. The signed big number shows
     * the number and claims nothing about limits, which is what is true.
     *
     * ⚠ The value is now PERSISTENT, where the old "< >" square revealed it
     * only while the knob was touched. That was the point of the old widget and
     * it is what made these read as buttons; showing it is the change.
     * (Octave Shift was already a value box below, for the same reason.)
     *
     * ⚠ NOTHING ABOUT THE GESTURE CHANGES — same scope, same sensitivity, same
     * lock, handler untouched. This is the DRAWING only. */
    if (knob.scope === 'action') { base.kind = 'valsq'; return base; }
    if (knob.fmt === fmtPlayDir) {
        base.kind = 'dirsq';
        base.options = KIT_DIR_NAMES;
        base.sel = v;
        return base;
    }
    if (KIT_FRAC_FMTS.indexOf(knob.fmt) >= 0) {
        base.kind = 'frac'; base.text = _offDash(text);
        base.options = [];
        for (let i = knob.min; i <= knob.max; i++) base.options.push(_offDash(knob.fmt(i)));
        base.sel = v - knob.min;
        return withTouchArc(base, false);
    }
    if (KIT_RATE_FMTS.indexOf(knob.fmt) >= 0) {
        base.kind = 'valsq'; base.text = _offDash(text);
        base.options = [];
        for (let i = knob.min; i <= knob.max; i++) base.options.push(_offDash(knob.fmt(i)));
        base.sel = v - knob.min;
        return withTouchArc(base, false);
    }
    if (KIT_ENUM_FMTS.indexOf(knob.fmt) >= 0) {
        base.kind = 'enumsq';
        if (knob.fmt === fmtArpStyle) {
            base.options = KIT_ARP_STYLE_NAMES;
        } else {
            base.options = [];
            for (let i = knob.min; i <= knob.max; i++) base.options.push(knob.fmt(i));
        }
        base.sel = v - knob.min;
        return base;
    }
    if (knob.min < 0) {
        /* Discrete signed values worth showing exactly — octave shift (±4) and
         * semitone offsets/intervals (±24: Note Offset, Harmony 1/2/3, Pitch
         * Feedback) — get a persistent value box. Wider signed ranges (±127
         * velocities) stay a bipolar arc where the sweep reads better than digits. */
        if (knob.max <= 24) {
            base.kind = 'valsq'; base.text = _offDash(text);
            base.options = _discreteOpts(knob); base.sel = v - knob.min;
            return withTouchArc(base, true);
        }
        base.kind = 'arcbip';
        const halfR = Math.max(1, Math.max(knob.max, -knob.min));
        base.signed = Math.max(-1, Math.min(1, v / halfR));
        return base;
    }
    if (knob.fmt === fmtPlain && knob.max <= 16) {   /* counts (Repts) */
        base.kind = 'valsq'; base.text = _offDash(text);
        base.options = _discreteOpts(knob); base.sel = v - knob.min;
        return withTouchArc(base, false);
    }
    if (knob.fmt === fmtPitchRnd) {                  /* Pitch Random 0..24 ("OFF" at 0) */
        base.kind = 'valsq'; base.text = _offDash(text);
        base.options = _discreteOpts(knob); base.sel = v - knob.min;
        return withTouchArc(base, false);
    }
    base.kind = 'arc';
    base.norm = Math.max(0, Math.min(1, (v - knob.min) / ((knob.max - knob.min) || 1)));
    return base;
}

/* ------------------------------------------------------------------ */
/* Display                                                              */
/* ------------------------------------------------------------------ */

/* Pure graphical 8×16 grid (128×64 OLED). 8 columns = tracks, 16 rows = scenes.
 * Each cell is 16×4 px. Cell states:
 *   active clip on active track → blink (solid ↔ center bar)
 *   active clip on other track  → solid fill (16×4)
 *   has content, not active     → center bar (14×2 at x+1,y+1)
 *   empty                       → nothing */
/* The session banner's wordmark, set in the BANK-HEADING font — the same 6x6
 * face drawKitHeader uses, drawn the same way it draws: ONE hdrPrint of the
 * whole string, centred on its measured width. That font carries a true
 * lowercase 'd' and an 'x' added for this very mark, so the casing survives.
 *
 * ⚠ It was briefly drawn letter-by-letter into per-character slots, to stop the
 * transport animation shifting the word. That was wrong twice over: the face is
 * FIXED-ADVANCE, so a swapped glyph cannot move anything and the slots bought
 * nothing — and each slot was sized with hdrWidth(oneChar), which returns the
 * advance MINUS the trailing gap (6, not 7). Every letter lost a pixel and the
 * word closed up: "squashed and blurry" (Josh, on hardware). Measure a STRING
 * with hdrWidth, never a character as if it were a cell. */
const MARK_BAR_H = BANNER_H;   /* one owner of the 12: the window IS the bar */

/* Row 2 of an overview: the metronome word — or, while the snapshot layer is
 * open, the layer's NAME in the bank-heading face, centred (Josh, 2026-09-05:
 * a mode you are in, not a flash you missed). Both overviews. */
/* THE SNAPSHOT LAYER OWNS THE WHOLE BAND (Josh, 2026-09-06, device: "needs to
 * take up both the rows between the header and track indicator … as it is now
 * the snapshot indicator text bleeds into the first row after the header and
 * it's hard to read … we should also make that indicator blink").
 *
 * The title used to be a bare 6px hdrPrint parked at y=16: it straddled the
 * two rows of the band instead of sitting in either, and its descender crowded
 * the track row's line. It now CLAIMS the band — from the bottom of whichever
 * header this view drew down to the track indicator — and centres itself in
 * it, so the mode reads as a mode rather than as a stray caption.
 *
 * The two views have different headers and the band is measured from each
 * rather than hardcoded: session view's is the 12px banner (MARK_BAR_H), track
 * view's is the kit bank heading whose rule sits at MV_BAR_Y. In track view
 * that deliberately covers the oct/arp/key info row — while Capture is held
 * that row is not what you are reading, and covering it makes the band
 * identical in both views.
 *
 * BLINK: the band alternates between an inverted chip (black on white) and
 * plain (white on black). Both halves of the cycle are legible, so it
 * announces itself without ever being unreadable, which a simple on/off blink
 * would be half the time. */
const DEVSNAP_BLINK_MS = 440;   /* Josh, device 2026-09-06: "a bit slower" — the
                                 * file's other blink rate, the one the drum
                                 * lane's MUTED tag already uses, rather than a
                                 * third number nothing else shares. */
function drawInfoRow2() {
    if (devSnapOpen()) {
        const _sn = devSnapTitle();
        kitHudTap('Info', { left: _sn });
        const _top = S.sessionView ? MARK_BAR_H : MV_BAR_Y;
        const _h = OVW_TRACK_ROW_Y - _top - 1;      /* 1px clear of the track row */
        const _on = Math.floor(S.clockMs / DEVSNAP_BLINK_MS) % 2 === 0;
        /* ⚠ ALWAYS fill, both phases — black on the off phase, not "no fill"
         * (Josh, device 2026-09-06: "the octave/scale/key indicators shouldn't
         * exist at all when in snapshot mode"). Filling only on the ON phase
         * left track view's oct/arp/key row and its scale rule, drawn earlier
         * in the same frame, showing THROUGH the band for half of every blink
         * cycle. The band did not cover them; it covered them intermittently,
         * which is worse than not covering them at all. */
        fill_rect(0, _top, 128, _h, _on ? 1 : 0);
        hdrPrint(Math.round((128 - hdrWidth(_sn)) / 2),
                 _top + Math.floor((_h - 6) / 2), _sn, _on ? 0 : 1);
    } else {
        drawRow2Labels();
    }
}

function drawWordmark(mark) {
    kitHudTap('KitHeader', { text: mark, wordmark: true });
    hdrPrint(Math.round((128 - hdrWidth(mark)) / 2), 3, mark, 0);
}

/* The notice CARD: a black box with a white 1px border, centred, one line of
 * the stock face per entry, over whatever screen is up. Up to five lines fill
 * the panel exactly (5 × 11 + 9 = 64). `highlight` is a line index drawn in
 * inverse video — a mode popup's current choice; -1 for none. */
const CARD_LINE_H = 11, CARD_PAD = 5, CARD_W = 116, CARD_X = 6;
/* The stock face's capitals are 7 rows on an 11-row line, drawn from the line's
 * top — so the block sat a row high in its box (4 clear rows above, 6 below).
 * One row down puts 5 and 5 (Josh, 2026-10-08: "text should be centered
 * vertically in the pop-up frame"). */
const CARD_TEXT_DY = 1;
export function drawNoticeCard(lines, highlight = -1) {
    const n = Math.min(5, lines.length);
    if (!n) return;
    kitHudTap('NoticeCard', { lines: lines.slice(0, n).map(String), highlight });
    const h = n * CARD_LINE_H + CARD_PAD * 2 - 1;
    const y = Math.max(0, Math.floor((64 - h) / 2));
    /* Over a DIMMED screen, like every picker (Josh, 2026-09-26): the card is
     * opaque, what it interrupts stays visible but knocked back. */
    drawKitBackdropDim();
    fill_rect(CARD_X, y, CARD_W, h, 0);
    draw_rect(CARD_X, y, CARD_W, h, 1);
    /* Every line CENTRED in the box, horizontally as well as vertically (Josh,
     * 2026-09-05: "any notices … should always have the text centered
     * horizontally and vertically in the box"). The box is sized to its
     * lines, so the block is centred by construction; each line is measured
     * with the host's own text_width and placed on the box's axis. */
    for (let i = 0; i < n; i++) {
        const t = String(lines[i]);
        const w = Math.min(CARD_W - 4, text_width(t));
        const ly = y + CARD_PAD + CARD_TEXT_DY + i * CARD_LINE_H;
        const hi = (i === highlight);
        if (hi) fill_rect(CARD_X + 1, ly - 2, CARD_W - 2, CARD_LINE_H, 1);
        print(CARD_X + Math.floor((CARD_W - w) / 2), ly, t, hi ? 0 : 1);
    }
}

/* Is the action popup's card up this frame? A plain popup DEFERS to what you
 * are holding — a step's page, a knob's read-out — and shows for whatever is
 * left of its window once you let go. */
function actionCardShowing() {
    if (!S.actionPopupCard || S.actionPopupEndTick < 0 || S.clockMs > S.actionPopupEndTick) return false;
    if (!S.actionPopupLines.length) return false;
    if (S.actionPopupDefers && (S.heldStep >= 0 || S.knobTouched >= 0)) return false;
    /* The held-step jog hint is about THIS hold: it goes the moment the hold is
     * used (a knob, the jog) or ends, rather than sitting over the cells. */
    if (S.actionPopupStepHint && (S.heldStep < 0 || S.stepReveal || S.knobTouched >= 0)) return false;
    return true;
}

function drawSessionOverview() {
    /* White background everywhere; current scene group band stays black. */
    fill_rect(0, 0, 128, 64, 1);
    const bandY = Math.floor(S.sceneRow / 4) * 16;
    fill_rect(0, bandY, 128, 16, 0);

    /* Horizontal grid lines: white inside band, black outside. */
    for (let s = 0; s < NUM_CLIPS; s++) {
        const ly = s * 4;
        fill_rect(0, ly, 128, 1, (ly >= bandY && ly < bandY + 16) ? 1 : 0);
    }

    /* Vertical grid lines: three segments per column — black/white/black. */
    for (let t = 0; t < NUM_TRACKS; t++) {
        const lx = t * 16;
        if (bandY > 0)        fill_rect(lx, 0,          1, bandY,             0);
                              fill_rect(lx, bandY,      1, 16,                1);
        if (bandY + 16 < 64) fill_rect(lx, bandY + 16, 1, 64 - bandY - 16,  0);
    }

    /* Cell content: white (1) inside band, black (0) outside. */
    const blinkOn = S.flashEighth;
    for (let t = 0; t < NUM_TRACKS; t++) {
        const x  = t * 16 + 1;
        const ac = S.trackActiveClip[t];
        for (let s = 0; s < NUM_CLIPS; s++) {
            const y      = s * 4 + 1;
            const color  = (s >= S.sceneRow && s < S.sceneRow + 4) ? 1 : 0;
            const hasData    = S.clipNonEmpty[t][s];
            const isActive   = (s === ac);
            const isPlaying  = (isActive && S.trackClipPlaying[t]);
            if (isPlaying && hasData) {
                if (blinkOn) fill_rect(x + 1, y + 1, 13, 1, color);
            } else if (isActive && hasData) {
                fill_rect(x + 1, y + 1, 13, 1, color);
            } else if (S.overviewCache[t][s]) {
                fill_rect(x + 6, y + 1, 2, 1, color);
            }
        }
    }
}

/* Track-number row: active track has a box (1px border + 1px pad around number).
 * Muted = inverted. Soloed = blink. */
/* THE OVERVIEW'S LOWER HALF (Josh, 2026-09-05), shared by the track overviews
 * and the session view: the track row, the scene letters in the STOCK face, and
 * the hint footer on row 57 — which is why the position bar moved up to 52.
 * Josh, 2026-09-05 (second pass): the two rows under the header and the clip
 * letters use the SMALL HEADER FACE (font4x5) — only the track numbers keep the
 * stock 5x7. Rows, top to bottom: header 0-6 · info 9-13 (+rule 15) · row 2
 * 17-21 · track boxes 27-38 · scene letters 41-45 · position bar 50-53 ·
 * footer 57-63. */
export const OVW_TRACK_ROW_Y = 29, OVW_SCENE_Y = 41;
/* The small header face has NO lowercase (drawKitHeader uppercases for the same
 * reason) — so every overview string goes through these two. */
function ovwPrint(x, y, str, color) { fontPrint4x5(x, y, String(str).toUpperCase(), color); }
function ovwWidth(str) { return fontWidth4x5(String(str).toUpperCase()); }
function drawOverviewTracks(hints) {
    kitHudTap('Tracks', { rows: overviewTrackRows() });
    drawTrackRow(OVW_TRACK_ROW_Y);
    for (let t = 0; t < NUM_TRACKS; t++) {
        const cx = t * 16 + 5;
        const ac = S.trackActiveClip[t];
        const hasData = S.trackPadMode[t] === PAD_MODE_DRUM
            ? S.drumClipNonEmpty[t][ac]
            : S.clipNonEmpty[t][ac];
        /* a region's clip editor: what the track plays in the region (Josh,
         * 2026-12-02 — the Session clips have nothing to do with it there) */
        const mark = songClipEdTrackMark(t);
        if (mark !== null) {
            if (!mark) continue;
            if (S.trackClipPlaying[t]) {
                fill_rect(cx - 1, OVW_SCENE_Y - 2, 7, 9, 1);
                ovwPrint(cx, OVW_SCENE_Y, mark, 0);
            } else ovwPrint(cx, OVW_SCENE_Y, mark, 1);
            continue;
        }
        const isActive = (S.trackClipPlaying[t] || S.trackWillRelaunch[t] || (S.trackQueuedClip[t] >= 0)) && hasData;
        /* the letter is centred under its track number: 4x5 glyphs are 4 wide
         * where the 5x7 digits are 5, hence the half-pixel nudge to cx */
        if (isActive) {
            fill_rect(cx - 1, OVW_SCENE_Y - 2, 7, 9, 1);
            ovwPrint(cx, OVW_SCENE_Y, clipLetter(ac), 0);
        } else {
            ovwPrint(cx, OVW_SCENE_Y, clipLetter(ac), 1);
        }
    }
    drawKitHintRow(MV_FOOTER_Y, hints);
}
/* What the controls do at rest on each overview — the footer says only what is
 * true HERE (the canon). Josh, 2026-10-04: "get rid of the session/track
 * footer hints (that's self explanatory). Add to track overview "Touch=Edit"
 * and shift=track. when shift is held, show jog=track pad=track."
 *   Track View    HLD BANKS · TCH EDIT · SHFT TRK   (SHFT TRACK would not fit:
 *                 48 + 38 + 51 - 4 overflows 128; TRK is 41 — measured)
 *   Session View  HLD BANKS · TCH MIX (no HLD BANKS under the Perf lock, which
 *                 keeps the map shut; no SHFT pair — Josh)
 *   Shift held    JOG TRACK, in both views (Shift + pad's track pick was
 *                 retired 2026-10-08: the bank map's track pads do it). */
/* The eight tracks as the overview's row shows them — for the Screen view's
 * description (the OLED draws the same facts as digits, boxes and letters). */
function overviewTrackRows() {
    const rows = [];
    for (let t = 0; t < NUM_TRACKS; t++) {
        const ac = S.trackActiveClip[t];
        const mark = songClipEdTrackMark(t);              /* (the region editor's, as drawn) */
        const hasData = mark !== null ? !!mark
            : S.trackPadMode[t] === PAD_MODE_DRUM ? S.drumClipNonEmpty[t][ac] : S.clipNonEmpty[t][ac];
        rows.push({ clip: mark !== null ? mark : clipLetter(ac), has: !!hasData, active: t === S.activeTrack,
                    playing: !!(S.trackClipPlaying[t] && hasData), queued: mark === null && !!((S.trackWillRelaunch[t] || S.trackQueuedClip[t] >= 0) && hasData),
                    muted: !!S.trackMuted[t], soloed: !!S.trackSoloed[t] });
    }
    return rows;
}
export function overviewHints() {
    if (devSnapOpen()) return devSnapHints();   /* the snapshot layer (item 18), either view */
    /* A held step owns the jog here too (heldStepJog runs ahead of the map,
     * and declines Shift + jog, so no JOG TRACK under a hold): the Shift tap's
     * POINT/PUNCH, JOG STEP when there is a note to edit — and no HLD BANKS,
     * which a held step keeps shut. With Shift down, its release is the tap. */
    if (stepHoldEstablished() && !S.sessionView)
        return S.shiftHeld ? [autoShiftHint()] : heldStepHints();
    if (S.shiftHeld) return [['JOG', 'TRACK']];
    /* Josh, 2026-10-04: "session should get touch-mix no shift track hint". */
    /* On the MACROS bank a touch shows the global macros, as Track View's
     * TCH EDIT does for its banks (device, 2026-11-22: it still said MIX). */
    if (S.sessionView) return (S.perfViewLocked ? [] : [['HLD', 'BANKS']]).concat([['TCH', S.sessMacros ? 'EDIT' : 'MIX']]);
    return [['HLD', 'BANKS'], ['TCH', 'EDIT'], ['SHFT', 'TRK']];
}

function drawTrackRow(y) {
    const soloBlinkOn = Math.floor(S.clockMs / 220) % 2 === 0;
    for (let _t = 0; _t < NUM_TRACKS; _t++) {
        const cx = _t * 16 + 5;
        const bx = _t * 16 + 3;
        const by = y - 2;
        const bw = 10, bh = 12;
        const isActive = (_t === S.activeTrack);
        if (S.trackMuted[_t]) {
            if (soloBlinkOn) print(cx, y, String(_t + 1), 1);
            if (isActive) {
                fill_rect(bx, by,      bw, 1,  1);
                fill_rect(bx, by+bh-1, bw, 1,  1);
                fill_rect(bx, by,      1,  bh, 1);
                fill_rect(bx+bw-1, by, 1,  bh, 1);
            }
        } else if (S.trackSoloed[_t]) {
            fill_rect(bx, by, bw, bh, 1);
            print(cx, y, String(_t + 1), 0);
        } else {
            print(cx, y, String(_t + 1), 1);
            if (isActive) {
                fill_rect(bx, by,      bw, 1,  1);
                fill_rect(bx, by+bh-1, bw, 1,  1);
                fill_rect(bx, by,      1,  bh, 1);
                fill_rect(bx+bw-1, by, 1,  bh, 1);
            }
        }
    }
}

/* Convert a PERF_MOD_NAMES entry to mcufont-safe ASCII (no arrows / fractions). */
function _modAscii(name) {
    return name.replace('↑', '+').replace('↓', '-').replace('½', 'Hf');
}

/* THE LOADING SCREEN (2026-09-19). A project load passes through the host's
 * select screen, sometimes the host's "Loading <name>" splash, then this — and
 * the three used to look like three different products. The host pair now
 * draws the same layout (shadow_ui.js drawLoadingLayout): a LOADING header,
 * the project NAME as the one big thing, and a small line naming the stage. */
/* Longest a switch's loading screen may stand before the session shows again. */
const SWITCH_LOADING_MAX_MS = 15000;

export function drawLoadingScreen(name, stage) {
    /* A project load that dealt a Dave shows it, from the press to the
     * sequencer (S.loadDave, set in _pppLoad, cleared when the load is done). */
    if (S.loadDave !== null && S.loadDave !== undefined) {
        /* The Dave alone (2026-09-26); the stage line gives way to the art. */
        drawDaveLoading(S.loadDave);
        return;
    }
    clear_screen();
    drawKitHeader('Loading');
    kitHudTap('Message', { big: String(name || ''), lines: stage ? [String(stage)] : [] });
    const n = String(name || '').toUpperCase();
    if (n) {
        const w = bigWidth(n), wc = bigWidth(n, true);
        if (w <= 124)       bigPrint(Math.floor((128 - w) / 2), 22, n, 1);
        else if (wc <= 124) bigPrint(Math.floor((128 - wc) / 2), 22, n, 1, true);
        else { const t = fit4x5(n, 124); fontPrint4x5(Math.floor((128 - fontWidth4x5(t)) / 2), 25, t, 1); }
    }
    if (stage) {
        const t = fit4x5(String(stage).toUpperCase(), 124);
        fontPrint4x5(Math.floor((128 - fontWidth4x5(t)) / 2), 46, t, 1);
    }
}

/* PERFORMANCE MODE on the kit (2026-09-19): header bar, 4x5 caps, the mode
 * chips in the hint-pill shape (filled = on). It was the last screen on the
 * MCUFONT dialog face. */
function drawPerfModeOled() {
    clear_screen();
    const activeMods = S.perfModsToggled | S.perfModsHeld;

    let title;
    if (S.perfRecalledSlot >= 0) {
        const fp = PERF_FACTORY_PRESETS[S.perfRecalledSlot];
        title = fp ? fp.name : ('Slot ' + (S.perfRecalledSlot + 1));
    } else {
        title = 'Performance';
    }
    drawKitHeader(title);

    /* Body: the flash of a mod just engaged, else what is engaged. An action
     * popup is the notice card, drawn over this screen by drawUI. */
    const BODY_TOP = 9, BODY_BOT = MV_FOOTER_Y - 2;
    if (S.perfModPopupEndTick >= 0 && S.clockMs <= S.perfModPopupEndTick && S.perfModPopupName) {
        const n = _modAscii(S.perfModPopupName).toUpperCase();
        kitHudTap('Mods', { popup: S.perfModPopupName, names: [] });
        const w = bigWidth(n);
        if (w <= 124) bigPrint(Math.floor((128 - w) / 2), 22, n, 1);
        else { const t = fit4x5(n, 124); fontPrint4x5(Math.floor((128 - fontWidth4x5(t)) / 2), 25, t, 1); }
    } else {
        S.perfModPopupEndTick = -1;
        const names = [];
        for (let i = 0; i < PERF_MOD_NAMES.length; i++)
            if ((activeMods >> i) & 1) names.push(_modAscii(PERF_MOD_NAMES[i]).toUpperCase());
        kitHudTap('Mods', { names: PERF_MOD_NAMES.filter((_, i) => (activeMods >> i) & 1) });
        const put = (lines) => {
            const pitch = 9, h = lines.length * pitch - 4;
            const top = BODY_TOP + Math.floor((BODY_BOT - BODY_TOP - h) / 2);
            lines.forEach((ln, i) => fontPrint4x5(Math.floor((128 - fontWidth4x5(ln)) / 2), top + i * pitch, ln, 1));
        };
        if (names.length === 0) {
            put(['NO MODS ENGAGED', 'TAP A PAD TO ENGAGE ONE']);
        } else {
            /* Wrap by MEASURED width into up to four centred rows. */
            const lines = []; let cur = '';
            for (const nm of names) {
                const next = cur ? cur + '  ' + nm : nm;
                if (cur && fontWidth4x5(next) > 120) {
                    lines.push(cur); cur = nm;
                    if (lines.length >= 4) { cur = ''; break; }
                } else cur = next;
            }
            if (cur && lines.length < 4) lines.push(cur);
            put(lines);
        }
    }

    /* Footer: the mode chips, and the repeat rate on the right while one runs. */
    let x = 1;
    x += drawKitChip(x, MV_FOOTER_Y, 'Hold',  S.perfHoldPadHeld || S.perfStickyLengths.size > 0) + 3;
    x += drawKitChip(x, MV_FOOTER_Y, 'Sync',  S.perfSync) + 3;
    x += drawKitChip(x, MV_FOOTER_Y, 'Latch', S.perfLatchMode) + 3;
    if (S.perfStack.length > 0) {
        const RATE_LABELS = ['1/32', '1/16', '1/8', '1/4', '1/2'];
        const lab = RATE_LABELS[S.perfStack[S.perfStack.length - 1].idx];
        if (lab) drawKitChip(128 - 1 - kitChipWidth(lab), MV_FOOTER_Y, lab, true);
    }
}

/* Post-capture tempo chooser (Move-style). A big scaled tempo flanked by "< >"
 * (wheel to change), and a BAR view — the loop drawn as numbered bars with
 * bright dividers, the notes, the loop end, and a live playhead sweeping at the
 * selected tempo — so the user sees where the bar breaks and loop point fall
 * relative to what they hear. Jog click keeps the tempo. */
/* ── CAPTURE SCREENS — the kit's chrome (header bar, 4x5 caps, big numerals,
 * hint row), like every rebuilt dAVEBOx screen. They had kept the MCUFONT
 * dialog face and the host's list font long after the rest moved on. ── */

function drawTempoSelect() {
    clear_screen();
    const t    = S.tempoSelectTrack;
    const c    = S.tempoSelectClip;
    const idx  = S.tempoSelectIdx | 0;
    const vals = S.tempoSelectBpms || [];
    const warp = !!S.tempoSelectWarp;
    const isDrum = S.trackPadMode[t] === PAD_MODE_DRUM;

    drawKitBankHeader(warp ? 'Fit to bars' : 'Capture tempo', null, 'T' + (t + 1));

    /* THE VALUE, with the neighbouring choices at the edges (a wheel). */
    const fmt  = (v) => String(Math.round(v || 0));
    const unit = warp ? ((Math.round(vals[idx]) === 1) ? 'BAR' : 'BARS') : 'BPM';
    drawKitBigValue(10, fmt(vals[idx]), unit,
                    idx > 0 ? fmt(vals[idx - 1]) : '',
                    idx < vals.length - 1 ? fmt(vals[idx + 1]) : '',
                    vals.length > 1);

    /* THE TAKE, against the bars at this choice: bar lines full height, beats
     * dotted, a tick per note, the playhead sweeping at the auditioned tempo. */
    const BX = 4, BW = 120, BY = 26, BH = 26;
    const len = Math.max(1, (isDrum ? (S.drumLaneLength[t] | 0)
                                    : (S.clipLength[t][c] | 0)) || 16);
    const bars = Math.max(1, Math.round(len / 16));
    rectOutline(BX, BY, BW, BH, 1);
    for (let s = 4; s < len; s += 4) {
        const x = BX + Math.round((s / len) * BW);
        if (s % 16 === 0) for (let yy = BY; yy < BY + BH; yy++) set_pixel(x, yy, 1);
        else for (let yy = BY + 3; yy < BY + BH - 2; yy += 3) set_pixel(x, yy, 1);
    }
    if (BW / bars >= 10) {
        for (let bi = 0; bi < bars; bi++) {
            const x = BX + Math.round((bi * 16 / len) * BW) + 2;
            fontPrint4x5(x, BY + 2, String(bi + 1), 1);
        }
    }
    const steps = isDrum ? S.drumLaneSteps[t][S.activeDrumLane[t]] : S.clipSteps[t][c];
    kitHudTap('StepStrip', { len, on: steps ? Array.from({ length: Math.min(len, 256) }, (_, s) => (steps[s] && steps[s] !== '0') ? 1 : 0) : [] });
    if (steps) {
        for (let s = 0; s < len && s < steps.length; s++) {
            if (!steps[s] || steps[s] === '0') continue;
            const x = BX + Math.round((s / len) * BW);
            fill_rect(Math.min(x, BX + BW - 3), BY + BH - 9, 2, 7, 1);
        }
    }
    const cur = isDrum ? (S.drumCurrentStep[t] | 0) : (S.trackCurrentStep[t] | 0);
    const ph  = ((cur % len) + len) % len;
    const px  = BX + Math.round((ph / len) * BW);
    for (let yy = BY; yy < BY + BH; yy++) set_pixel(Math.min(px, BX + BW - 1), yy, 1);

    /* Shift held: the jog's fine scale (ui_input_cc's warp jog) is what it does now */
    drawKitHintRow(MV_FOOTER_Y, warp ? (S.shiftHeld ? [['jog', 'fine'], ['clk', 'set']] : [['jog', 'bars'], ['shft', 'fine'], ['clk', 'set']])
                                     : [['jog', 'tempo'], ['clk', 'set']]);
}

/* Drum-view position bar (bottom strip): loop-window pages, view page solid,
 * playing page outlined, playhead dot, off-window extent ticks. Moved here
 * from ui_leds.mjs in P7 — it is OLED drawing, not LED writing. */
function drawPositionBar(t, barY) {
    const ac     = effectiveClip(t);
    const lsBase = S.clipLoopStart[t][ac] | 0;
    const len    = S.clipLength[t][ac];
    const cs     = S.trackCurrentStep[t];
    /* Extent markers: small vertical ticks just outside the bar edges to
     * hint that clip content exists before / after the visible window. */
    const steps = S.clipSteps[t][ac];
    let hasLeft = false, hasRight = false;
    for (let s = 0; s < lsBase; s++) if (steps[s] !== 0) { hasLeft = true; break; }
    for (let s = lsBase + len; s < NUM_STEPS; s++) if (steps[s] !== 0) { hasRight = true; break; }
    drawPositionBarGeom({ lsBase, len, viewPage: S.trackCurrentPage[t] - (lsBase >> 4),
                          playStep: (S.playing && S.trackClipPlaying[t]) ? cs : -1,
                          hasLeft, hasRight, barY });
}

/* ⭐ THE PAGE BAR, one drawing for every screen that shows one (Josh,
 * 2026-09-24: the AUTOMATION bank's "bar length and position indicator should
 * mimic the style used in track overview" — so it IS the track overview's):
 * rows 50–53, one segment per 16-step page of the window across 120 px from
 * x=4 with 1 px gaps; the page being VIEWED solid, the page PLAYING outlined,
 * the rest a 1 px underline; the playhead a 1 px tick mapped across the
 * window's pixel span, inverted on the solid segment; extent ticks outside
 * either edge when content lies beyond the window.
 *   lsBase / len — the window, in steps (the bar starts at its first page)
 *   viewPage     — the viewed page, window-relative (clamped here)
 *   playStep     — the playing step (absolute), or -1: not playing */
export function drawPositionBarGeom(o) {
    const lsBase = o.lsBase | 0, len = Math.max(1, o.len | 0);
    const winPages = Math.max(1, Math.ceil(len / 16));
    const viewPage = Math.max(0, Math.min(o.viewPage | 0, winPages - 1));
    const cs = o.playStep;
    const playing = cs >= lsBase && cs < lsBase + len;
    const playPage = playing ? Math.floor((cs - lsBase) / 16) : -1;
    kitHudTap('Position', { pages: winPages, view: viewPage, play: playPage, step: playing ? cs - lsBase : -1,
                            len, left: !!o.hasLeft, right: !!o.hasRight });
    const barY = o.barY != null ? o.barY : 50, barH = 4, segGap = 1;   /* 2026-09-05: the hint footer owns row 57 */
    /* `spanX`/`spanW`: the bar's pixel span (default x 4, 120 px). The
     * AUTOMATION ops graph puts it under a 126-px curve as the graph's bottom
     * edge, so a column is the same lane time in both. `playStep` may be
     * FRACTIONAL there (lane ticks / step): the dot moves by tick. */
    const spanW  = o.spanW != null ? o.spanW : 120;
    const segW   = Math.max(2, Math.floor((spanW - (winPages - 1) * segGap) / winPages));
    const startX = o.spanX != null ? o.spanX : 4;
    for (let pg = 0; pg < winPages; pg++) {
        const x = startX + pg * (segW + segGap);
        if (pg === viewPage) {
            fill_rect(x, barY, segW, barH, 1);
        } else if (pg === playPage) {
            rectOutline(x, barY, segW, barH, 1);
        } else {
            fill_rect(x, barY + barH - 1, segW, 1, 1);
        }
    }
    /* Playhead dot mapped across the window's pixel span (not full 128px). */
    if (playing) {
        const winPxW = winPages * (segW + segGap) - segGap;
        const dotX = startX + Math.floor((cs - lsBase) * winPxW / Math.max(1, len));
        const viewSegStart = startX + viewPage * (segW + segGap);
        const onSolid = dotX >= viewSegStart && dotX < viewSegStart + segW;
        fill_rect(dotX, barY, 1, barH, onSolid ? 0 : 1);
    }
    if (o.hasLeft)  fill_rect(startX - 2, barY + 1, 1, barH - 2, 1);
    if (o.hasRight) {
        const xRight = startX + winPages * (segW + segGap) - segGap + 1;
        fill_rect(xRight, barY + 1, 1, barH - 2, 1);
    }
}

/* TRUE while an overlay that sits ABOVE sound mode in drawUI's stack owns the
 * OLED. Input dispatch reads this so INPUT PRIORITY FOLLOWS DRAW PRIORITY: a
 * screen that sound mode is not painting must not be one sound mode is
 * steering. Without it the global/track menu opened from sound mode drew fine
 * and was input-dead — sound mode owns the jog, and its CC hook sits ahead of
 * dAVEBOx's own handling, so every turn and click was swallowed by a screen
 * nobody could see (Josh, on hardware).
 *
 * ⚠ This list MIRRORS the checks between `drawUI`'s co-run bail and its
 * `soundRender()` call, and the two MUST stay in step — a flag added there and
 * not here re-opens exactly this bug. `tests/test_sound_mode_overlay_gate.sh`
 * pins that correspondence by diffing the two flag sets. */
/* ⭑ ONE OWNER for "the session mixer page is what session view shows": a
 * touched knob (2026-10-04: nothing locks it — the plain click is the Session
 * map). The jog-touch reveal is sessMixerShown's. */
export function sessMixerVisible() {
    return !!(S.sessionView && S.knobTouched >= 0);
}

/* Is the BANK CARD what track view is showing right now (vs the resting
 * overview)? The plain jog-click's context gate (Josh, 2026-08-31: click from
 * the OVERVIEW opens the persistent display; on a visible card it keeps its
 * per-bank meanings) reads this instead of re-deriving the branch. */
/* ⭑⭑ ONE LAW (Josh, 2026-09-01): THE BANK CARD IS VISIBLE IFF BANK MODE IS
 * ON. Nothing else shows it — not a knob touch, not the old transient
 * bankSelectTick window (a dozen actions arm it, and cards appearing outside
 * the mode is exactly what made the click look broken on device), not a
 * timeout decay. bankSelectTick lives on only as plumbing other features
 * stamp; it no longer drives this screen. */
/* ⭑ WHAT THE SCREEN SHOWS vs WHAT THE MODE IS. The jog-touch reveal (Josh,
 * 2026-09-30; always on since 2026-10-13, its global switch retired) SHOWS
 * the card while a finger rests on the jog, but it is not bank mode:
 * bankCardVisible()/sessMixerVisible() stay the gates every INPUT reads (the
 * gateway click, sound-mode entry, the mixer's level follow). Only the render
 * reads these two. Shift stands the reveal down, as it does the card.
 * ⭑ CARD HOLD (2026-10-13) is the same kind of thing: the page a knob was
 * showing stays for a set time after the knob is let go (ui_prefs
 * cardHoldShows) — drawn, and nothing more. */
function jogTouchReveals() {
    return !!S.jogTouched && !S.shiftHeld;
}
export function bankCardShown() {
    if (hudGate) return hudGate === 'card';
    return bankCardVisible() || (!S.sessionView && (jogTouchReveals() || cardHoldShows()));
}
export function sessMixerShown() {
    if (hudGate) return hudGate === 'card';
    return sessMixerVisible() || (!!S.sessionView && (jogTouchReveals() || cardHoldShows()));
}
/* Set only for the length of hudDescribeKnobs' muted pass: 'card' draws the
 * knob page, 'rest' the overview, whatever the touch / latch / hold say. */
let hudGate = null;
/* True only inside the 'rest' muted pass: a knob page that peeks on a touch
 * (Sound view's card, ui_sound soundRender) stands down for it as the clip
 * banks' card does through bankCardShown(). */
export function hudRestPass() { return hudGate === 'rest'; }

export function bankCardVisible() {
    /* ...plus ONE peek (Josh: "knob touches are the ONLY other thing that
     * shows the card... it just peeks the active one until knob is
     * released"). And Shift stands the card down UNLESS a knob is held —
     * Shift is the track-switch modifier and the overview is its read-out
     * (Josh, 2026-08-24); a Shift+knob gesture keeps the peek. */
    if (S.sessionView) return false;
    /* ⚠ EXCEPT THE AUTOMATION MENU (Josh, 2026-09-11, testing the lane jump:
     * "holding shift puts the oled in track overview mode, which is really
     * confusing"). Shift + click a lane is a gesture ON THAT LIST, so standing
     * the list down the moment the modifier goes down hides the very thing you
     * are aiming at. Scoped to the open menu — the plain card still obeys the
     * Shift read-out rule. */
    if (S.shiftHeld && S.knobTouched < 0 && !autoMenuUp())
        return false;
    /* ...and an open AUTOMATION menu is a screen in use: with Bank Lock off
     * it is opened from the overview, with nothing locked to hold it up. So
     * is the page a held step jumped to from that menu (it only begins from
     * a locked card or an open menu, so with Bank Lock on this adds nothing). */
    return !!S.bankCardLatched || S.knobTouched >= 0 || autoMenuUp() || autoHoldJumpActive();
}

/* The same list WITHOUT the global menu and what nests inside it: the layers
 * a jog hold must never put the bank map over (bankMapDeferrable). */
export function coveredByMoreThanMenu() {
    return !!(devSnapOpen() || S.stepReveal || S.sessionOverlayHeld || S.snapshotPicker || S.templateManager || S.templateNameEntry || S.daveBox || miActive() ||
        S.projectPadPicker || S.pendingSceneBakePicker ||
        S.mergePlacing || S.mergeNoticePending || S.pendingMergePlacement ||
        S.tempoSelectActive || S.mergeSoloPlacement >= 0 || S.capturePlaceTrack >= 0 ||
        S.confirmStateWipe || S.confirmExit || S.confirmTypeChange || S.confirmModuleChange || S.bpmMoveInfo || S.recordBlockedDialog ||
        S.confirmConvertToDrum || S.confirmConvertToConduct ||
        S.confirmBakeScene || S.confirmBake || S.rmxPresets || S.sampleMenu || S.confirmResample || S.confirmMacroClear || S.tapTempoOpen ||
        S.auChooser || S.auPanel || S.auEditor ||
        (S.sessionView && (S.loopHeld || S.perfViewLocked)));
}

export function soundModeCovered() {
    return !!(devSnapOpen() || S.stepReveal || S.sessionOverlayHeld || S.snapshotPicker || S.templateManager || S.templateNameEntry || S.daveBox || miActive() ||
        S.projectPadPicker || S.pendingSceneBakePicker ||
        S.mergePlacing || S.mergeNoticePending || S.pendingMergePlacement ||
        S.tempoSelectActive || S.mergeSoloPlacement >= 0 || S.capturePlaceTrack >= 0 ||
        S.confirmStateWipe || S.confirmExit || S.confirmTypeChange || S.confirmModuleChange || S.bpmMoveInfo || S.recordBlockedDialog ||
        S.confirmConvertToDrum || S.confirmConvertToConduct ||
        (S.menuInfoLines && S.menuInfoLines.length > 0) ||
        S.confirmXpose || S.confirmBakeScene || S.confirmBake || S.rmxPresets || S.sampleMenu || S.confirmResample ||
        S.confirmMacroClear ||   /* MACROS bank clear — opened FROM sound mode, so it must cover it */
        S.globalMenuOpen || S.tapTempoOpen ||
        S.auChooser || S.auPanel || S.auEditor ||   /* the Audio chooser, the AUDIO editor, its slice editor */
        (S.sessionView && (S.loopHeld || S.perfViewLocked)));
}

/* Shift+Volume's level card, drawn OVER whatever is on screen.
 *
 * ⚠ It has to live outside drawUIBody: that function returns early from a dozen
 * places (loading, popups, sound mode, every bank branch), so anything drawn at
 * its end would simply never appear on most screens — and "everywhere" is the
 * whole request. Drawn last, unconditionally, which is what makes it an overlay
 * rather than another branch competing for the screen.
 *
 * Sound mode keeps drawing its OWN read-out through the same drawLevelCard, so
 * the two are one card by construction; this one covers everywhere else. */
function drawTrackVolCard() {
    if (S.tvCardUntil < 0 || S.clockMs > S.tvCardUntil) return;
    drawLevelCard(S.tvCardText, S.tvCardFrac);
}

/* Bank picker (Shift+jog in track view): the kit's list overlay, the same
 * control an enum param opens, over whatever screen is underneath. An OVERLAY
 * rather than a screen, like the volume card — the gesture is a hold, and what
 * it is browsing away from should stay visible behind it. */
/* THE BANK PAD MAP's screen (Josh, 2026-10-02): a picture of the left 4x4
 * pads while the jog is held — { cols, cur } for drawKitBankMap. */
export function bankMapItems() {
    if (S.bankMapKind === 'session') {
        const m = SESS_PAD_MAP;
        return {
            cols: [0, 1, 2, 3].map((c) =>
                c === 0 ? { label: m.mixer.label, cells: m.mixer.modes.map((i) => SESS_KNOB_MODES[i].label) }
                : c === m.strip.col ? { label: m.strip.label, cells: m.strip.names.slice() }
                : c === m.ctrl.col ? { label: m.ctrl.label, cells: m.ctrl.names.slice() }
                : c === m.fx.col ? { label: m.fx.label, cells: m.fx.names.slice() } : null),
            cur: S.bankMapDeferred ? { c: S.bankMapDeferred.col, r: S.bankMapDeferred.row }
                : S.sessMacros ? { c: m.ctrl.col, r: 0 }
                : (S.sessKnobMode | 0) < 4 ? { c: 0, r: S.sessKnobMode | 0 }
                : sessModeIsEq(S.sessKnobMode) ? { c: m.strip.col, r: 0 }
                : S.sessKnobMode === SESS_COMP_MODE ? { c: m.strip.col, r: 1 } : null,
        };
    }
    const t = S.activeTrack;
    let cur = null;
    /* An editor up: the INST cell for the instrument's, no bank for the rest
     * (their pads are off the screen) — never the bank under the editor. */
    const ed = autoMapEditorComp();
    /* ...an Audio screen is where you are too, as on the pads (Josh,
     * 2026-10-28: "the pad map doesn't indicate that you're on wave or
     * audio - still shows last bank") */
    const au = S.auPanel && S.auEditor ? (S.auEditor.ed === 'slices' ? 'slices' : 'wave') : null;
    const cols = bankPadMapForMode(S.trackPadMode[t], t).map((c, ci) => ({
        label: c.label,
        cells: c.cells.map((cell, r) => {
            if (cell && (au !== null ? cell.action === au
                         : ed !== null ? (cell.action === 'inst' && ed === 'synth')
                                       : (cell.bank !== null && cell.bank === autoMapMarkedBank()))) cur = { c: ci, r };
            return cell ? cell.name : null;
        }),
    }));
    /* A menu pad waiting for the jog's release takes the filled box. */
    if (S.bankMapDeferred) cur = { c: S.bankMapDeferred.col, r: S.bankMapDeferred.row };
    /* pads that are one thing, one box (bankMapJoins) */
    return { cols, cur, joins: bankMapJoins(S.trackPadMode[t], t) };
}
function drawBankMap() {
    if (!S.bankMapUp) return false;
    const m = bankMapItems();
    drawKitBankMap(m.cols, m.cur, m.joins);
    return true;
}
function drawBankPicker() {
    if (S.bankPickerSel < 0) return;
    const cyc = bankListForMode(S.trackPadMode[S.activeTrack]);   /* bankPickerSel indexes the full list */
    /* BANKS[] names the real banks; SOUND + CONFIG is a stub entry there, so it
     * still carries its own name — every reader of that index does this. */
    /* Width is the overlay's own business now — it sizes to the longest label,
     * which is what makes 'SOUND + CONFIG' readable here and stops any enum
     * picker being cut elsewhere. */
    /* ⭑ `hdrFont` — the ONE overlay that is not in the stock font. It previews
     * BANK NAMES, and a bank's own header is always the header font, so the
     * picker matches what you are about to land on (Josh, 2026-08-27:
     * "hdr in pickers is only for banks"). */
    drawKitListOverlay(cyc.map((b) => bankDisplayName(S.trackPadMode[S.activeTrack], b)),
                       Math.max(0, Math.min(cyc.length - 1, S.bankPickerSel)),
                       { hdrFont: true });
}

/* The bank-card LATCH indicator: a 1px frame around the params, alternating
 * solid and segmented at the standard blink rate.
 *
 * ⚠ Drawn after the body, for the reason drawKitLatchBox gives — a widget that
 * reaches the panel edge would punch holes in a frame drawn underneath it.
 *
 * Only where a bank CARD is what is on screen: not in session view, and not in
 * sound mode, which owns the whole panel and is not a card to frame. */
function drawBankLatchBox() {
    /* RETIRED (Josh, 2026-09-01: "since banks are always persistent now, we
     * don't need the bank border anymore") — with the click-latch the normal
     * state, a frame marking it marked everything. Kept as a stub so the
     * drawUI seam and this rationale survive; delete outright when the dust
     * settles. */
}

export function drawUI() {
    /* The Screen view's recorder: only while a browser is watching
     * (hud/hud_publish.mjs) is this frame recorded, described and published. */
    const hudRec = hudFrameStart();
    /* Song mode's frame: the rails, the frame drawn 4 columns narrower (ui_song_frame.mjs) */
    const songFrame = songFrameBegin();
    try {
        /* PROJECT DID NOT OPEN blocks everything — no body, no overlay, no card. */
        if (S.projectOpenFailed) { hudScreen('blocker.project-open-failed'); drawProjectOpenFailed(); return; }
        /* NO PROJECT LIST blocks the same way, and sits ABOVE the LOADING screen
         * below: while awaiting a selection with no picker, drawUIBody would print
         * "Loading" forever over a session that is not loading anything. */
        if (S.projectListFailed) { hudScreen('blocker.project-list-failed'); drawProjectListFailed(); return; }
        kitLaneFocusRowReset();
        drawUIBody();
        hudLayer('overlay');
        /* A hold / Shift + click jump's lane page, over the half of the kit page
         * its parameter is not in — only where a kit page marked that cell. */
        drawLaneFocusOverlay();
        drawBankLatchBox();
        drawTrackVolCard();
        drawBankPicker();
        drawBankMap();
        /* THE NOTICE CARD, above everything (Josh, 2026-09-05: "the confirmation
         * overlays pop up wherever you are when you save/recall, same for session
         * view"): a card notice is drawn here, last, whatever screen the body
         * chose — a bank, an editor, the session mixer, a dialog. The two refusals
         * below outrank it: each answers the press you just made. */
        if (S.stretchBlockedEndTick >= 0) drawNoticeCard(['BEAT STRETCH', 'COMPRESS LIMIT']);
        else if (S.noNoteFlashEndTick >= 0 && S.activeBank !== 6 && !S.sessionView)
            drawNoticeCard(['NO NOTE', 'Play a pad first']);
        else if (actionCardShowing()) drawNoticeCard(S.actionPopupLines, S.actionPopupHighlight);
        /* LOW BATTERY over all of it, the notices included: it waits for a click. */
        if (lowBatteryUp()) drawNoticeCard(lowBatteryLines());
        /* Record on an Audio track with the speakers on and no cable: the mic hears them */
        auRecDrawModal();
    } finally {
        if (songFrame) songFrameEnd();
        if (hudRec) {
            try { hudDescribeKnobs(); } catch (e) { if (typeof console !== 'undefined') console.log('hud: knobs failed: ' + (e && e.message)); }
            hudFrameFinish();
        }
    }
}

/* THE KNOBS, ALWAYS, ON THE BIG SCREEN (Josh, 2026-11-08: "if knobs do
 * something in the current view mode we should always see them" · "there's no
 * reason to switch away from session/track view just b/c a knob is touched" ·
 * "it can all happen on the same screen").
 *
 * The OLED shows Track view's knob page (the active bank's card) and Session
 * view's mixer page only while a knob is touched, the card is latched, the
 * jog is touched or the card hold runs — bankCardShown() / sessMixerShown().
 * The Screen view keeps the overview up instead and shows the knob page under
 * it, so this describes, while a browser watches, the one of the two the OLED
 * is NOT showing, with the display muted:
 *   - the OLED shows a Track overview → the bank's card into the knobs layer;
 *   - it shows the knob page itself (a fold screen) → that page moves to the
 *     knobs layer, and the overview is described into the body.
 * Session view's overview already carries its knob values (contrib/ovw.mjs),
 * so only its mixer page folds. An open automation menu, a held step, sound
 * mode — screens in use rather than peeks — are left as they are. */
const HUD_OVERVIEWS = new Set(['track.overview', 'track.drum-overview', 'track.audio-overview', 'session.overview']);
const HUD_FOLDS = new Set(['track.bank', 'track.conduct', 'track.macros-card', 'track.drum-velocity',
                           'track.sound-card', 'track.config-card', 'track.step', 'track.padmode', 'session.mixer',
                           /* Sound view's cards peek on a knob touch over the overview
                            * exactly as a clip bank's card does (the MIX bank's
                            * page is sound.prompt) — Josh, 2026-11-09: "there's no
                            * reason to have the knobs shift to a different layout
                            * when touched/turned when they're already there" */
                           'sound.prompt', 'sound.config-card', 'sound.macros']);
const HUD_MUTE = ['clear_screen', 'fill_rect', 'draw_rect', 'set_pixel', 'print', 'draw_line', 'draw_arc',
                  'draw_circle', 'fill_circle', 'draw_image', 'stipple_rect'];
function hudMutedPass(gate, layer) {
    const g = globalThis, saved = {};
    for (const n of HUD_MUTE) { saved[n] = g[n]; g[n] = () => {}; }
    hudGate = gate;
    hudLayer(layer);
    try { drawUIBody(); }
    finally {
        hudGate = null;
        hudLayer('overlay');
        for (const n of HUD_MUTE) g[n] = saved[n];
    }
}
function hudDescribeKnobs() {
    const scr = hudFrameScreen();
    if (scr === 'session.overview') return;
    if (HUD_OVERVIEWS.has(scr)) {
        hudMutedPass('card', 'knobs');
        return;
    }
    if (!HUD_FOLDS.has(scr)) return;
    hudBodyToKnobs();
    /* only a page of KNOBS folds: one that draws something else (a grid of
     * toggles, a prompt) would lose what it shows — it stays as drawn */
    const page = describeLayer(hudFrameKnobs());
    if (!page.knobs || !page.knobs.some((c) => c && c.kind !== 'blank')) { hudKnobsToBody(); return; }
    hudMutedPass('rest', 'body');
    if (!HUD_OVERVIEWS.has(hudFrameScreen())) hudKnobsToBody();   /* no overview to keep: as drawn */
}

/* The held step's page: the STEP bank's layout with THAT step's values. Drawn
 * (a) on the STEP bank whenever a step is held and (b) anywhere as THE REVEAL
 * (S.stepReveal, hold + jog right). Returns true when it drew the frame. */
/* The held step's eight cells — the STEP bank's page AND its knob rings read
 * these (registerRingCells below), so the two cannot disagree. null when no
 * step with notes is held. */
/* a Slicer step's Dir (the engine's AU_SDIR_*) */
export const STEP_DIR_NAMES = ['Slice', 'Fwd', 'Rev'];
export function heldStepCells() {
    if (S.heldStep < 0 || !S.heldStepNotes.length) return null;
    const _dash = (s) => s === '—' ? '--' : s;
    const t = S.activeTrack;
    if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        const tps   = S.drumLaneTPS[t] || 24;
        const _gateSteps = S.stepEditGate / tps;
        return [
                { kind: 'valsq', label: 'Leng', name: 'Length',
                  text: fmtStepLen(_gateSteps) },
                { kind: 'arc', label: 'Vel', name: 'Velocity', text: String(S.stepEditVel),
                  norm: Math.max(0, Math.min(1, S.stepEditVel / 127)) },
                { kind: 'arcbip', label: 'Nudg', name: 'Nudge',
                  text: (S.stepEditNudge >= 0 ? '+' : '') + S.stepEditNudge,
                  signed: Math.max(-1, Math.min(1, S.stepEditNudge / Math.max(1, tps - 1))) },
                { kind: 'blank', label: '' },
                { kind: 'valsq', label: 'Iter', name: 'Iteration',
                  text: _dash(formatStepIter(S.stepEditIter)),
                  options: STEP_ITER_LIST.map((v) => _dash(formatStepIter(v))),
                  sel: Math.max(0, STEP_ITER_LIST.indexOf(S.stepEditIter)) },
                { kind: 'arc', label: 'Prob', name: 'Probability',
                  text: (S.stepEditRand === 0 ? 100 : S.stepEditRand) + '%',
                  norm: (S.stepEditRand === 0 ? 100 : S.stepEditRand) / 100 },
                { kind: 'valsq', label: 'Ratch', name: 'Ratchet',
                  text: S.stepEditRatch <= 1 ? '--' : String(S.stepEditRatch),
                  options: ['--', '2', '3', '4'], sel: S.stepEditRatch <= 1 ? 0 : S.stepEditRatch - 1,
                  touchArc: { norm: S.stepEditRatch <= 1 ? 0 : (S.stepEditRatch - 1) / 3, bip: false } },
                { kind: 'blank', label: '' },
            ];
    }
    const ac = effectiveClip(t);
    const root = S.heldStepNotes[0];
    const noteName = midiNoteName(root);
    const noteSub = S.heldStepNotes.length > 1 ? '+' + (S.heldStepNotes.length - 1) : '';
    const noteLabel = noteSub ? noteName + noteSub : noteName;
    const tps = S.clipTPS[t][ac] || 24;
    const _gateSteps = S.stepEditGate / tps;
    return [
        /* ⚠ `blank` is about the DRAWING — the value is big text, not an arc —
         * and says nothing about whether the knob works. These two DO: K1 nudges
         * every note in the step by a scale degree, K2 by an octave
         * (ui_input_cc.mjs, the heldStep knob branch). `ringBound` tells the ring
         * rule that, because it used to infer "dead" from the shape and leave two
         * working pitch controls dark. */
        /* AUDIO: K1 is the step's slice (Q6, Josh 2026-10-27: "agreed"); no octave.
         * Its own cell, the number centred over SLICE — not the melodic page's
         * merged Note/Oct box: K2 is Pitch here, a knob of its own (Josh,
         * 2026-11-11: "slice/pitch don't need to be grouped in a box") */
        isSampledTrack(t)
            ? { kind: 'valsq', label: 'Slice', name: 'Slice', text: String(root - AU_NOTE_BASE + 1), ringBound: true }
            : { kind: 'blank', label: 'Note', name: 'Note', bigText: noteLabel, ringBound: true },
        /* A Slicer step's own sound (Josh, 2026-11-11: per-step reverse and
         * pitch — "that's the way"; "why not have start be the alt to length
         * and have length set sample length for that step"): K2 Pitch, K3 the
         * part of its chop (Length, Start behind it), K4 Reverse */
        isSampledTrack(t)
            ? { kind: 'arcbip', label: 'Pitch', name: 'Pitch', text: (S.stepEditXsemi > 0 ? '+' : '') + S.stepEditXsemi,
                signed: Math.max(-1, Math.min(1, S.stepEditXsemi / 24)) }
            : { kind: 'blank', label: 'Oct',  name: 'Note', bigText: noteLabel, ringBound: true },
        /* `opens`: touch + click flips Length / Start, so the cell wears the
         * corner brackets every alt knob wears (markKnobAlts) */
        isSampledTrack(t)
            ? (knobAltOn(2)
                ? { kind: 'arc', label: 'Start', name: 'Start', text: S.stepEditXstart + '%', norm: S.stepEditXstart / 100, opens: true }
                : { kind: 'arc', label: 'Leng', name: 'Length', text: S.stepEditXlen + '%', norm: S.stepEditXlen / 100, opens: true })
            : songPastEnd(t, ac, S.heldStep, _gateSteps) > 0
                ? { kind: 'valsq', label: 'Leng', name: 'Length ' + songPastText(songPastEnd(t, ac, S.heldStep, _gateSteps)),
                    text: songPastShort(songPastEnd(t, ac, S.heldStep, _gateSteps)) }
                : { kind: 'valsq', label: 'Leng', name: 'Length',
                    text: fmtStepLen(_gateSteps) },
        /* a Slicer plays every slice at one level (Josh, 2026-11-02: "no
         * velocity modulation"): K4 is the step's Dir there — Slice (as its
         * slice plays), or forwards / backwards whatever the slice says
         * (Josh, 2026-11-15: "b - and it should read "slice" not chop"); the
         * arrow square when set, as a MIDI clip's Dir draws */
        isSampledTrack(t) ? ((S.stepEditXrev | 0) > 0
                ? { kind: 'dirsq', label: 'Dir', name: 'Direction', text: S.stepEditXrev === 2 ? 'Rev' : 'Fwd',
                    sel: S.stepEditXrev === 2 ? 1 : 0, ringNorm: (S.stepEditXrev | 0) / 2 }
                : { kind: 'enumsq', label: 'Dir', name: 'Direction', text: 'Slice', options: STEP_DIR_NAMES, sel: 0, ringNorm: 0 })
            : { kind: 'arc', label: 'Vel', name: 'Velocity', text: String(S.stepEditVel),
                norm: Math.max(0, Math.min(1, S.stepEditVel / 127)) },
        { kind: 'arcbip', label: 'Nudg', name: 'Nudge',
          text: (S.stepEditNudge >= 0 ? '+' : '') + S.stepEditNudge,
          signed: Math.max(-1, Math.min(1, S.stepEditNudge / Math.max(1, tps - 1))) },
        { kind: 'valsq', label: 'Iter', name: 'Iteration',
          text: _dash(formatStepIter(S.stepEditIter)),
          options: STEP_ITER_LIST.map((v) => _dash(formatStepIter(v))),
          sel: Math.max(0, STEP_ITER_LIST.indexOf(S.stepEditIter)) },
        { kind: 'arc', label: 'Prob', name: 'Probability',
          text: (S.stepEditRand === 0 ? 100 : S.stepEditRand) + '%',
          norm: (S.stepEditRand === 0 ? 100 : S.stepEditRand) / 100 },
        { kind: 'valsq', label: 'Ratch', name: 'Ratchet',
          text: S.stepEditRatch <= 1 ? '--' : String(S.stepEditRatch),
          options: ['--', '2', '3', '4'], sel: S.stepEditRatch <= 1 ? 0 : S.stepEditRatch - 1,
                  touchArc: { norm: S.stepEditRatch <= 1 ? 0 : (S.stepEditRatch - 1) / 3, bip: false } },
    ];
}
/* ⭐ Held or not, the rings read the cells the PAGE draws — one source, so the
 * two can never disagree. With a step held that is its real values; without one
 * it is the idle page, whose knobs light at the floor because they are still the
 * knobs (see stepBankIdleCells). */
registerRingCells(BANK_STEP, () => heldStepCells() ||
    stepBankIdleCells(S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM));

export function drawHeldStepPage() {
    if (S.heldStep < 0) return false;
    hudScreen('track.held-step');
    /* The footer says what the jog does HERE: on the reveal it goes back; on
     * the STEP bank under a hold it does nothing (bankPageHints drops the pair). */
    const _footer = (S.stepReveal && S.activeBank !== BANK_STEP) ? [['JOG', 'BACK']] : bankPageHints(BANK_STEP);
    /* Canvaskit step editors (drum + melodic). The kit fonts don't map
     * the formatters' em dash — normalize to "--". */
    const _dash = (s) => s === '—' ? '--' : s;
    const _stepTitle = 'Step ' + (S.heldStep + 1);
    if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
        /* Drum step edit: K1 Leng, K2 Vel, K3 Nudg, K5 Iter, K6 Prob, K7 Ratch. */
        const t = S.activeTrack;
        if (S.heldStepNotes.length > 0) {
            const tps   = S.drumLaneTPS[t] || 24;
            const _gateSteps = S.stepEditGate / tps;
            const cells = heldStepCells();
            drawStepEditKitPage(_stepTitle, cells, null, _footer);
        } else {
            drawStepEditKitPage(_stepTitle, null, null, _footer);
        }
        return true;
    }
    const ac        = effectiveClip(S.activeTrack);
    if (S.heldStepNotes.length > 0) {
        /* Melodic step edit: K1 Note + K2 Oct share the merged note box
         * (same idiom as the drum NOTE FX lane box); K3 Leng, K4 Vel,
         * K5 Nudg, K6 Iter, K7 Prob, K8 Ratch. */
        const root = S.heldStepNotes[0];
        const noteName = midiNoteName(root);
        /* extra notes on the step ride alongside the name as "+2" */
        const noteSub = S.heldStepNotes.length > 1
            ? '+' + (S.heldStepNotes.length - 1) : '';
        const noteLabel = noteSub ? noteName + noteSub : noteName;
        const tps = S.clipTPS[S.activeTrack][ac] || 24;
        const _gateSteps = S.stepEditGate / tps;
        const cells = heldStepCells();
        /* a Slicer step has no merged box: K1 Slice and K2 Pitch are cells of
         * their own (heldStepCells) */
        drawStepEditKitPage(_stepTitle, cells, isSampledTrack(S.activeTrack) ? null : { name: noteName, sub: noteSub }, _footer);
        return true;
    } else if (S.stepWasEmpty) {
        drawStepEditKitPage(_stepTitle, null, null, _footer);
        return true;
    }
    /* non-empty step, notes still loading at hold threshold — fall through to bank/header */
    return false;
}

function drawUIBody() {
    /* Exit farewell: the last frame the session ever pushes — the panel
     * retains it across the hand-back to stock, so it must win over every
     * other screen. Same grammar as the LOADING screen (verb, then subject). */
    if (S.exitFarewell !== 0) {
        hudScreen('exit-farewell');
        /* Wordmark over the verb, in the app's own fonts (Josh, 2026-08-24) —
         * deliberately the SAME layout and the same two fonts as the boot text
         * screen, so the session opens and closes on one face instead of two.
         * The name goes FIRST now: it is the subject, and "Exiting..." is what
         * is happening to it.
         *
         * ⭑ hdrPrint prints VERBATIM — the header font carries real lowercase
         * d/x glyphs, and uppercasing would destroy the mark. Host `print` is
         * gone from here: it is one fixed 6px face, which is why this screen
         * used to read as a system message rather than as ours. */
        clear_screen();
        const _xn = 'dAVEBOx';
        hdrPrint(Math.max(0, Math.round((128 - hdrWidth(_xn)) / 2)), 26, _xn, 1);
        const _xl = S.exitKind === 'poweroff' ? 'Powering off...' : 'Exiting...';
        kitHudTap('Message', { big: _xn, lines: [_xl], wordmark: true });
        mvPrint(Math.max(0, Math.round((128 - mvWidth(_xl)) / 2)), 40, _xl, 1);
        return;
    }

    /* CO-RUN: shadow_ui's chain editor owns the OLED while this is active.
    /* Move-native co-run: Move firmware owns the OLED (preset browser /
     * device-edit pages). The shim's display_mode bypass keeps Move's
     * framebuffer visible while the MIDI filter stays active; we just
     * stay out of the way. Pad/step LEDs freeze at entry-time state —
     * verified harmless in real use (nothing the user does during co-run
     * depends on live LED feedback). */
    if (S.moveCoRunTrack >= 0) {
        hudScreen('co-run');
        /* The Screen view shows Move's own screen: the live mirror carries
         * Move's frame during co-run (the shim rebuilds it from the panel's
         * slices). Nothing else of Move's is readable — its knob values and
         * pages stay inside the firmware (Josh, 2026-11-10: "maybe we just
         * show the mirrored move oled in the frame?"). The knobs are drawn
         * for consistency, unlabeled ("we should still show the knobs, just
         * not labeled or anything"), but 'shown', not live: a browser press
         * replays to this UI and the module only, never to Move, so a live
         * knob here would turn something of ours the user cannot see. */
        kitHudTap('Picture', { kind: 'move', knobs: 'shown', track: S.moveCoRunTrack });
        /* Side clip buttons: the button paired to the Move track this dAVEBOx
         * track routes to blinks; the rest stay dark grey. Move's track numbering
         * is reversed (Track 1 = CC 43 = top .. Track 4 = CC 40 = bottom), so a
         * channel ch (1-4) maps to top-to-bottom bit (ch-1). Forced every
         * POLL_INTERVAL to re-assert over Move firmware's pass-through writes. */
        const _coRunCh = (S.trackChannel[S.moveCoRunTrack] | 0);
        const _litMask = (_coRunCh >= 1 && _coRunCh <= 4) ? (1 << (_coRunCh - 1)) : 0;
        /* ⚠ The paired-track blink is GONE (Josh, 2026-08-24). It owned CC 40-43
         * so co-run could show which track was paired — but those are the clip
         * buttons, and Josh's rule is that everything outside the instrument-
         * editing controls behaves as it does in track view. They paint clip
         * state now, from updateTrackLEDs, and their presses are kept. */
        return;
    }
    /* Alt-param mode is transient: any bank change, track change, or entering
     * Session View drops back to primary params. Diff-guard catches every
     * S.activeBank / S.activeTrack reassignment regardless of source. */
    if ((S.altMode || S.knobAlt) && (S.sessionView ||   /* session view can be entered via a button after altMode was set */
            S.activeBank !== S._altPrevBank ||
            S.activeTrack !== S._altPrevTrack)) {
        S.altMode = false;
        S.knobAlt = 0;                              /* the single-knob alts too (parity) */
    }
    S._altPrevBank  = S.activeBank;
    S._altPrevTrack = S.activeTrack;
    if (S.sessionOverlayHeld) { hudScreen('session-overview'); drawSessionOverview(); return; }
    if (S.daveBox) { hudScreen('dave-box'); drawDaveBox(); return; }
    if (miActive()) { hudScreen('midi-import'); drawMidiImport(); return; }
    /* AUDIO: the sample chooser, the AUDIO editor and its slice editor. */
    if (S.auChooser) { hudScreen('audio-chooser'); drawAudioChooser(); return; }
    /* ...under a held step's page (hold + jog right), as sound mode is */
    if (S.auPanel && !S.stepReveal && S.auEditor) { hudScreen('audio-wave-editor'); drawAudioWaveEditor(); return; }
    if (S.snapshotPicker) { hudScreen('snapshot-picker'); drawSnapshotPicker(); return; }
    if (S.templateManager || (S.templateNameEntry && templateTextEntryUp())) { hudScreen('template-manager'); drawTemplateManager(); return; }
    /* ⭑ The exit confirm outranks the picker (2026-09-16). Hold-Back already
     * raised it from here — checkBackHold() has no picker guard — but the
     * picker drew first and returned, so the dialog was LIVE AND INVISIBLE and
     * the picker ate the click that would answer it. The project manager was
     * the one screen with no way out. Input precedence matches, in
     * ui_input_cc.mjs (jog click and rotate). */
    if (S.confirmExit)      { hudScreen('exit-confirm'); drawExitConfirm(); return; }
    if (S.projectPadPicker) { hudScreen('project-pad-picker'); drawProjectPadPicker(); return; }
    if (S.pendingSceneBakePicker) {
        hudScreen('prompt.scene-pick');
        const _clipPick = S.scenePickFor === 'resample_clip';
        drawKitPrompt(_clipPick ? 'Resample clip' : S.scenePickFor === 'resample' ? 'Resample scene' : 'Bake scene',
                      _clipPick ? ['Tap a clip pad', 'to pick it'] : ['Tap a row or scene', 'step to pick it'],
                          [['back', S.sampleFlow ? 'menu' : 'exit']]);
        return;
    }
    if (S.mergePlacing) {
        hudScreen('prompt.merge-placing');
        /* Destination picked — DSP is committing the take. Shown so the jump
         * back to the normal screen doesn't read as a freeze. */
        drawKitPrompt('Live merge', [S.mergePlacingScene ? 'Placing the clips...' : 'Placing the clip...'], null);
        return;
    }
    if (S.mergeNoticePending) {
        hudScreen('prompt.merge-notice');
        /* The Sample menu's Live merge raised this notice; it does NOT start the merge. Plain
         * Rec begins the count-in, Back cancels. */
        drawKitPrompt('Live merge',
                          [S.mergeNoticeSingleTrack < 0 ? 'Captures all 8 tracks' : 'Captures this track',
                           'Press Rec to start'],
                          [['back', 'exit']]);
        return;
    }
    if (S.pendingMergePlacement) {
        hudScreen('prompt.merge-placement');
        drawKitPrompt('Place merged take', ['Tap a row or scene', 'step for the clips'],
                          [['back', 'exit']]);
        return;
    }
    if (S.tempoSelectActive) { hudScreen('tempo-select'); drawTempoSelect(); return; }
    if (S.mergeSoloPlacement >= 0) {
        hudScreen('prompt.merge-solo');
        drawKitPrompt('Merged take',
                          ['Tap a blinking clip', 'on track ' + (S.mergeSoloPlacement + 1) + ' to keep it'],
                          [['back', 'exit']]);
        return;
    }
    if (S.capturePlaceTrack >= 0) {
        hudScreen('prompt.capture-place');
        drawKitPrompt('Captured take',
                          ['Tap a blinking clip', 'on track ' + (S.capturePlaceTrack + 1) + ' to keep it'],
                          [['back', 'exit']]);   /* Rec still works; Back is the universal cancel */
        return;
    }
    if (S.confirmStateWipe) { hudScreen('state-wipe-confirm'); drawStateWipeConfirm(); return; }
    if (S.confirmExit)      { hudScreen('exit-confirm'); drawExitConfirm(); return; }
    if (S.confirmTypeChange) { hudScreen('type-change-confirm'); drawTypeChangeConfirm(); return; }
    if (S.confirmModuleChange) { hudScreen('module-swap-confirm'); drawModuleSwapConfirm(); return; }
    if (S.bpmMoveInfo) { hudScreen('bpm-move-info'); drawBpmMoveInfo(); return; }
    if (S.recordBlockedDialog) { hudScreen('record-blocked-dialog'); drawRecordBlockedDialog(); return; }
    if (S.confirmMacroClear)   { hudScreen('macro-clear-confirm'); drawMacroClearConfirm(); return; }
    if (S.confirmXpose) { hudScreen('xpose-confirm'); drawXposeConfirm(); return; }
    if (S.sampleMenu)       { hudScreen('sample-menu'); drawSampleMenu(); return; }
    if (S.confirmResample)  { hudScreen('resample-options'); drawResampleOptions(); return; }
    if (S.confirmBakeScene) { hudScreen('bake-scene-confirm'); drawBakeSceneConfirm(); return; }
    if (S.confirmBake) { hudScreen('bake-confirm'); drawBakeConfirm(); return; }
    if (S.rmxPresets)  { hudScreen('remix-presets'); drawRemixPresets(); return; }
    /* Modal dialogs that either screen can raise. They belong ABOVE Track
     * Control, so they are drawn before soundRender() — which returns and would
     * otherwise swallow them — and they appear in soundModeCovered() so sound
     * mode stops steering while they are up. `Mode` moving to Config is what
     * made this reachable with the global menu shut. */
    if (S.confirmConvertToDrum)    { hudScreen('convert-to-drum-confirm'); drawConvertToDrumConfirm(); return; }
    if (S.confirmConvertToConduct) { hudScreen('convert-to-conduct-confirm'); drawConvertToConductConfirm(); return; }
    if (S.menuInfoLines.length > 0){ hudScreen('menu-info'); drawMenuInfo(); return; }
    if (S.globalMenuOpen || S.tapTempoOpen) { hudScreen('global-menu'); ensureGlobalMenuFresh(); drawGlobalMenu(); return; }
    /* Perf Mode OLED takeover (Session View + Loop held or locked) */
    if (S.sessionView && (S.loopHeld || S.perfViewLocked)) { hudScreen('perf-mode-oled'); drawPerfModeOled(); return; }

    /* SOUND MODE draws the whole screen itself (block picker / bank pages /
     * module browser). It sits HERE, below every overlay above, so anything
     * that grabs the OLED — the global menu, tap tempo, perf mode, a confirm,
     * a picker — wins over it. It used to be the first check and painted over
     * all of them. Sound mode isn't dismissed by those; it just stops drawing
     * and comes back when they close. */
    /* ⭑ THE REVEAL (spec §2): hold a step, jog right — the STEP bank's page
     * for that step, on top of whatever was up, sound mode included (it is
     * covered, see soundModeCovered). Jog left or the release removes it. */
    if (S.stepReveal) { clear_screen(); if (drawHeldStepPage()) return; }
    if (soundRender()) return;
    /* awaitingProjectSelect keeps the loading screen up for the gap between
     * init and the picker opening (LED init has to finish first). Without it
     * that window renders the ordinary session view of an EMPTY instance — a
     * fake, playable-looking project flashing up in the one flow whose whole
     * point is that nothing is loaded yet. The picker's own draw is checked
     * earlier and still wins the moment it opens.
     * NOT done by setting stateLoading: the picker's open condition in tick()
     * requires !stateLoading, so that would deadlock it closed. */
    /* The switch's own loading screen (see _pppLoad). ⚠ It EXPIRES: a switch
     * that fails somewhere we did not foresee must not leave the session
     * behind a loading screen for good. The whole handover is ~4 s. */
    if (S.switchLoading && S.clockMs - S.switchLoading.at < SWITCH_LOADING_MAX_MS) {
        hudScreen('loading.switch');
        drawLoadingScreen(S.switchLoading.name, S.switchLoading.stage);
        return;
    }
    if (S.stateLoading || S.bootSplashMs > 0 ||
            (S.awaitingProjectSelect && !S.projectPadPicker)) {
                hudScreen('loading.start');
        /* Loading screen (v3): plain text, no artwork. The dAVEBOx splash
         * bitmap moved UP a level — it is the HOST session splash now
         * (dbxhost splash.hex contract) — so the module showing it again
         * mid-switch read as a second product. From the moment a project is
         * picked to the moment the sequencer is ready, everything on screen
         * says one thing: which set is loading. (The host actuator shows
         * "Loading <name>" during its half; this is the davebox half.) */
        drawLoadingScreen(S.currentSetName || '', 'Starting the sequencer');
        return;
    }
    /* A load's Dave outstays the load until its minimum (loadDaveTick). */
    if (S.loadDave !== null && S.loadDave !== undefined) {
        hudScreen('loading.dave');
        drawDaveLoading(S.loadDave);
        return;
    }

    clear_screen();
    if ((S.songView || (S.songClipEd && S.songDlg)) && songModalUp()) { hudScreen('song.dialog'); drawSongModal(); return; }
    /* A held step or Loop in Song mode: the song's screen, over a knob's
     * bank card. */
    if (S.songView && !S.sessionView && (S.songHeld || S.songLoopHold)) {
        hudScreen('song.held'); drawSongScreen(); return;
    }
    if (S.sessionView) {
        /* Touch reveals the mix. A knob touch, a jog touch, or the timeout after
         * a turn opens the 8-track mixer page for the selected mode — the same
         * gesture and the same window as a clip param bank, which is what makes
         * the mixer feel like part of the instrument rather than a mode.
         *
         * Deliberately ABOVE the popup branch: the page is the richer read-out
         * (eight tracks vs one), so while a knob is held it should win. Other
         * popups still show once the finger lifts and the window closes. */
        /* (Never over Session's MACROS bank: sound mode draws that page, and
         * this guards the one tick before the tick opens it.) */
        if (sessMixerShown() && !S.sessMacros) {
            hudScreen('session.mixer');
            drawSessionMixerPage();
            return;
        }
        /* A notice is a CARD over the session view, not a screen of its own
         * (Josh, 2026-09-05: "I was thinking of a pop-up window … but it's just
         * a full screen"): the underlay draws as usual and drawUI puts the card
         * on top. Only the gauge popup keeps its full screen — the bar wants the
         * room. ⚠ Gate on the GAUGE, not on "not a card": the old test sent the
         * card notices (snapshot save/recall) through here too, so they drew a
         * full-screen copy with an empty bar underneath their own card. */
        if (S.actionPopupEndTick >= 0 && !S.actionPopupCard && S.actionPopupGauge >= 0) {
            hudScreen('session.gauge');
            const _n = S.actionPopupLines.length;
            kitHudTap('LevelCard', { text: S.actionPopupLines.slice(0, 2).join(' · '), frac: S.actionPopupGauge });
            {
                /* Gauge popup: text sits high so the bar owns the lower half.
                 * Same geometry as sound mode's level read-out, so the two
                 * levels look like the same control seen from two places. */
                print(4, 18, S.actionPopupLines[0], 1);
                if (_n >= 2) print(4, 30, S.actionPopupLines[1], 1);
                const _bx = 4, _bw = 120, _by = 46, _bh = 6;
                draw_rect(_bx, _by, _bw, _bh, 1);
                const _fw = Math.round((_bw - 2) * S.actionPopupGauge);
                if (_fw > 0) fill_rect(_bx + 1, _by + 1, _fw, _bh - 2, 1);
                /* Unity tick, drawn ABOVE the bar rather than inside it — a
                 * mark inside would be swallowed by the fill exactly when you
                 * are on it, which is the moment it has to be visible. */
                if (S.actionPopupGaugeMark >= 0) {
                    const _mx = _bx + 1 + Math.round((_bw - 2) * S.actionPopupGaugeMark);
                    fill_rect(_mx, _by - 4, 1, 3, 1);
                }
            }
            return;
        }
        /* dAVEBOx banner — the white bar carrying the wordmark while stopped.
         * While the transport runs the bar becomes a WINDOW (Josh, 2026-09-05):
         * a random collected Dave scrolls behind it, one bar down and one bar
         * up, and the wordmark is gone for the duration — full width, no mark.
         * The letter-swap dance that used to run here ('@', '3', 'o' on the
         * beat) retired with it.
         *
         * The wordmark is set in the BIG font (Josh, 2026-08-25, picking it off
         * the rendered candidates). It is the only large face that keeps the
         * mark's own casing: the movy font scaled up is a caps design and reads
         * DAVEBOX, and the 6x6 bank-heading font is no bigger than the 5x7 the
         * bar used before. */
        hudScreen('session.overview');
        const _arBar = auRecBarText();
        if (_arBar) {
            /* an Audio track's input take names itself where the wordmark sits */
            fill_rect(0, 0, 128, MARK_BAR_H, 1);
            drawWordmark(_arBar);
        } else if (S.playing && S.bannerDave >= 0) {
            drawBannerDave();
        } else {
            fill_rect(0, 0, 128, MARK_BAR_H, 1);
            drawWordmark('dAVEBOx');
        }
        /* THE SNAPSHOT LAYER NAMES ITSELF (Josh, 2026-09-05, device): while
         * Capture is held past the threshold, the row under the banner reads
         * SNAPSHOTS in the bank-heading face, centred, in place of the
         * metronome word — a mode you are in, not a flash you missed. */
        drawInfoRow2();
        drawOverviewTracks(overviewHints());
        return;
    }

    /* Track View — priority display state machine */
    const bank      = S.activeBank;
    /* ⭑ The LATCH (now the plain jog click, Josh 2026-08-31; Shift+click
     * 2026-08-25 before that) is a way to be "in" the bank display that does
     * not expire — that is the whole point of it. Folded into the ONE
     * predicate every screen reads rather than added at each screen, so a
     * bank that forgot to check it cannot exist.
     * ⭑ TOUCH-REVEAL is back as a SWITCH (Josh, 2026-09-30, default On; it
     * was retired 2026-08-31): bankCardShown() adds it to the render only. */
    const inTimeout = bankCardShown();

    /* The action popup, COMPRESS LIMIT and NO NOTE used to take this whole
     * screen. They are notice cards now, drawn over it by drawUI. */

    /* Step edit — ON THE STEP BANK (spec §2, 2026-09-02): a held step is the
     * screen there; everywhere else it changes nothing (the reveal excepted,
     * drawn above sound mode below). */
    if (S.heldStep >= 0 && S.activeBank === BANK_STEP && drawHeldStepPage()) return;

    /* The PADMODE bank is contextual: while a chord slot is held it shows that
     * slot's settings (the knobs edit them), and its own settings otherwise.
     * On any other bank a held chord changes nothing here. */
    /* Only while the bank's page is up (latched, just chosen, or peeked by a
     * knob touch) — never over the resting track overview (Josh, 2026-09-23). */
    if (bank === BANK_CHORD && inTimeout && chordEditSlot() >= 0) {
        hudScreen('track.chord-slot');
        const _cs = chordSlotCells(S.activeTrack, chordEditSlot());
        /* Touching K8 says how to fire it, as stock's trigger footer does. */
        drawKitPage(_cs.title, _cs.cells, false,
            S.knobTouched === 7 ? [['CLK', 'RESET']]
            : _cs.plain.length ? [[_cs.plain.join('/'), 'NOT IN KEY']] : null);
        /* The header is the CHORD, as it changes — "vi · AMIN7/C" — in the
         * small face, which keeps the numeral's case (the kit headers
         * uppercase, and "VI" would say major). */
        fill_rect(0, 0, 128, MV_BAR_Y, 0);
        const _ht = fit4x5(_cs.title, 124);
        fontPrint4x5(Math.round((128 - fontWidth4x5(_ht)) / 2), 1, _ht, 1);
        fill_rect(0, MV_BAR_Y, 128, 1, 1);
        return;
    }
    /* A held Custom chord: its assign card, titled with the chord it holds. */
    if (bank === BANK_CHORD && inTimeout && customCardSlot() >= 0) {
        hudScreen('track.custom-slot');
        const _cc = customCardCells(S.activeTrack, customCardSlot());
        drawKitPage(_cc.title, _cc.cells, false, S.knobTouched === 7 && !S.shiftHeld ? [['CLK', 'RESET']] : null);   /* K8 touch + click resets, as the Chord slot card says */
        fill_rect(0, 0, 128, MV_BAR_Y, 0);
        const _ht = fit4x5(_cc.title, 124);
        fontPrint4x5(Math.round((128 - fontWidth4x5(_ht)) / 2), 1, _ht, 1);
        fill_rect(0, MV_BAR_Y, 128, 1, 1);
        return;
    }
    if (bank === BANK_CHORD && inTimeout) {
        hudScreen('track.padmode');
        /* an Audio track's PAD MODE: the Layout of its chops on the pads */
        drawKitPage(bankHeaderName(S.activeTrack, BANK_CHORD),
                    isSampledTrack(S.activeTrack) ? auPadModeCells(S.activeTrack) : padModeBankCells(S.activeTrack), false,
                    isSampledTrack(S.activeTrack) ? null : bankPageHints(BANK_CHORD));
        return;
    }

    /* Loop view: own priority state so screen is fully cleared first. */
    if (loopViewActive()) {
        hudScreen('track.loop-length');
        /* The gestures are FOOTER pills, as on every other screen (Josh,
         * 2026-09-26: "agree with all recommendations" — the footer audit):
         * step buttons change the length by a page, the jog by a step. The
         * length itself sits in the middle of the screen. */
        /* Loop + Copy: the step buttons copy and paste whole pages. */
        const _pageCopy = S.copyHeld && !S.stepIntervalMode;
        const _pageSrc  = !!(S.copySrc && (S.copySrc.kind === 'page' || S.copySrc.kind === 'cut_page'));
        const _pageCut  = _pageSrc ? S.copySrc.kind === 'cut_page' : S.shiftHeld;
        function _drawLoopSteps(steps) {
            kitHudTap('KitBigValue', { num: steps, unit: 'of 256 steps' });
            const _l4  = 'Steps: ' + steps + '/256';
            const _l4x = Math.floor((128 - _l4.length * 6) / 2);
            const _nvX = _l4x + 7 * 6;
            const _nvW = (_l4.length - 7) * 6;
            fill_rect(_nvX - 1, 28, _nvW + 2, 14, 1);
            print(_l4x, 30, 'Steps: ', 1);
            print(_nvX, 30, steps + '/256', 0);
            /* no source yet: Shift + step takes a CUT source (the title says
             * "Cut page"), and the plain row says Shift does that */
            drawKitHintRow(MV_FOOTER_Y, _pageCopy
                ? (_pageSrc ? [['STEP', 'PASTE']] : S.shiftHeld ? [['STEP', 'CUT']] : [['STEP', 'COPY'], ['SHFT', 'CUT']])
                : [['STEP', 'PAGE'], ['JOG', 'STEP']]);
        }
        function _drawLoopTitle(title) {
            if (_pageCopy) title = _pageCut ? 'Cut page' : 'Copy page';
            kitHudTap('KitHeader', { text: title });
            print(Math.floor((128 - title.length * 6) / 2), 4, title, 1);
        }
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
            const t   = S.activeTrack;
            const len = S.drumLaneLength[t];
            if (S.activeBank === 7) {
                const _allBlink = Math.floor(S.clockMs / 220) % 2 === 0;
                const _l1 = (_pageCopy ? (_pageCut ? 'Cut page' : 'Copy page') : 'Clip length')
                    + '-' + (_allBlink ? 'ALL' : '   ') + ' lanes';
                print(Math.floor((128 - _l1.length * 6) / 2), 4, _l1, 1);
                kitHudTap('KitHeader', { text: (_pageCopy ? (_pageCut ? 'Cut page' : 'Copy page') : 'Clip length') + ' — all lanes' });
            } else {
                _drawLoopTitle('Lane length');
            }
            fill_rect(0, 15, 128, 1, 1);
            _drawLoopSteps(len);
        } else {
            const ac_l    = effectiveClip(S.activeTrack);
            const steps_l = S.clipLength[S.activeTrack][ac_l];
            _drawLoopTitle('Clip Length');
            fill_rect(0, 15, 128, 1, 1);
            _drawLoopSteps(steps_l);
        }
        return;
    }

    /* Arp Steps interval overlay: persistent bank overview while jog-clicked into
     * step-interval mode on SEQ ARP (4) or TARP (5). K1-K8 = per-step scale-degree
     * offsets (±24); pad grid is the persistent step-vel level editor handled in
     * updateTrackLEDs. Renders REGARDLESS of knob-touch / inTimeout (persistent). */
    if (bank >= 0 && S.stepIntervalMode && !S.sessionView && (bank === 4 || bank === 5)) {
        hudScreen('track.arp-steps');
        /* Repeat-groove-style single 8-column row: bipolar bars (±24
         * scale-degree offset) around a dotted centerline, step number under
         * each bar; touched step inverts its number, header = "Offset: +N". */
        const t      = S.activeTrack;
        const isSeq  = (bank === 4);
        const _ac    = effectiveClip(t);
        const _velPage = S.arpVelPage;   /* page 3 = absolute step velocity */
        const arr    = _velPage ? (isSeq ? S.seqArpStepVel[t][_ac] : S.tarpStepVel[t])
                                : (isSeq ? S.seqArpStepInt[t][_ac] : S.tarpStepInt[t]);
        const _llRaw = isSeq ? (S.seqArpStepLoopLen[t][_ac] | 0) : (S.tarpStepLoopLen[t] | 0);
        const _ll    = (_llRaw >= 1 && _llRaw <= 8) ? _llRaw : 8;
        const _tk    = S.knobTouched;
        if (_tk >= 0 && _tk < _ll) {
            const _v = arr[_tk] | 0;
            if (_velPage) drawKitTouchedHeader('Velocity: ' + (_v === 0 ? 'Off' : _v > 127 ? 'Thru' : _v));
            else          drawKitTouchedHeader('Pitch: ' + (_v > 0 ? '+' : '') + _v);
        } else {
            const _hName = _velPage ? 'Step Vel' : 'Step Pitch';
            drawBankHeading(_hName, false, false, bankPagesRight(bank));
        }
        /* The Shift page is announced in the FOOTER, as every other screen's
         * modifiers are (Josh, 2026-09-26: "instead of having the shift
         * indicator on the header, we need to add a footer pill hint and adjust
         * the rest of the screen accordingly"). The bars and step numbers sit
         * above it. */
        drawKitHintRow(MV_FOOTER_Y, [['BACK', 'OUT']]);
        kitHudTap('Bars', { values: Array.from(arr).slice(0, 8).map((v) => v | 0), len: _ll, touched: _tk,
                            mode: _velPage ? 'vel' : 'pitch', min: _velPage ? 0 : -24, max: _velPage ? 128 : 24 });
        const _colW = 16, _barW = 10, _top = 14, _bot = 45, _numY = 48;
        const _cy = Math.floor((_top + _bot) / 2);
        if (_velPage) fill_rect(0, _bot + 1, 128, 1, 1);   /* velocity baseline */
        else for (let x = 0; x < 128; x += 2) set_pixel(x, _cy, 1);
        for (let k = 0; k < 8; k++) {
            const _x = k * _colW + 3;
            if (k >= _ll) {
                fill_rect(_x + 3, _bot - 1, 4, 1, 1);   /* inactive stub */
                continue;
            }
            const _v = arr[k] | 0;
            if (_velPage) {
                /* absolute velocity: bar up from the baseline; 0 = step off;
                 * Thru (default) = full-height dithered bar */
                if (_v > 127) {
                    drawThruBar(_x, _barW, _top, _bot);
                } else if (_v > 0) {
                    const _h = Math.max(1, Math.round(_v / 127 * (_bot - _top)));
                    fill_rect(_x, _bot - _h, _barW, _h, 1);
                }
            } else {
                const _mag = Math.round(Math.abs(_v) / 24 * (_cy - _top));
                if (_v === 0) fill_rect(_x, _cy - 1, _barW, 3, 1);
                else if (_v > 0) fill_rect(_x, _cy - _mag, _barW, Math.max(1, _mag), 1);
                else fill_rect(_x, _cy + 1, _barW, Math.max(1, _mag), 1);
            }
            const _num = String(k + 1);
            const _nw = mvWidth(_num);
            const _nx = Math.round(k * _colW + _colW / 2 - _nw / 2);
            if (k === _tk) {
                fill_rect(k * _colW + 2, _numY - 1, _colW - 4, 7, 1);
                mvPrint(_nx, _numY, _num, 0);
            } else {
                mvPrint(_nx, _numY, _num, 1);
            }
        }
        return;
    }


    /* Conductor banks (Responder/Octave/When): per-track 2x4 grid, shown on knob
     * touch / bank-select timeout; idle falls through to the resting overview like
     * the Conduct bank. Gated on PAD_MODE_CONDUCT so it never affects melodic/drum. */
    if (S.trackPadMode[S.activeTrack] === PAD_MODE_CONDUCT &&
            (bank === BANK_RESPONDER || bank === BANK_OCTAVE || bank === BANK_WHEN) &&
            bankCardShown()) {
        hudScreen('track.conduct');
        const _ch = bankHeaderName(S.activeTrack, bank);
        if (bank === BANK_RESPONDER) {
            const _cc = S.trackActiveClip[S.activeTrack] | 0;
            drawConductToggleGrid(_ch, function(k){ return S.condResp[_cc][k]; },
                                  bankPageHints(bank));
        } else if (bank === BANK_OCTAVE) {
            drawConductTrackGrid(_ch, function(k){ if (S.trackPadMode[k] === PAD_MODE_DRUM) return '--'; const o = S.condOct[S.trackActiveClip[S.activeTrack] | 0][k]; return o === 0 ? '--' : (o > 0 ? '+' + o : '' + o); }, 'Cndct', bankPageHints(bank));
        } else { /* BANK_WHEN */
            const _wc = S.trackActiveClip[S.activeTrack] | 0;
            drawConductToggleGrid(_ch, function(k){ return S.condWhen[_wc][k]; },
                                  bankPageHints(bank), 'Now', 'Next');
        }
        return;
    }

    if (bank >= 0 && bankCardShown()) {
        hudScreen('track.bank');
        /* SOUND + CONFIG's card is the GATEWAY prompt. Reached here only while
         * sound mode is CLOSED — the knob-touch PEEK of a track remembered on
         * this bank at rest (the mode no longer holds the screen open there;
         * Josh, 2026-09-01, THE ONE LAW), and the one-tick gap before a queued
         * entry resolves. Open sound mode never gets this far: drawUI routed to
         * soundRender above. Without this, BANKS[11]'s stub knobs drew a blank
         * eight-cell kit page. */
        if (bank === BANK_SOUND) {
            hudScreen('track.sound-card');
            renderTrackGatewayCard(S.activeTrack);
            return;
        }
        if (bank === BANK_CONFIG) {
            hudScreen('track.config-card');
            renderConfigCardPeek(S.activeTrack);
            return;
        }
        /* MACROS at rest, same gap: the page from the store, values as last
         * seen (sound mode owns the reads; a peek pays for none). */
        if (bank === BANK_MACROS) {
            hudScreen('track.macros-card');
            renderMacrosPeek(S.activeTrack);
            return;
        }
        /* AUTOMATION: the list of what is automated in this clip, its menu
         * and its ops (ui_automation_bank). The heading is a bank heading. */
        if (bank === BANK_AUTOMATION) {
            hudScreen('track.automation');
            clear_screen();
            /* With a row selected, the header's right label is ITS cycle and the
             * page being viewed ("2 BAR PG 1/2"), and a multi-page cycle gets
             * the track overview's page bar — the grid follows the row. */
            const cy = (S.autoCycle && S.autoCycle.t === S.activeTrack) ? S.autoCycle : null;
            drawBankHeading(bankDisplayName(S.trackPadMode[S.activeTrack], BANK_AUTOMATION), false, false,
                            cy ? cy.text + (cy.pages > 1 ? ' PG ' + (cy.page + 1) + '/' + cy.pages : '') : null);
            drawAutomationBankBody();
            if (autoOpsOpen()) {
                /* The ops pop-up shows the lane: its graph, and the page bar
                 * as the graph's bottom edge (always, one page or many). */
                if (cy) {
                    const g = drawAutomationOpsGraph(cy);
                    drawPositionBarGeom({ lsBase: cy.off, len: cy.len, viewPage: cy.page, playStep: g.playStep,
                                          barY: g.barY, spanX: g.spanX, spanW: g.spanW });
                }
            } else if (cy && cy.pages > 1)
                drawPositionBarGeom({ lsBase: cy.off, len: cy.len, viewPage: cy.page, playStep: autoLanePlayStep(cy) });
            return;
        }
        if (bank === BANK_STEP) {
            hudScreen('track.step');
            /* STEP with nothing held: no cells, just "Hold step to edit". A held
             * step is drawn by the step-edit block above, before the card gate —
             * a held step is the reason for being here. */
            drawStepEditKitPage(BANKS[BANK_STEP].name, null, null, bankPageHints(BANK_STEP), true);
            return;
        }
        const isDrumLaneBank = (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && bank === 0);
        if (isDrumLaneBank) {
            /* DRUM LANE bank overview: mirrors CLIP bank at lane level */
            const t    = S.activeTrack;
            const ac   = effectiveClip(t);
            const lane = S.activeDrumLane[t];
            const len  = S.drumLaneLength[t];
            const tpsIdx = Math.max(0, TPS_VALUES.indexOf(S.drumLaneTPS[t]));
            const eucN = Math.min(S.drumLaneEuclidN[t][lane] | 0, len);
            const _dlRev = S.drumLanePlaybackAudioReverse[t][lane] | 0;
            const _dlDir = S.drumLanePlaybackDir[t][lane] | 0;
            const cells = [
                withTouchArc({ kind: 'frac', label: knobAltOn(0) ? 'Zoom' : 'Res',
                  name: knobAltOn(0) ? 'Zoom' : 'Resolution', text: fmtRes(tpsIdx),
                  options: [0,1,2,3,4,5].map(fmtRes), sel: tpsIdx }),
                { kind: 'valsq', label: 'Strch', name: 'Beat Stretch',
                  text: fmtStretch(S.bankParams[t][0][1]) },
                { kind: 'valsq', label: knobAltOn(2) ? 'Nudge' : 'Shift',
                  name: knobAltOn(2) ? 'Nudge' : 'Clock Shift',
                  text: fmtSign(S.bankParams[t][0][2]) },
                { kind: 'action', oneWay: true, label: 'Lgto', name: 'Apply Legato', text: '->', opens: true,
                  btnPhase: triggerPhase('lgto', S.knobTouched === LGTO_KNOB) },
                { kind: 'valsq', label: 'Eucld', name: 'Euclid Fill', text: String(eucN) },
                { kind: 'action', oneWay: true, label: 'Crop', name: 'Crop to Loop', text: '->', opens: true,
                  btnPhase: triggerPhase('crop', S.knobTouched === CROP_KNOB) },
                knobAltOn(6)
                    ? toggleCell('Revrs', 'Reverse Style', _dlRev,
                                 fmtRevStyle(1), fmtRevStyle(0))
                    : { kind: 'dirsq', label: 'Dir', name: 'Playback Dir',
                        text: fmtPlayDir(_dlDir), options: KIT_DIR_NAMES, sel: _dlDir },
                { kind: 'action', oneWay: true, label: 'Imprt', name: 'Import MIDI', text: '->', opens: true,
                  btnPhase: triggerPhase('import', S.knobTouched === IMPORT_KNOB) },
            ];
            /* Named by bankDisplayName, not spelled here — this literal and
             * the one below are how the picker and the header drifted apart. */
            drawKitPage(bankHeaderName(S.activeTrack, 0), markKnobAlts(cells, 0), false, bankPageHints(0));
        } else if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && bank === 7) {
            /* ALL LANES bank overview */
            const t = S.activeTrack;
            const rv = S.bankParams[t][7][0];
            const qv = S.bankParams[t][7][3];
            /* Dir is the drum track's one bank-knob lane: a held step shows
             * what it plays there (the Reverse alt has no lane). */
            const dv = knobAltOn(6) ? S.bankParams[t][7][6] : heldKnobVal(7, 6, false, S.bankParams[t][7][6]);
            const DIQ_LABELS = ['Off','1/64','1/32','1/16','1/16t','1/8','1/8t','1/4','1/4t'];
            const _inq = S.drumInpQuant[t] | 0;
            const cells = [
                rv < 0 ? { kind: 'frac', label: 'Res', name: 'Resolution', text: '--' }
                       : withTouchArc({ kind: 'frac', label: 'Res', name: 'Resolution', text: fmtRes(rv),
                           options: [0,1,2,3,4,5].map(fmtRes), sel: rv }),
                { kind: 'valsq', label: 'Strch', name: 'Beat Stretch',
                  text: fmtStretch(S.bankParams[t][7][1]) },
                { kind: 'valsq', label: knobAltOn(2) ? 'Nudge' : 'Shift',
                  name: knobAltOn(2) ? 'Nudge' : 'Clock Shift',
                  text: fmtSign(S.bankParams[t][7][2]) },
                qv <= 0 ? { kind: 'valsq', label: 'Quant', name: 'Quantize', text: '--' }
                        : { kind: 'arc', label: 'Quant', name: 'Quantize',
                            text: fmtPct(qv), norm: Math.min(1, qv / 100) },
                { kind: 'action', oneWay: true, label: 'Crop', name: 'Crop to Loop', text: '->', opens: true,
                  btnPhase: triggerPhase('crop', S.knobTouched === ALL_LANES_CROP_KNOB) },
                withTouchArc({ kind: 'frac', label: 'InQnt', name: 'Input Quantize',
                  text: _offDash(DIQ_LABELS[_inq]), options: DIQ_LABELS.map(_offDash), sel: _inq }),
                dv < 0 ? { kind: 'valsq', label: knobAltOn(6) ? 'Revrs' : 'Dir',
                           name: knobAltOn(6) ? 'Reverse Style' : 'Playback Dir', text: '--' }
                       : (knobAltOn(6)
                            ? toggleCell('Revrs', 'Reverse Style', dv,
                                         fmtRevStyle(1), fmtRevStyle(0))
                            : { kind: 'dirsq', label: 'Dir', name: 'Playback Dir',
                                text: fmtPlayDir(dv), options: KIT_DIR_NAMES, sel: dv }),
                toggleCell('RSync', 'Repeat Sync', S.bankParams[t][7][7],
                           fmtBool(1), fmtBool(0)),
            ];
            /* The ICON blinks now, not an "ALL" prefix (headerGlyphNow). */
            drawKitPage('ALL LANES', markKnobAlts(cells, 7), false,
                        bankPageHints(7));
        } else if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && bank === 1) {
        /* Drum NOTE/NOTEFX bank: K1=Gate K2=Vel K3=Qnt */
        /* Drum NOTE FX: K1+K2=Oct/Note (merged), K3=Vel, K4=Qnt, K5=Len(placeholder), K6=Gate */
        const t     = S.activeTrack;
        const vals  = S.bankParams[t][1];
        const _lane = S.activeDrumLane[t];
        const _dlNote  = S.drumLaneNote[t][_lane];
        const _lenMode = S.drumLaneLenMode[t][_lane] | 0;
        const LEN_OPTS = [0,1,2,3,4,5,6,7,8].map(fmtLen);
        /* K1+K2 share the merged Oct/Note box (drawn as part of this page's
         * widget pass, BEFORE the enum overlay so a touched Len list draws on
         * top of it). Their labels don't value-swap on touch — the box already
         * shows the note readout. */
        const cells = [
            { kind: 'blank', label: 'Oct',  name: 'Lane Note' },
            { kind: 'blank', label: 'Note', name: 'Lane Note' },
            { kind: 'arcbip', label: 'Vel', name: 'Velocity Offset', text: fmtSign(vals[1]),
              signed: Math.max(-1, Math.min(1, (vals[1] | 0) / 127)) },
            { kind: 'arc', label: 'Quant', name: 'Quantize', text: fmtPct(vals[2]),
              norm: Math.max(0, Math.min(1, (vals[2] | 0) / 100)) },
            withTouchArc({ kind: 'valsq', label: 'Len>', name: 'Note Length', text: fmtLen(_lenMode),
              options: LEN_OPTS, sel: _lenMode }),
            { kind: 'arc', label: '>Gate', name: 'Gate Time', text: fmtPct(vals[0]),
              norm: Math.max(0, Math.min(1, (vals[0] | 0) / 400)) },
            { kind: 'blank', label: '' },
            { kind: 'blank', label: '' },
        ];
        {
            const _tch = S.knobTouched;
            const _tcell = _tch >= 0 && cells[_tch] && cells[_tch].name ? cells[_tch] : null;
            kitUseLayout('bank');   /* see drawSessionMixerPage */
            if (_tcell) drawKitTouchedHeader(_tcell.name);
            else drawBankHeading('NOTE FX', false);
            drawKitCells(cells, _tch);
            /* merged Oct/Note box over the K1+K2 widget span — same read-out as
             * the melodic step editor: big note name, MIDI number alongside. */
            drawNoteBox(midiNoteName(_dlNote), String(_dlNote), _tch === 0 || _tch === 1);
            /* Same retirement as drawKitPage above — this is the drum-lane
             * flavour of the same bank, and the two must not disagree. */
            const _ovi2 = enumOverlayIdx(_tch);
            drawKitEnumOverlay(cells, _ovi2);
        }

        } else if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && bank === 5) {
            hudScreen('track.drum-velocity');
        /* Drum RPT GROOVE bank overview — 8 steps, vel scale (unshifted) or nudge (Shift) */
        const t    = S.activeTrack;
        const lane = S.activeDrumLane[t];
        syncDrumRepeatState(t, lane);
        /* Single 8-column step row: bar height = absolute step velocity
         * (1-127) on the standard page, bipolar nudge (±50%) on the jog-click
         * page; filled = gate on, outline = gate off; step number under each
         * bar (touched step inverts + header shows STEP N: value). Steps past
         * the gate length draw a stub tick and no number. */
        const _gLen = S.drumRepeatGateLen[t][lane];
        const _tk = S.knobTouched;
        if (_tk >= 0 && _tk < _gLen) {
            const _ndg = S.drumRepeatNudge[t][lane][_tk];
            const _tv  = S.drumRepeatVelScale[t][lane][_tk] | 0;
            const _val = S.altMode
                ? (_ndg > 0 ? '+' : '') + _ndg + '%'
                : (_tv > 127 ? 'Thru' : String(_tv));
            /* No step number here — the touched step's own number is already
             * highlighted in the row below. */
            drawKitTouchedHeader((S.altMode ? 'Nudge' : 'Velocity') + ': ' + _val);
        } else {
            /* ⚠ This one still said 'REPEAT GROOVE' after the rename, so a drum
             * track's bank-5 header disagreed with its own picker AND overflowed
             * the header budget at 131px. Found by the source scan, not by the
             * name table — a table can only catch a wrong name, never a second
             * place that names things. */
            drawBankHeading(bankHeaderName(S.activeTrack, 5), false, false, bankPagesRight(5));
        }
        /* Bars end at 45 and the numbers sit at 48 (the Arp Steps page's
         * geometry), leaving the footer row free for the KNB+CLK hint. */
        const _colW = 16, _barW = 10, _top = 14, _bot = 45, _numY = 48;
        kitHudTap('Bars', { values: Array.from({ length: 8 }, (_, k) => S.altMode ? (S.drumRepeatNudge[t][lane][k] | 0) : (S.drumRepeatVelScale[t][lane][k] | 0)),
                            len: _gLen, touched: _tk, mode: S.altMode ? 'nudge' : 'vel', min: S.altMode ? -50 : 0, max: S.altMode ? 50 : 128 });
        if (S.altMode) {
            /* dotted center baseline for the bipolar nudge page */
            const _cy = Math.floor((_top + _bot) / 2);
            for (let x = 0; x < 128; x += 2) set_pixel(x, _cy, 1);
        } else {
            fill_rect(0, _bot + 1, 128, 1, 1);   /* velocity baseline */
        }
        for (let k = 0; k < 8; k++) {
            const _x = k * _colW + 3;
            if (k >= _gLen) {
                fill_rect(_x + 3, _bot - 1, 4, 1, 1);   /* inactive stub */
                continue;
            }
            const gateOn = !!(S.drumRepeatGate[t][lane] & (1 << k));
            if (S.altMode) {
                const _cy = Math.floor((_top + _bot) / 2);
                const _n = S.drumRepeatNudge[t][lane][k] | 0;
                const _mag = Math.round(Math.abs(_n) / 50 * (_cy - _top));
                const _y = _n >= 0 ? _cy - _mag : _cy + 1;
                const _h = Math.max(1, _mag);
                if (_n === 0) fill_rect(_x, _cy - 1, _barW, 3, 1);
                else if (gateOn) fill_rect(_x, _y, _barW, _h, 1);
                else rectOutline(_x, _y, _barW, Math.max(2, _h), 1);
            } else {
                const _v = S.drumRepeatVelScale[t][lane][k] | 0;
                if (_v > 127) {
                    /* Thru: full-height dithered bar (outline when gated off) */
                    if (gateOn) drawThruBar(_x, _barW, _top, _bot);
                    else rectOutline(_x, _top, _barW, _bot - _top + 1, 1);
                } else {
                    const _h = Math.max(1, Math.round(_v / 127 * (_bot - _top)));
                    const _y = _bot - _h;
                    if (gateOn) fill_rect(_x, _y, _barW, _h, 1);
                    else rectOutline(_x, _y, _barW, Math.max(2, _h), 1);
                }
            }
            const _num = String(k + 1);
            const _nw = mvWidth(_num);
            const _nx = Math.round(k * _colW + _colW / 2 - _nw / 2);
            if (k === _tk) {
                fill_rect(k * _colW + 2, _numY - 1, _colW - 4, 7, 1);
                mvPrint(_nx, _numY, _num, 0);
            } else {
                mvPrint(_nx, _numY, _num, 1);
            }
        }
        drawKitHintRow(MV_FOOTER_Y, bankPageHints(5));
        } else if (S.trackPadMode[S.activeTrack] !== PAD_MODE_DRUM && bank === 1) {
        /* Melodic NOTE FX: K1=Oct, K2=Ofs, K3=Vel, K4=Qnt, K5=Len, K6=>Gate,
         * K7=blocked, K8=Rnd — canvaskit grid (proportional labels, so
         * ">Gate" needs no widened cell). */
        const t     = S.activeTrack;
        const knobs = BANKS[1].knobs;
        const vals  = S.bankParams[t][1];
        const RND_ALG_NAMES_NFX = ['Pure', 'Gaus', 'Walk'];
        /* Conductor reuses melodic NOTE FX but only Oct(K1)/Ofs(K2)/Rnd(K8) +
         * alt-K8 random-mode apply — they shape the conductor note before its
         * offset is derived. K3-K6 (Vel/Qnt/Len/Gate) are inert/greyed. */
        const _conductNfx = S.trackPadMode[S.activeTrack] === PAD_MODE_CONDUCT;
        const cells = [];
        const _focus = autoLaneFocus();
        let _focusIdx = -1;
        for (let k = 0; k < 8; k++) {
            if (k === 6) { cells.push({ kind: 'blank', label: '' }); continue; }  /* K7 blocked */
            if (_conductNfx && (k === 2 || k === 3 || k === 4 || k === 5)) {
                cells.push({ kind: 'blank', label: '-' });  /* inert on Conductor */
                continue;
            }
            if (knobAltOn(7) && k === 7) {
                const _md = S.noteFXRandomMode[t] || 0;
                cells.push({ kind: 'enumsq', label: 'Algo', name: 'Random Algo',
                             text: RND_ALG_NAMES_NFX[_md], options: RND_ALG_NAMES_NFX, sel: _md });
                continue;
            }
            const _fc = kitFocusCell(knobs[k], vals[k], 1, k, _focus);
            if (_fc.hi) _focusIdx = cells.length;
            cells.push(_fc.cell);
        }
        drawKitPage(bankHeaderName(S.activeTrack, 1), audioBankCells(1, markKnobAlts(cells, 1)), false, bankPageHints(1), _focusIdx);
        } else if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && bank === 3) {
        /* Drum MIDI DLY: K1-K4 same as melodic, K5=Gate, K6=Clk, K7=Retrg, K8 empty.
         * Drum has no Pfb (no per-lane pitch) and no Rnd (no random pitch fb),
         * so K5/K6 borrow those physical slots for Gate/Clk via the per-track
         * remap in applyBankParam, and K7 hosts delay_retrig directly. */
        const t    = S.activeTrack;
        const vals = S.bankParams[t][3];
        const knobs = BANKS[3].knobs;
        const _focus = autoLaneFocus();
        const _fcs = [0, 1, 2, 3].map(k => kitFocusCell(knobs[k], vals[k], 3, k, _focus));
        const _focusIdx = _fcs.findIndex(f => f.hi);
        const cells = [
            _fcs[0].cell, _fcs[1].cell, _fcs[2].cell, _fcs[3].cell,
            withTouchArc({ kind: 'frac', label: 'Gate', name: 'Gate', text: _offDash(fmtGateMod(vals[4])),
              options: [0,1,2,3,4,5,6,7,8,9,10].map(fmtGateMod).map(_offDash), sel: vals[4] | 0 }),
            { kind: 'arcbip', label: 'ClkFb', name: 'Clock Feedback', text: fmtSign(vals[5]),
              signed: Math.max(-1, Math.min(1, (vals[5] | 0) / 100)) },
            toggleCell('Retrg', 'Retrig', vals[6], fmtBool(1), fmtBool(0)),
            { kind: 'blank', label: '' },
        ];
        drawKitPage(bankHeaderName(S.activeTrack, 3), cells, false, bankPageHints(3), _focusIdx);

        } else {
        /* Bank overview — canvaskit grid (widgets + label strips + touch swap) */
        const knobs = BANKS[bank].knobs;
        const vals  = S.bankParams[S.activeTrack][bank];
        const _isDrum = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM;
        const RND_ALG_NAMES = ['Pure', 'Gaus', 'Walk'];
        const cells = [];
        const _focus = autoLaneFocus();
        let _focusIdx = -1;
        for (let k = 0; k < 8; k++) {
            /* Conduct bank (CLIP bank 0 on a Conductor) K6 = CdLk lock toggle.
             * Melodic/drum CLIP K6 stays the generic stub (unchanged). */
            if (bank === 0 && k === 5 &&
                    S.trackPadMode[S.activeTrack] === PAD_MODE_CONDUCT) {
                const _cdc = S.trackActiveClip[S.activeTrack] | 0;
                const _lk = S.condLock[_cdc] ? 1 : 0;
                /* ⚠ 'Lock'/'Off' is HALF a boolean pair, so this stays the bar
                  * by the rule — the ON state is NAMED, and a pill would throw
                  * the name away. Spell it 'On' and it becomes a pill on its
                  * own; that is the decision, not an oversight. */
                cells.push(toggleCell('CdLk', 'Conduct Lock', _lk, 'Lock', 'Off'));
                continue;
            }
            /* K1 on DELAY (melodic), flipped by touch + click: delay_clock_fb.
             * Drum: K6 already holds clock_fb directly via remap; no flip. */
            const _delayShiftClkF = knobAltOn(0) && !_isDrum && bank === 3 && k === 0;
            const _clipDirAlt    = knobAltOn(k) && !_isDrum && knobs[k].dspKey === 'clip_playback_dir';
            const _rndAltAlgo    = knobAltOn(7) && !_isDrum && (bank === 1 || bank === 3) && k === 7;
            if (_rndAltAlgo) {
                const _md = bank === 3 ? (S.midiDlyRandomMode[S.activeTrack] || 0)
                                       : (S.noteFXRandomMode[S.activeTrack] || 0);
                cells.push({ kind: 'enumsq', label: 'Algo', name: 'Random Algo',
                             text: RND_ALG_NAMES[_md], options: RND_ALG_NAMES, sel: _md });
                continue;
            }
            if (_delayShiftClkF) {
                const _cv = heldKnobVal(bank, k, true, S.delayClockFb[S.activeTrack] | 0) | 0;
                if (_focus && _focus.wire != null && seqAutoTargetForKnob(S.activeTrack, bank, k, true) === _focus.target)
                    _focusIdx = cells.length;
                const _cc = { kind: 'arcbip', label: 'ClkFb', name: 'Clock Feedback',
                              text: fmtSign(_cv), signed: Math.max(-1, Math.min(1, _cv / 127)) };
                markSeqAuto(_cc, bank, k, true, _focus);
                cells.push(_cc);
                continue;
            }
            if (_clipDirAlt) {
                const _rv = S.clipPlaybackAudioReverse[S.activeTrack][effectiveClip(S.activeTrack)] | 0;
                cells.push(toggleCell('Revrs', 'Reverse Style', _rv,
                                      fmtRevStyle(1), fmtRevStyle(0)));
                continue;
            }
            /* A held step: the cell shows what its LANE plays at that step,
             * not where the knob sits; the lane in focus is highlighted. */
            const _isFocus = _focus && _focus.wire != null &&
                             seqAutoTargetForKnob(S.activeTrack, bank, k, false) === _focus.target;
            const cell = kitCellForKnob(knobs[k], heldKnobVal(bank, k, false, vals[k]));
            if (_isFocus) _focusIdx = cells.length;
            if (knobAltOn(k)) {
                if      (knobs[k].dspKey === 'clock_shift')     { cell.label = 'Nudge'; cell.name = 'Nudge'; }
                else if (knobs[k].dspKey === 'clip_resolution') { cell.label = 'Zoom'; cell.name = 'Zoom'; }
            }
            /* The bank knob IS the parameter a macro can point at, so its
             * automation shows HERE too (Josh, 2026-09-03): the circle. */
            markSeqAuto(cell, bank, k, false, _focus);
            cells.push(cell);
        }
        drawKitPage(bankHeaderName(S.activeTrack, bank), audioBankCells(bank, markKnobAlts(cells, bank)), false, bankPageHints(bank), _focusIdx);
        if (bank === BANK_REMIX && S.knobTouched >= 0 && S.rmxCard && isSampledTrack(S.activeTrack)) drawRemixCard(audioBankCells(bank, cells));
        if (bank === 0 && S.knobTouched >= 0 && auClipWaveKnob(S.activeTrack, S.knobTouched))
            drawClipWaveCard(S.activeTrack, auClipOf(S.activeTrack), audioBankCells(bank, cells)[S.knobTouched]);
        }

    } else if (S.songView) {
        /* Song mode at rest: the whole song (a knob touch still shows the
         * track's bank above) */
        hudScreen('song.overview');
        drawSongScreen();
    } else if (isSampledTrack(S.activeTrack)) {
        hudScreen('track.audio-overview');
        drawAudioTrackRest(S.activeTrack);
    } else if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
        /* Drum Track View — idle state */
        const t         = S.activeTrack;
        const lane      = S.activeDrumLane[t];
        const pg        = S.drumLanePage[t];
        const note      = S.drumLaneNote[t][lane];
        const oct       = Math.floor(note / 12) - 2;
        const name      = NOTE_KEYS[note % 12];
        const bankGroup = pg === 0 ? 'Bank:A' : 'Bank:B';
        /* ⚠ The name comes from bankDisplayName now — these aliases used to be
         * written out here, where only this screen could see them. The BLINK
         * stays local: it is this header's animation, not part of the name. */
        const _bnStatic = bankHeaderName(t, S.activeBank);
        const bankName  = _bnStatic;   /* ALL LANES blinks its icon, not its name */
        hudScreen('track.drum-overview');
        (S.activeBank === 5 ? drawBankHeadingInverted : drawBankHeading)(bankName, false, true);
        /* info row at y=9, in the STOCK face (2026-09-05) — 2px clear of the header */
        ovwPrint(4, 9, bankGroup + '  Pad:' + name + oct + ' (' + note + ')', 1);
        kitHudTap('Info', { left: bankGroup.replace(':', ' ') + ' · Pad ' + name + oct + ' (' + note + ')',
                            tag: (S.drumLaneSolo[t] & (1 << lane)) ? 'SOLOED' : (S.drumLaneMute[t] & (1 << lane)) ? 'MUTED' : '' });
        /* The lane's mute/solo tag sits LEFT on the second info row: the
         * right end of that row is the velocity input (drawRow2Labels), and
         * a right-aligned tag drew straight over it. The left end has been
         * free since the metronome label left the row. */
        const laneBit = 1 << lane;
        if (S.drumLaneSolo[t] & laneBit) {
            ovwPrint(4, 17, 'SOLOED', 1);
        } else if (S.drumLaneMute[t] & laneBit) {
            if (Math.floor(S.clockMs / 440) % 2 === 0)
                ovwPrint(4, 17, 'MUTED', 1);
        }
        drawInfoRow2();
        drawOverviewTracks(overviewHints());
        drawDrumPositionBar(t);
    } else {
        /* State 4: normal Track View */
        const recTag  = (S.recordArmed && !S.recordCountingIn && S.recordArmedTrack === S.activeTrack)
            ? ' REC' : '';
        const keyScl  = keyRootName(S.padKey, S.padScale) + ' ' + (SCALE_DISPLAY[S.padScale] || '?');
        const keySclW = ovwWidth(keyScl);
        hudScreen('track.overview');
        (S.activeBank === 5 ? drawBankHeadingInverted : drawBankHeading)(bankHeaderName(S.activeTrack, S.activeBank) + recTag, false, true);
        /* info row at y=9 in the small header face (Josh, 2026-09-05) — 2px
         * clear of the header; the glyphs end at y=13 and the scale rule is 15.
         * Josh, 2026-09-23: key/scale on the LEFT, the held note/chord on the
         * RIGHT; the octave and Arp labels are gone from this row. */
        ovwPrint(4, 9, keyScl, 1);
        if (S.scaleAware) fill_rect(4, 15, keySclW, 1, 1);
        /* Held notes / chord, in brackets, right-aligned; only while something
         * is held. */
        const _heldPs = heldInputNotes(S.activeTrack), _flats = keyUsesFlats(S.padKey, S.padScale);
        /* On the Chord layout a held slot reads "vi · AMIN7" (its numeral). */
        const _held = chordIndicator(S.activeTrack, _heldPs.length > 0) || chordLabel(_heldPs, _flats);
        const _heldL = 4 + keySclW + 6, _heldR = 128 - 4;
        /* Printed as spelled: names are capitals already, and a Chord-layout
         * numeral keeps its case ("vi" minor, "IV" major) — the face carries
         * lowercase i and v for exactly this. */
        const _heldTxt = _held ? '[' + fitHeldLabel(_held, _heldR - _heldL - fontWidth4x5('[]') - 1, fontWidth4x5, noteNames(_heldPs, _flats)) + ']' : '';
        if (_heldTxt) fontPrint4x5(_heldR - fontWidth4x5(_heldTxt), 9, _heldTxt, 1);
        kitHudTap('Info', { left: keyScl, underline: !!S.scaleAware, held: _held || '' });
        drawInfoRow2();
        drawOverviewTracks(overviewHints());
        drawPositionBar(S.activeTrack);
    }
}

function drawDrumPositionBar(t, barY) {
    const lsBase = S.drumLaneLoopStart[t] | 0;
    const len    = S.drumLaneLength[t];
    const cs     = S.drumCurrentStep[t];
    /* Extent markers from the active lane's step mirror. */
    const lane  = S.activeDrumLane[t];
    const steps = S.drumLaneSteps[t][lane];
    let hasLeft = false, hasRight = false;
    for (let s = 0; s < lsBase; s++) if (steps[s] !== '0') { hasLeft = true; break; }
    for (let s = lsBase + len; s < 256; s++) if (steps[s] !== '0') { hasRight = true; break; }
    drawPositionBarGeom({ lsBase, len, viewPage: S.drumStepPage[t] - (lsBase >> 4),
                          playStep: (S.playing && S.trackClipPlaying[t]) ? cs : -1,
                          hasLeft, hasRight, barY });
}

/* ⭑ THE TRACK'S PAGE BAR, for a screen other than the overview that shows it
 * (Josh, 2026-10-24: the module editor's footer while the transport runs —
 * mockup B). The overview's own drawing, at the caller's row. */
export function drawTrackPageBar(t, barY) {
    if (S.trackPadMode[t] === PAD_MODE_DRUM) drawDrumPositionBar(t, barY);
    else drawPositionBar(t, barY);
}

/* Everything drawTrackPageBar reads that changes while it is up — so a screen
 * that is not redrawn every tick (the module editor) redraws exactly when the
 * bar would look different. The extent ticks are left out: they move only on
 * an edit, which redraws anyway. */
export function trackPageBarSig(t) {
    const drum = S.trackPadMode[t] === PAD_MODE_DRUM;
    const ac = effectiveClip(t);
    const ls = drum ? S.drumLaneLoopStart[t] : S.clipLoopStart[t][ac];
    const len = drum ? S.drumLaneLength[t] : S.clipLength[t][ac];
    const view = drum ? S.drumStepPage[t] : S.trackCurrentPage[t];
    const cs = (S.playing && S.trackClipPlaying[t]) ? (drum ? S.drumCurrentStep[t] : S.trackCurrentStep[t]) : -1;
    return (drum ? 'd' : 'm') + ls + ',' + len + ',' + view + ',' + cs;
}
