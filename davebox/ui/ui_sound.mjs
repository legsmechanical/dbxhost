/* ui_sound.mjs — SOUND MODE: edit a track's instrument and effects in place.
 *
 * Spec: docs/reference/SOUND_MODE.md. Pipeline: docs/reference/MODULE_HOSTING.md.
 *
 *   block picker  -> the track's chain: MIDI FX / SYNTH / FX1..FX4
 *   editor        -> canvaskit bank pages built from the module's own metadata
 *   browser       -> pick a module for a block (an EMPTY block is how an
 *                    effect gets added at all)
 *
 * Deliberately self-contained: it takes the track's slot as an argument rather
 * than importing davebox state, so it stays testable off-device and so the
 * standalone port has one less coupling to unpick. The only engine access is
 * through ui_engine.mjs — that rule is the whole reason the port is cheap.
 *
 * TIMING — the constraint that bites. shadow_get/set_param are synchronous SHM
 * round-trips. The lab rig calls them straight from its MIDI handler because it
 * has no timing obligations; davebox is a SEQUENCER and must not. Every write
 * is queued and drained in tick(), and polling is budgeted. Getting this wrong
 * shows up as sequencer jitter, not as a broken editor.
 */

import * as os from 'os';
import {
    COMPONENTS, PRESET_ROOT, engineGet, engineSet, engineListModules, engineDescribe,
    engineClaimsEditCcs, SLOT_FX_BLOCKS, HAS_SEND_FX,
    engineLoadModule, engineLoadedModule, engineGetState, engineSetState,
    engineListUserPresets, engineReadUserPreset,
    engineGetSlotParam, engineSetSlotParam, engineSaveState,
    engineGetChainParam, engineGetChainParams, engineSetChainParam, engineModuleAbbrev, engineModuleDisplayName, engineModuleCaps,
    engineLoadCardScript, engineCanvasOverlayShared, engineCanvasPageDrawer, engineCanvasPageHook,
    engineCanvasNewVisit, engineCanvasForget,
    SLOT_LEVEL_KEY, SLOT_LEVEL_STEP, SLOT_LEVEL_MAX,
    slotIndex, moveBusForChannel, moveBusComp, moveBusPrefix,
    faderStep, faderWire, faderFormatDb, faderGainToTravel, SHIFT_VOL_THROW, trackLevelCardText,
    PAGE_KNOB, pageFloatStep, pageIntStep, pageIntDetents, engineModuleHelp,
    engineHostsOwnUi, engineChainUiPath, engineCanvasScriptPath } from './ui_engine.mjs';
/* MODULE buses — a splittable module's voice groups. ⚠ NOT davebox's `S.bus`,
 * which is a MIXER POSITION; ui_modbus.mjs's header says why the source keeps
 * them apart even though the screens never collide. */
import * as ModBus from './ui_modbus.mjs';
/* davebox's GLOBAL state. Sound mode keeps its own `S`, so this is imported
 * under a different name deliberately — the two are easy to confuse, and
 * confusing them is exactly what broke the bypass gesture. Used only for the
 * Back long-press, which davebox owns module-wide. */
import { armBankDisplay, standDownBankDisplay, bankDisplayStamp, restoreBankDisplay,
         noteUndoUnit, markJsUndo, markJsUndoPatch, S as GS } from './ui_state.mjs';
import { nowMs } from './ui_clock.mjs';
/* ⚠ Deliberate import cycle with ui_render (it imports soundRender from here);
 * safe because both sides only call the binding inside function bodies, never
 * at module-init time — the same contract the ui_record ↔ ui_dsp_bridge cycle
 * documents. bankCardVisible is the ONE owner of card visibility. */
import { bankCardShown, hudRestPass, sessMixerShown, bankHeaderRight, drawTrackPageBar, trackPageBarSig, trackInstrName } from './ui_render.mjs';
/* Destination read/write and the option list. ui_dsp_bridge does not import
 * this file, so there is no cycle; ui_constants is a leaf. */
import { instrValueFor, applyInstrChoice } from './ui_dsp_bridge.mjs';
import { instrOptions, instrPickerRows, moveInstrOwner, fmtInstr, INSTR_SCHWUNG, INSTR_NONE, INSTR_MIDI_CH, INSTR_CONDUCT, INSTR_ROW_LABEL, NUM_CLIPS, fmtVelOverride, BANK_SOUND, BANK_MACROS, BANK_AUTOMATION, BANK_CONFIG, isSoundBank, BANKS, fmtPlayDir, fmtSign,
         BANK_MACRO_ALLOW, BANK_SHORT, seqAutoKeyFor, SEQ_AUTO_TARGETS, AU_AUTO_BANK, AU_SLICES_BANK, auAutoBank,
         midiTargetIsMidi, midiTargetCC, midiTargetName, midiTargetShort, midiTargetMax, midiTargetDefault, midiTargetTo14, PB_CENTRE,
         PAD_MODE_CONDUCT as PMC, PAD_MODE_DRUM as PMD, PAD_MODE_AUDIO as PMA, PAD_MODE_SLICER as PMS, padSampled, INSTR_AUDIO, INSTR_SLICER, TRACK_PAD_BASE, NUM_TRACKS, MACRO_LEGS_MAX } from './ui_constants.mjs';
import { openWave } from './ui_audio_editor.mjs';
import { auAutoMirror, auSlicesAutoMirror, auMacroValue, auMacroWrite, auInfo, AU_SLC } from './ui_audio.mjs';
import { applyTrackConfig, applyBankParam, readBankParams, syncTrackMidiFx, midiFxResyncAfterPatch } from './ui_dsp_bridge.mjs';
import { registerRingCells, registerSessionRingCells } from './ui_knob_leds.mjs';
import { moduleParallelDefault, setModuleParallelDefault, reconcileParallelSlot } from './ui_parallel.mjs';
import { computePadNoteMap } from './ui_drummodel.mjs';
import { forceRedraw, effectiveClip } from './ui_leds.mjs';
import { automationParamEdit, automationNeedsPrev, automationParamTouch, automationStateFor, automationToggleActive,
         automationClearKey, automationEntriesFor, automationFxMoved, automationAddLane,
         automationIsParam, autoShiftHint, heldStepHints, automationTargetLabel, automationGrouped, automationCheckpointClips } from './ui_automation.mjs';
import { fontPrint4x5 } from './ui_fonts_pp.mjs';
import { autoBankRestoreMenu, autoBankOpenLane, autoLaneFocus, autoHeldValue, autoHoldJumpActive, autoLanePinActive } from './ui_automation_bank.mjs';
import { setButtonLED } from '/data/UserData/schwung/shared/input_filter.mjs';
import * as ModuleLists from '/data/UserData/schwung/shared/module_lists.mjs';
import { MoveKnob1, Red, White } from '/data/UserData/schwung/shared/constants.mjs';
import { showActionPopup, showActionPopupFor } from './ui_persistence.mjs';
import { writeSidecar } from './ui_persistence.mjs';
/* SNAPMORPH (18b): the morph leg's engine — snapshot loading, interpolation,
 * the bulk write and the playback applier live there; this file owns the leg's
 * place in the mapping store, the picker and the turn law. */
import { MORPH_KIND, MORPH_LABEL, morphSnapshotSlots, morphPrepare, morphReady, morphApply,
         morphLegValid, morphInvalidate, morphInvalidateBuses } from './ui_snapmorph.mjs';
import { requestTrackModeChange, showMenuInfo } from './ui_dialogs.mjs';
import { requestClipMidiExport } from './ui_midi_export.mjs';
import { freezeTrackRequest } from './ui_audio_convert.mjs';
import {
    openTextEntry, isTextEntryActive, handleTextEntryMidi, drawTextEntry, tickTextEntry, getTextEntryView,
    closeTextEntry,
} from '/data/UserData/schwung/shared/text_entry.mjs';
import {
    buildFilepathBrowserState, refreshFilepathBrowser,
    moveFilepathBrowserSelection, activateFilepathBrowserItem,
    /* The browser's BEHAVIOUR, which used to live only in the host's own screen
     * — so dAVEBOx, which draws its own, silently had none of it. */
    initFilepathPreview, armFilepathPreview, tickFilepathPreview,
    syncFilepathPreviewToSelection, commitFilepathSelection, finishFilepathPreview,
} from '/data/UserData/schwung/shared/filepath_browser.mjs';
import { discover, deriveSections, activeSection, filterVizFor,
    menuRows, menuCell, levelCommits, childSpec, modeRows, livePressSpec,
    inferGuessedMeta, moduleIdOf, buildBrowseList, makeCell, shortLabel,
    authoritativeMeta } from './ui_discover.mjs';
import { parseValue, stepValue, commitString, clampValue, renderCellsForBank,
    formatValue, toRenderCell } from './ui_cells.mjs';
import {
    drawKitBankPage, drawKitHeader, drawKitBankHeader, drawKitHeaderParamPages,
    drawKitSectionPicker, drawKitList, drawKitListOverlay, drawKitHintRow, MV_FOOTER_Y,
    kitUseLayout,
    drawKitStackedList, drawKitBackdropDim, drawKitCrumbs, kitStackBox, drawBrackets,
    MV_BAR_Y,
    hdrPrint, mvPrint, mvWidth, shapeSample, plotLine, hudCard, drawLevelCard, MV_ROW1_Y, kitHudTap } from './ui_movy.mjs';
import { bankCyclePos, bankCycleForMode } from './ui_pure.mjs';
/* ⭐⭐ THE MODULE EDITOR IS THE HOST'S, AND NOW LITERALLY THE SAME FILE.
 *
 * `createParamPagesBinding` is the editor the shadow UI runs; davebox creates
 * its OWN instance over its own host context. Not a copy, not a port, not a
 * resemblance — one file in shared/, two instances, so an improvement to the
 * editor reaches the host and davebox in a single commit.
 *
 * ⭑ It took a host change to get here, and that is the point rather than a
 * compromise: dbxhost is davebox's own host (workspace CLAUDE.md — "there is no
 * conceptual separation between what davebox needs and what the host can
 * provide. What we need the host to do, we change"). The editor was a singleton
 * in shadow/, reachable by no module, so davebox first carried a frozen COPY
 * defended by a stamp, a hand-edit detector and a skew check — machinery whose
 * whole job was to simulate being the same file. Making the host's binding a
 * factory in shared/ deleted all of it.
 *
 * davebox's half of the seam is ui/pp_ctx.mjs, and nothing else. */
import { createParamPagesBinding }
    from '/data/UserData/schwung/shared/param_pages/binding_movy.mjs';
import { ctx as ppCtx, installPpCtx } from './pp_ctx.mjs';
/* The fullscreen sample-marker editor. Its arithmetic is shared with the host
 * (`shared/param_pages/wav_position.mjs`); this is davebox's screen for it. */
import {
    wavEditOpen, wavEditClose, wavEditActive, wavEditTick, renderWavEdit,
    wavEditOnKnob, wavEditOnKnobTouch, wavEditOnJog, wavForgetComponent,
    wavEditFileKey, wavEditCrumb,
} from './ui_wav.mjs';
/* The fullscreen MODULE CANVAS. A `type: "canvas"` param names its own script
 * and draws the whole screen; this is davebox's place to land when one is
 * dived into, which it never had. */
import {
    canvasEditOpen, canvasEditClose, canvasEditActive, canvasEditTick,
    renderCanvasEdit, canvasEditOnMidi, canvasEditBack, canvasEditCrumb,
    canvasEditWantsPads, canvasEditAnimates, canvasEditTakeClose, isCanvasParam,
    canvasEditOnExternalMidi,
} from './ui_canvas.mjs';
/* A module's own CHAIN SCREEN, opened where stock opens it: a component with
 * no ui_hierarchy whose module ships ui_chain.js. */
import {
    chainUiOpen, chainUiClose, chainUiActive, chainUiTick, chainUiMidi, chainUiBack,
    chainUiHoldsPads, chainUiTakeSwap, chainUiDead, chainUiError,
    chainUiTakeAction, chainUiRestorePage, chainUiPresetsChanged,
} from './ui_chain_host.mjs';
import { isWavPosition, wavSiblingKey }
    from '/data/UserData/schwung/shared/param_pages/wav_position.mjs';
/* The generic rule "do not open an editor on a component that reported a load
 * failure, and say why". The host has always checked it; davebox never did, so
 * a generator that failed to load gave you an editor for a module that is not
 * running, silently. The rule is shared; the warning below is ours. */
import { readComponentError }
    from '/data/UserData/schwung/shared/component_error.mjs';
import { evaluateVisibility, normalizeVisibilityConditionKey }
    from '/data/UserData/schwung/shared/param_pages/visibility.mjs';
/* The preset record's dirty test — SHARED with the host's editor (upstream
 * grew this module for exactly this bookkeeping), so the `*` means the same
 * thing on both. hashState makes a record persistable where the old full-blob
 * copy was not; isModified carries the rule that an unknown read is NOT a `*`. */
import { hashState, isModified, cursorForPreset }
    from '/data/UserData/schwung/shared/param_pages/current_preset.mjs';

/* ⚠ Created at module load, and it reads NOTHING from ppCtx yet — the binding
 * only ever touches ctx inside function bodies, which is what lets davebox fill
 * it below without an import cycle. Same rule the shadow UI relies on. */
const PP = createParamPagesBinding(ppCtx);
const { enterParamPages, exitParamPages, tickParamPages, drawParamPages,
        handleParamPagesMidi, paramPagesActive, paramPagesChildIndex,
        clearParamPagesTouch, currentParamPage,
        paramPagesPickerOpen, paramPagesMenuEntered,
        paramPagesRefreshTrailing, paramPagesFullKeyAt, paramPagesRepaintKnobs,
        paramPagesCachedValue, paramPagesLevelNameOf, paramPagesOverlayShown,
        paramPagesPageLabel, paramPagesSetDecorations, paramPagesDecorations,
        paramPagesDescribe } = PP;
/* The module editor's page as data, for the Screen view (hud/contrib/params.mjs). */
export function soundParamPageModel() { return paramPagesDescribe({ title: PP.headerTitle() }); }
/* Each knob slot's automation mark in this clip — 'auto', 'auto-off' (a muted
 * lane) or null — as the OLED's circle reads it (isModulated below). The page
 * model reports only a yes/no, which lost the muted state on the Screen view. */
export function soundParamAutoMarks() {
    const t = S.track, c = effectiveClip(t), out = [];
    for (let k = 0; k < 8; k++) {
        const fk = paramPagesFullKeyAt(k);
        const st = fk ? automationStateFor(t, c, S.slot + ':' + fk) : null;
        out.push(st ? (st.active ? 'auto' : 'auto-off') : null);
    }
    return out;
}
/* The module whose editor that is — the Screen view fetches its canvas.js to
 * draw the module's own widgets at full size. */
export function soundEditorModuleId() { return S.moduleId || ''; }
import { drawDialogYesNoRow } from '/data/UserData/schwung/shared/menu_layout.mjs';
import { hudScreen } from './hud/hud_frame.mjs';
import { STRIP_SPECS, STRIP_KEYS, stripStep, stripCell, stripParseWire, isStripEqKey } from './ui_strip.mjs';
import { drawStripEqCard } from './ui_strip_render.mjs';
/* ⚠⚠ THE CANONICAL SPECIFIER, AND IT IS LOAD-BEARING. The registry is the
 * one the grid reads only because both names normalise to the same module:
 * the binding reaches it from inside this same
 * `/data/UserData/schwung/shared/param_pages/` directory (page_controller.mjs
 * and viz.mjs import `./widget_registry.mjs`), and QuickJS keys a module by
 * its normalised name. Any other spelling — a
 * relative path, a copied file, an inlined bundle — is a SECOND registry that
 * the grid never consults, and every custom cell draws a plain dial with
 * nothing logged. tests/test_custom_widgets_bundle.sh pins it in the bundle. */
import { registerOverlayWidgets, clearWidgets, setWidgetLogger }
    from '/data/UserData/schwung/shared/param_pages/widget_registry.mjs';

/* Chain blocks in signal order, across the audio-FX blocks the host routes.
 *
 * ⚠ SLOT_FX_BLOCKS mirrors the host's own constant — do not write a literal here.
 * `fx1:`..`fx4:` are routed param NAMESPACES, so a count that overshoots what the
 * host routes does not fail: the extra rows render, every read comes back empty
 * and every write vanishes. Silent misbehaviour, invisible to any typeof check,
 * because the divergence is a key prefix rather than a binding. */
export const BLOCKS = [
    { comp: 'midi_fx1', label: 'MIDI FX' },
    /* `Generator` — the module's own vocabulary (component_type:
     * sound_generator). `Sound` was doing double duty for the whole screen and
     * for this one row on it, and `Instrument` is taken: a track's INSTRUMENT is
     * its destination (TRACK_OWNS_ITS_INSTRUMENT.md), which is the `Track to`
     * row. */
    { comp: 'synth',    label: 'Generator' },
    ...Array.from({ length: SLOT_FX_BLOCKS }, (_, i) => ({
        comp: `fx${i + 1}`, label: `FX ${i + 1}`,
    })),
];

/* ---- global FX buses ----
 *
 * Master FX and the two Send FX chains are the same shape as a slot's audio-FX
 * blocks — four components, each with params, a hierarchy and presets — but
 * they belong to the whole set rather than a track, and they live at slot 0.
 *
 * Addressing comes straight from the host's FX_BUS table (`shadow_ui.js`):
 * `master_fx:fxN:` and `send_fx:{a,b}:fxN:`. davebox's engine layer already
 * copes, because `moduleReadKey` special-cases colon-namespaced components —
 * groundwork the lab rig laid before there was anywhere to use it.
 *
 * ⚠ ONE real difference: a bus component's `:module` key takes a **DSP path**,
 * not a module id. Loading by id silently does nothing there. */
/* ⚠ MASTER HAS NO LEVEL PARAM. `master_fx:volume` appears in the host's own
 * FX_BUS table but nothing implements it — `master_fx:` keys are parsed for
 * `fxN:` only, and a bare `volume` hits the "unrecognized, leave it" branch in
 * shadow_chain_mgmt.c. The host's own Master FX volume row therefore reads a key
 * nothing answers (so it always shows 100%) and writes into the void. Not worth
 * adding: the device already has a master output level (Josh, 07-29).
 *
 * The SEND return levels are real — `shadow_send_return_level[2]`, set + get,
 * persisted as `send_return_level`. Range matches the host's own row: 0..1. */
/* Master FX is upstream; the two SEND buses are fork-only — `send_fx:` exists in
 * no other build. Listed unconditionally because this host routes them; if that
 * ever stops being true they become browsable rows backed by nothing, which is
 * why HAS_SEND_FX declares the routing in one place rather than being assumed
 * at each use site. */
const BUS_LEVEL_STEP = 0.05;
/* A bus's own level rows, in the same shape a slot setting uses. Every bus
 * declares its own list because they genuinely differ: master has none, a send
 * has one 0..1 return, a Move bus has a strip (volume + both sends). */
const RETURN_LEVEL = (comp) => [
    { comp: comp, key: 'return_level', label: 'Return', min: 0, max: 1, step: BUS_LEVEL_STEP },
];
const FX_BUSES = [
    { id: 'master', kind: 'global', title: 'MASTER FX', prefix: 'master_fx:' },
    ...(HAS_SEND_FX ? [
        { id: 'sendA',  kind: 'global', title: 'SEND FX A', prefix: 'send_fx:a:',
          levels: RETURN_LEVEL('send_fx:a') },
        { id: 'sendB',  kind: 'global', title: 'SEND FX B', prefix: 'send_fx:b:',
          levels: RETURN_LEVEL('send_fx:b') },
    ] : []),
];
const BUS_BLOCKS = [1, 2, 3, 4];      /* fx1..fx4 on every bus */

/* ---- Move instrument buses (P8a 1b) ----
 *
 * A track routed to Move plays one of Move's own instruments, and that
 * instrument's audio comes back through the matching Move FX bus — so the track
 * HAS a sound to edit, it just isn't a Schwung chain. Same shape as the session
 * buses above (four inserts addressed by a key prefix, loaded by DSP PATH), so
 * it rides the same machinery; the differences are all in what a Move bus does
 * NOT have. There is no MIDI FX and no transpose — those are chain concepts —
 * and the "synth" is Move's own editor, reached through co-run.
 *
 * ⚠ Which bus, and how its keys are spelled, is `moveBusForChannel` /
 * `moveBusComp` in ui_engine.mjs — one home, because session view addresses the
 * same strip for the same track's level knob. The two traps live there: the bus
 * is the track's CHANNEL (not its index), and `move_fx:` keys are 1-BASED and
 * ignore the slot argument.
 *
 * The strip levels are real host state (`shadow_move_fx_strip[]`): volume is a
 * 0..4 gain like a slot's, the sends are 0..1, and Muted/Soloed are the bus's
 * own — a bus follows ITS mute, never the chain slot at the same index, but it
 * shares the solo group with them, because a solo that left the other family
 * sounding would not be a solo. Toggle rows flip on jog-click rather than
 * opening the level editor a 0/1 value has no use for. */
/* Short by necessity — the header is 128px wide and the long form did not fit.
 * The track header is used on screen (see renderBlocks); this remains the bus's
 * own name for any list that shows one. */
const MOVE_BUS_TITLE = (bus) => 'MOVE ' + bus;
function moveBusFor(track) {
    const bus = moveBusForChannel(GS.trackChannel[track]);
    const cmp = moveBusComp(bus);
    return {
        id: 'move' + bus, kind: 'move', bus: bus, track: track,
        title: MOVE_BUS_TITLE(bus), prefix: moveBusPrefix(bus),
        levels: [
            { comp: cmp, key: 'volume', label: 'Volume',
              min: 0, max: SLOT_LEVEL_MAX, step: BUS_LEVEL_STEP, fmt: VOL_FMT, fader: true },
            { comp: cmp, key: 'pan', label: 'Pan',
              min: 0, max: 1, step: BUS_LEVEL_STEP, fmt: PAN_FMT },
            { comp: cmp, key: 'send_a', label: 'Send A',
              min: 0, max: 1, step: BUS_LEVEL_STEP },
            { comp: cmp, key: 'send_b', label: 'Send B',
              min: 0, max: 1, step: BUS_LEVEL_STEP },
            { comp: cmp, key: 'muted', label: 'Mute',
              min: 0, max: 1, step: 1, toggle: true },
            { comp: cmp, key: 'soloed', label: 'Solo',
              min: 0, max: 1, step: 1, toggle: true },
        ],
    };
}

const VIEW_BLOCKS = 0, VIEW_EDIT = 1, VIEW_BROWSE = 2,
      VIEW_PRESET_SRC = 3, VIEW_PRESET_LIST = 4, VIEW_PRESET_BAKED = 5,
      VIEW_MENU = 6, VIEW_FILE = 7, VIEW_SLOTCFG = 8, VIEW_BUSES = 9,
      VIEW_PATCHES = 10,
      /* MODULE BUSES (#453 piece 1): the list of a splittable module's voice
       * groups. Only reachable when the loaded module DECLARES voices — the
       * door's tri-state lives in ui_modbus.mjs. Numbered clear of the block
       * above so inserting a view there cannot silently renumber it. */
      VIEW_MODBUS = 30,
      /* One bus's actions (voices / inserts / sends / rename / delete), and its
       * voice multi-select. Only a BUS row has a menu — the New row creates and
       * a list must never carry a row that answers a click by doing nothing. */
      VIEW_MODBUS_GROUP = 31, VIEW_MODBUS_VOICES = 32,
      VIEW_MODBUS_CHAIN = 33,   /* a bus's insert positions, as block rows */
      /* A module's own help (upstream #372), opened from the Module page. */
      VIEW_HELP = 34,
      /* P7: the knob and LFO editors, absorbed from the host (they were
       * overlay services in P5). Sub-screens of slot settings. */
      VIEW_KNOBS = 11, VIEW_KNOB_TARGET = 12, VIEW_KNOB_PARAM = 13,
      VIEW_LFO = 14, VIEW_LFO_TARGET = 15, VIEW_LFO_PARAM = 16,
      /* One picker serving every enum row in sound mode — see openEnumPicker. */
      VIEW_ENUM = 17,
      /* ⭑ The SOUND + CONFIG BANK's own screen (Josh, 2026-08-28). The bank is
       * a DOOR now, not the menu: landing on it offers to open the menu rather
       * than opening it. But the bank still OWNS THE KNOBS — K1-K8 drive the
       * slot's assignments here exactly as they did when the bank was the
       * screen — so sound mode is fully ACTIVE on this view, and the knob HUD
       * draws over it. Two states, not one: active-as-bank, and open-as-menu. */
      VIEW_PROMPT = 18,
      /* ⭑ The MACROS BANK's page (spec §2, Josh 2026-09-02): sound mode's
       * SECOND bank identity. Eight assignable parameters, each an ordinary
       * automatable one — see the MACROS section below. Sound mode is fully
       * active here as on the prompt; the jog walks banks, the click opens
       * the assign list, and the knobs are the macros. */
      VIEW_MACROS = 19,
      /* ⭑ ONE KNOB'S LEGS (2026-09-05, macro mappings). A macro slot is a
       * MAPPING now, so the K-list needs somewhere to show what a knob
       * actually drives — each leg, its range, and `+ Add target`. Josh's
       * own 09-04 door language decides when it opens: a knob with a choice
       * already made is ENTERED by a click, an empty one goes straight to
       * choosing, exactly as the Instrument row does. */
      VIEW_KNOBLEGS = 20,
      /* ⭑ NO INSTRUMENT EDITOR (Josh, 2026-09-05, item 20): a track switch made
       * from a Schwung instrument EDITOR landed on a track that has none — a
       * Move-routed, MIDI or NONE track. Not a popup: a screen that holds
       * until Back (→ that track's sound menu) or the next switch, so a
       * Shift+jog walk through such tracks reads as "no editor here, keep
       * going" instead of dumping you into a menu you did not ask for. */
      VIEW_NOEDITOR = 21,
      /* ⭑ The fullscreen SAMPLE MARKER editor (2026-09-06). A real view rather
       * than a mode flag over the list: the host derives "am I in the wave
       * editor" from three separate facts, and each of its ~12 input handlers
       * then re-tests the selected row's type — miss one and a handler fires
       * "sometimes". davebox gets a view id and one branch per handler.
       * ⚠ 22, because 19 is VIEW_MACROS. These ids are declared across several
       * lines in READING order, not numeric order, so "the next number" is not
       * the one under the cursor — a first cut of this took 19 and would have
       * made two unrelated screens the same screen. */
      VIEW_WAV = 22,
      /* ⭑ The fullscreen MODULE CANVAS (2026-09-17). Its own view for the same
       * reason VIEW_WAV has one: the host derives "am I in a canvas" from
       * several separate facts and each input handler re-tests them, so a miss
       * makes a handler fire "sometimes". davebox gets a view id and one branch
       * per handler.
       * ⚠ 23 because 22 is VIEW_WAV. These ids are declared in READING order,
       * not numeric order, so "the next number" is not the one under the
       * cursor. */
      VIEW_CANVAS = 23,
      /* A module's own CHAIN SCREEN (ui_chain_host.mjs). ⚠ 35: the next free
       * id (34 is VIEW_HELP). */
      VIEW_CHAIN = 35,
      /* THE GLOBAL MACROS' first list (2026-11-22): which track or bus a leg
       * lives on — `T1 <instrument>` … `T8`, then the session buses. The
       * picker is three lists deep there: scope → target → param. ⚠ 36: the
       * next free id. */
      VIEW_GMAC_SCOPE = 36,
      /* ⭑ THE CONFIG BANK's card (Josh, 2026-09-26): the TRACK CONFIG list at
       * rest, inside the door's corner brackets; a click makes it live
       * (VIEW_BLOCKS). A card like VIEW_PROMPT / VIEW_MACROS. ⚠ 24: the next
       * free id — 30-34 and 40 are taken further down. */
      VIEW_CFGCARD = 24;

/* Chain-patch file ops (save_patch / delete_patch) are DSP-side and async —
 * the file appears/vanishes a beat after the request. Re-read the list this
 * long after a mutation so it shows the store's truth, not the optimistic
 * edit. Milliseconds on the one clock — a tick count here shrank to ~90 ms
 * when the tick sped up (the 09-02 timing class). */
const PATCH_RELIST_MS = 320;

/* ---- slot settings ----
 *
 * The SLOT's own params, as opposed to any module in it: where the track's
 * audio goes and how its MIDI is routed. They were reachable only by leaving
 * davebox for the host's chain editor, which is a long way to go for a send.
 *
 * Mirrors the host's CHAIN_SETTINGS_ITEMS — same keys, same ranges, so the two
 * screens can't disagree. Knob and LFO assignment are `sub` rows: davebox's
 * OWN editors (absorbed in P7 — they were host overlay services in P5),
 * reading and writing the same chain-host slot params the host's editors did
 * (knob_N_target/param via knob_N_set/clear; lfoN:* keys).
 *
 * `fmt` exists because a raw number is a lie for most of these: a transpose of
 * 0 is "0 st", a mute is Yes/No. */
const PCT_FMT = (v) => Math.round(v * 100) + '%';
/* Levels read as a GAIN, not a percentage — one notation for the quantity
 * wherever it appears (this row, the Move bus strip, the knob read-out), so the
 * same value never wears two labels now that they are all the same key. `x`
 * because a level goes above unity: "200%" invites reading a fader position,
 * "2.00x" says what it does. Sends keep PCT_FMT — they are 0..1 proportions,
 * where a percentage is exactly right. */
const GAIN_FMT = (v) => (v || 0).toFixed(2) + 'x';
/* VOLUME prints dB and moves on the fader law everywhere it appears — the same
 * law as the session strip (see THE FADER LAW in ui_engine.mjs). ⓘ Module Level
 * (`synth_volume`) is ALSO a 0..2 gain but is deliberately left on GAIN_FMT: it
 * is a macro-only target, off the page, and it was not asked for. */
const VOL_FMT = (v) => faderFormatDb(v || 0);
/* How a LEVEL is written. ⚠ VOLUME goes out at faderWire's five decimals, not
 * three — three decimals of gain wrote 20% of a fader's throw more than 0.05 dB
 * off (see faderWire). Keyed on a key segment that is EXACTLY `volume`, which
 * catches `volume`, `slot:volume` and `move_fx:N:volume` and by construction
 * excludes `synth_volume` (Module Level). Everything else keeps its three. */
const IS_VOL_KEY = /(^|:)volume$/;
const lvWire = (key, v) => IS_VOL_KEY.test(String(key || '')) ? faderWire(v) : (v || 0).toFixed(3);
const PAN_FMT = (v) => {
    const pct = Math.round((v - 0.5) * 200);
    if (pct === 0) return 'C';
    return pct < 0 ? Math.abs(pct) + 'L' : pct + 'R';
};
const ONOFF   = (v) => (v ? 'Yes' : 'No');

/* ---- a mixer position's LEVEL rows ----
 *
 * A chain slot and a Move FX bus are alternative occupants of ONE mixer
 * position, so they carry the same five controls and are shown the same way:
 * inline on the track's top level, not behind a settings door. A Move bus
 * already read that way; this is the chain slot catching up, and it is why both
 * flavours can now render from one row kind.
 *
 * The only difference is the backing store, which the `slot` flag selects: a bus
 * addresses `move_fx:N:<key>` through a component, a chain slot addresses
 * `slot:<key>` directly. Everything else — order, labels, ranges, formatting —
 * is shared, so the two cannot drift.
 *
 * ⚠ Volume is bound by SLOT_LEVEL_MAX, not the host's 4x wire clamp: one key
 * must not offer a ceiling here that the knobs would snap away from on the
 * first detent. */
const SLOT_LEVELS = [
    { slot: true, key: 'volume', label: 'Volume',
      min: 0, max: SLOT_LEVEL_MAX, step: 0.05, fmt: VOL_FMT, fader: true },
    { slot: true, key: 'pan', label: 'Pan',
      min: 0, max: 1, step: 0.05, fmt: PAN_FMT },
    { slot: true, key: 'send_a', label: 'Send A',
      min: 0, max: 1, step: 0.05, fmt: PCT_FMT, cap: 'sends' },
    { slot: true, key: 'send_b', label: 'Send B',
      min: 0, max: 1, step: 0.05, fmt: PCT_FMT, cap: 'sends' },
    { slot: true, key: 'muted',  label: 'Mute',
      min: 0, max: 1, step: 1, int: true, toggle: true, fmt: ONOFF },
    { slot: true, key: 'soloed', label: 'Solo',
      min: 0, max: 1, step: 1, int: true, toggle: true, fmt: ONOFF },
];

/* ---- Sound Control: what shapes the sound without being in its signal path ----
 *
 * Knob assignments are DIRECT access, LFOs are modulation; "Sound Control" is
 * the honest superset, and it is why this is not called Modulation. Both are
 * davebox's own editors (absorbed in P7 — they were host overlay services in
 * P5), reading and writing the same chain-host slot params the host's editors
 * did (knob_N_target/param via knob_N_set/clear; lfoN:* keys).
 *
 * Door rows: jog-click opens the editor, Back returns here. No value to read.
 *
 * ⚠ Chain-slot only. A Move FX bus has no knob or LFO assignment, so the door
 * does not appear on a Move track at all.
 *
 * `Volume`/`Send A`/`Send B`/`Muted`/`Soloed` used to sit here, in a screen
 * called SLOT SETTINGS, together with `Transpose`, `Recv Ch`, `Fwd Ch` and
 * `MPE`. The levels moved to the top level (SLOT_LEVELS above); `Transpose`
 * became a TRACK setting reaching every route; the three routing rows went when
 * the track gained ownership of its instrument. What is left is these three
 * doors, which is why the screen is now named for them.
 * ⚠ The host PARAMS behind the removed rows all still exist and still work —
 * davebox simply stopped writing them. */
/* ---- Config: the track's own settings ----
 *
 * What the track IS, as opposed to what it sounds like: how its pads are laid
 * out, what it transposes by, how it treats incoming velocity and pressure.
 * None of it belongs to the chain, and all of it applies whatever the track is
 * routed to — which is why these rows are identical on a Schwung track, a Move
 * track and an EXT one.
 *
 * Rows carry their own get/set because the backing store is davebox's OWN state
 * plus the DSP, reached through applyTrackConfig — not the host's slot params
 * that the level rows use. The settings screen therefore reads a row's value
 * through `get` when it has one and falls back to the slot store when it does
 * not, which is what lets Sound Control and Config share one screen.
 *
 * ⚠ `Mode` (Keys/Drums/Conduct) is NOT here yet. It is the only row whose edit
 * CONVERTS the track, behind a confirm, and that flow still lives in the global
 * menu's jog-click handler. Moving it is its own step.
 *
 * ⚠ Built per open, not once: which rows apply depends on the track's pad mode
 * and route, and both change under this screen. */
export function configRowsForTest(t) { return configRows(t); }
function configRows(t) {
    const melodic = GS.trackPadMode[t] === 0;
    const rows = [];
    /* Mode leads: it decides what the rest of this screen even means (Layout is
     * melodic-only, AftTch is hidden on drums, Transpose on Conduct).
     *
     * ⭐⭐ TWO VALUES, MELODIC AND DRUMS (Josh, 2026-09-19; "Keys" renamed Melodic
     * 2026-10-01). Conductor was the third
     * and does not belong with them: "conductor isn't like the other types. it
     * completely changes how the track behaves ... keys/drum should stay as types
     * bc they only change the sequencer paradigm of the track, not where the
     * sequencer data is sent." Conductor is chosen in the INSTRUMENT/TYPE picker.
     * ⚠ HIDDEN on a Conductor rather than shown holding a value it cannot
     * represent: `get` would answer 2, `opts.indexOf(2)` is -1, and the formatter
     * would read "Drums". Leaving a Conductor is done from the picker.
     *
     * ⚠ COMMIT ON CLICK, not per detent — the only row here whose edit CONVERTS
     * the track. Scrolling past Drums must not fire a conversion, so the value
     * is previewed and applied when the edit closes. The rules (and the
     * confirms) are requestTrackModeChange's; this row only chooses a target. */
    /* ...and on Audio, which has no track type either (Josh, 2026-10-27). */
    if (GS.trackPadMode[t] !== PMC && !padSampled(GS.trackPadMode[t])) {
        rows.push({ key: 'mode', label: 'Mode', commitOnClick: true,
            opts: [0, 1],
            fmt: (v) => (v ? 'Drums' : 'Melodic'),   /* Josh, 2026-10-01: "key track mode should be melodic" */
            get: () => GS.trackPadMode[t] | 0,
            set: (v) => requestTrackModeChange(t, v | 0) });
    }
    /* The pad layout lives on the PADMODE bank (K1 Mode) and Shift + Step 8
     * — the Layout row was removed (Josh, 2026-10-22). */
    /* Conduct emits nothing, so it has nothing to transpose. */
    /* ...nor Audio: its pitches are slices. */
    if (GS.trackPadMode[t] !== PMC && !padSampled(GS.trackPadMode[t])) {
        rows.push({ key: 'transpose', label: 'Transpose',
            min: -24, max: 24, step: 1, int: true,
            fmt: (v) => (v === 0 ? '0 st' : (v > 0 ? '+' : '') + v + ' st'),
            get: () => GS.trackTranspose[t] | 0,
            set: (v) => applyTrackConfig(t, 'transpose', v) });
    }
    /* ...nor velocity: neither has any. */
    if (!padSampled(GS.trackPadMode[t])) {
        rows.push({ key: 'velin', label: 'VelIn',
            min: 0, max: 127, step: 1, int: true, fmt: fmtVelOverride,
            get: () => GS.trackVelOverride[t] | 0,
            set: (v) => applyTrackConfig(t, 'track_vel_override', v) });
    }
    /* Every row here is a property of the NOTE STREAM, the looper included:
     * it is a MIDI looper (seq8_looper.c), so a MIDI-routed track's notes loop
     * out the cable exactly as a Schwung track's loop into its chain. Josh,
     * 2026-09-05: "looper should work with midi tracks" — the first cut hid
     * the row on the belief that it captured the instrument's SOUND. */
    rows.push({ key: 'looper', label: 'Looper',
        opts: [0, 1], fmt: (v) => (v ? 'On' : 'Off'),
        get: () => (GS.trackLooper[t] !== 0 ? 1 : 0),
        set: (v) => applyTrackConfig(t, 'track_looper', v ? 1 : 0) });
    /* MUTE MODE (Josh, 2026-11-19: "option for mute to be midi (current way
     * mute works) or audio (mute the track's audio bus immediately)"). MIDI
     * stops the notes; Audio lets them play on and mutes the track's bus (the
     * DSP's amute_apply), so a tail or a held note is still there on unmute.
     * Only where the track has a bus: not on a MIDI-routed track, not on a
     * Conductor. */
    if (GS.trackPadMode[t] !== PMC && (GS.trackRoute[t] === 0 || GS.trackRoute[t] === 1)) {
        rows.push({ key: 'mutemode', label: 'Mute Mode',
            opts: [0, 1], fmt: (v) => (v ? 'Audio' : 'MIDI'),
            get: () => (GS.trackMuteAudio[t] ? 1 : 0),
            set: (v) => applyTrackConfig(t, 'mute_mode', v ? 1 : 0) });
    }
    /* THE GROOVE, per track (Josh, 2026-10-13: "have them follow global
     * settings by default but allow them to be overridden"). There is one
     * groove; each track follows its amounts until it is given its own. A row
     * reads Global while it follows, and turning it down from there walks
     * 100%..0% — 0% Amount is the track playing straight. Timing, Velocity and
     * Random belong to a loaded groove, so their rows show only for one. */
    const GRV_OPTS = [-1];
    for (let _p = 0; _p <= 100; _p += 5) GRV_OPTS.push(_p);
    const grvRow = (key, label, idx, dspKey) => rows.push({ key, label,
        opts: GRV_OPTS, fmt: (v) => (v < 0 ? 'Global' : v + '%'),
        get: () => { const v = GS.trackGrooveOvr[t][idx]; return v < 0 ? -1 : Math.round(v / 5) * 5; },
        set: (v) => applyTrackConfig(t, dspKey, v) });
    grvRow('grvamt', 'Grv Amt', 0, 'groove_amt');
    if (GS.grooveKind === 3) {
        grvRow('grvtiming', 'Grv Timing', 1, 'groove_timing');
        grvRow('grvvel', 'Grv Velocity', 2, 'groove_velocity');
        grvRow('grvrandom', 'Grv Random', 3, 'groove_random');
    }
    /* Pad pressure: owned by the repeat-velocity system on drum tracks, so the
     * row is hidden there. Move takes poly AT only. */
    if (GS.trackPadMode[t] !== PMD) {
        rows.push({ key: 'afttch', label: 'AftTch',
            opts: GS.trackRoute[t] === 1 ? [0, 1] : [0, 1, 2],
            fmt: (v) => (v === 2 ? 'Chan' : v === 1 ? 'Poly' : 'Off'),
            get: () => GS.trackAtMode[t] | 0,
            set: (v) => { GS.trackAtMode[t] = v | 0; writeSidecar(); } });
    }
    /* Parallel (Josh, ruled 2026-09-05): shown on a Schwung-routed track that
     * holds an instrument. The row reads and writes the DEVICE-WIDE default
     * for THAT MODULE — flipping it here re-pins every slot holding the same
     * module, on every project — because whether a module may render on a
     * pool helper is a property of the module, not of the track. See
     * ui_parallel.mjs; the host side is `slot:parallel`. */
    if (GS.trackRoute[t] === 0) {
        const slot = slotIndex(t);
        const mod = String(engineLoadedModule(slot, 'synth') || '');
        if (mod) {
            rows.push({ key: 'parallel', label: 'Parallel',
                opts: [0, 1], fmt: (v) => (v ? 'On' : 'Off'),
                get: () => moduleParallelDefault(mod),
                set: (v) => { setModuleParallelDefault(mod, v ? 1 : 0); } });
        }
    }
    /* Export to MIDI (Josh, 2026-09-30: a TRACK CONFIG row): the clip on
     * screen, as it plays, to a .mid file (ui_midi_export.mjs). A one-shot
     * `action` row — the click runs it, the jog never edits it. Not on a
     * Conductor: it holds transpositions, not notes. */
    if (GS.trackPadMode[t] !== PMC && !padSampled(GS.trackPadMode[t])) {
        rows.push({ key: 'midi_export', label: 'Export to MIDI',
            action: () => requestClipMidiExport(t),
            get: () => 0, fmt: () => '' });                 /* acts at once: no mark */
    }
    /* Flatten track (named Freeze track until 2026-10-30; Josh: "freeze track lives on track config"):
     * every clip resampled into an Audio clip (ui_audio_convert) — on an
     * Audio track, each clip in place ("audio tracks ought to be able to be
     * frozen ... just like the others"). Not on a Conductor (no sound). */
    if (GS.trackPadMode[t] !== PMC) {
        rows.push({ key: 'freeze', label: 'Flatten track...',  /* asks first (its options) */
            action: () => freezeTrackRequest(t, GS.trackRoute[t] === 0 && !!engineLoadedModule(slotIndex(t), 'synth')),
            get: () => 0, fmt: () => '' });
    }
    return rows;
}

/* ⚠ The `Knobs` row is GONE (spec §2, 2026-09-02): the chain's per-knob
 * assignment layer is the MACROS bank now — jog-click there opens the list. */
const SOUND_CONTROL = [
    { key: 'lfo1',  label: 'LFO 1',  sub: 'lfo', lfo: 0 },
    { key: 'lfo2',  label: 'LFO 2',  sub: 'lfo', lfo: 1 },
];

/* ---- knob / LFO editor vocabulary (ported from the host's editors — same
 * constants, same param model, so existing assignments read back exactly) ---- */
const LFO_SHAPES = ['Sine', 'Tri', 'Saw', 'Square', 'S&H', 'Swishy'];
/* shapeSample ids, by the same index as LFO_SHAPES. */
const LFO_SHAPE_IDS = ['sine', 'tri', 'saw', 'square', 'sh', 'swishy'];
/* ⚠ Index IS the wire value the DSP stores — copied verbatim from the host's
 * 27-entry table, never reordered. */
const LFO_DIVISIONS = [
    '16bar', '15bar', '14bar', '13bar', '12bar', '11bar', '10bar', '9bar',
    '8bar', '7bar', '6bar', '5bar', '4bar', '3bar', '2bar',
    '1/1', '1/1T', '1/2', '1/2T', '1/4', '1/4T', '1/8', '1/8T',
    '1/16', '1/16T', '1/32', '1/32T'
];
/* Hardcoded LFO param list for LFO-to-LFO modulation. */
const LFO_TARGET_PARAMS = [
    { key: 'depth', label: 'Depth' },
    { key: 'rate_hz', label: 'Rate Hz' },
    { key: 'phase_offset', label: 'Phase Offset' },
];
const NUM_KNOBS = 8;

/* The jog-click picker offers three destinations, and they are NOT the same
 * kind of thing — rows are dispatched by `kind`, never by a fixed index, since
 * the baked row only exists for modules that publish a bank:
 *  user  — files under presets/<module-id>/, wrapped {name,module,version,state};
 *          recalled through the ordinary <comp>:state slot-load path.
 *  baked — the module's own list_param/count_param/name_param bank. No files;
 *          names have to be harvested by selecting each index (see openBaked).
 *  menu  — hand the slot to Schwung's own chain editor: the full module
 *          hierarchy, for everything the canvas pages don't surface. */

/* Audition debounce. The host uses 7 ticks at ~44Hz (~160 ms) for the same
 * feel; the DURATION is what carries, so it is milliseconds — as a tick count
 * it had shrunk to ~44 ms, auditioning nearly every row a jog passed over. */
const PREVIEW_DELAY_MS = 160;
const BAKED_SCAN_PER_TICK = 2;        /* while PLAYING: same SHM budget as the write drain */
const BAKED_SCAN_PER_TICK_IDLE = 12;  /* stopped: nothing competes for the tick */
const SAVE_ROW = 0;

/* The slot level is a 0..4 gain, host-clamped, 1.0 = unity. The per-detent step
 * is SLOT_LEVEL_STEP, shared with the session-view knobs so both feel the same;
 * its header explains why the step is as fine as it is. */
const VOL_MIN = 0, VOL_MAX = SLOT_LEVEL_MAX;
const VOL_SHOW_MS = 500;        /* readout lingers 0.5 s after the last turn — = VOL_CARD_MS */

/* Idle poll cadence, in milliseconds. Deliberately slower than the lab rig —
 * davebox's tick is already busy, so idle refresh is cheap and the responsive
 * cases (entry, bank change, touch) are handled by explicit repolls. ⚠ This was
 * 24 TICKS (~255 ms at the old 94 Hz); at the ~340 Hz tick that became ~70 ms —
 * 3.6× the idle round-trips (~2.9 ms each) for nothing. */
const POLL_IDLE_MS = 255;
/* How long to watch for a vouched pad press to move the module's focus.
 * Generous on purpose: the cost is one get_param every other tick and it stops
 * the moment focus moves, whereas giving up early is the failure that reads as
 * "the tap did nothing" — which is exactly what the old 28-tick window had
 * become (~80 ms) once the tick sped up. The DEADLINE is milliseconds; the
 * every-other-tick read cadence stays a tick parity. */
const PAD_WATCH_MS = 300;
/* ⚠ `shadow_set_param` returns FALSE when the mailbox never goes idle — the
 * write is dropped, silently. Everything else here is a knob edit that the next
 * detent or the idle poll repairs; the vouch is a one-shot with a deadline, so
 * it is the one write that must be retried. */
const VOUCH_MAX_TRIES = 4;
/* A forced bank re-read is SPREAD over ticks. Eight synchronous get_params is
 * ~21ms against a ~10.6ms tick budget, so doing them together stalls the
 * sequencer AND the UI — once per pad press, which is exactly the moment it is
 * most visible. Measured cost per get_param on device: ~2.6ms. */
const POLL_PER_TICK = 3;
const WRITES_PER_TICK = 8;      /* bound the per-tick SHM cost */
/* ---- verify-and-rewrite (2026-08-24) ----
 * A write is not DONE until a read confirms it. shadow_set_param is
 * fire-and-forget in overtake mode: it waits <=8ms for the one-deep mailbox,
 * then claims it, STOMPING any unconsumed request — so back-to-back writes on
 * different keys silently lose the first whenever the shim is >8ms behind (a
 * module load stalls SPI ~200ms; proven on device 2026-08-23 with
 * junologue-chorus: mix=0.90 placed, mode=2 placed 8ms later, mix never
 * reached the engine). The UI then shows the optimistic value until a poll or
 * the hosted kit's cache flush re-reads the engine, and the knob SNAPS BACK.
 * So: every drained write stays IN-FLIGHT — polls treat it like a pending
 * write — until a budgeted verifier (one read per tick, ~2.9ms) reads it
 * back. Match -> confirmed, drop. Mismatch -> REWRITE, up to
 * INFLIGHT_TRIES, then log and accept the engine's value (a module whose
 * readback genuinely disagrees would otherwise be rewritten forever). */
const INFLIGHT_CONFIRM_TICKS = 2;   /* let the mailbox serve before reading */
const INFLIGHT_TRIES = 3;
const TOUCH_HOLD_MS = 480;

const S = {
    active: false,
    track: -1,
    slot: -1,
    view: VIEW_BLOCKS,
    /* Header shown over the module browser when it was opened because the block
     * was EMPTY, rather than by choosing to browse. '' = the ordinary case. */
    browsePrompt: '',
    genAfterReflavour: null,       /* one-shot: a generator picked for a track that had to become Schwung first (see the reflavour action) */
    followDest: null,              /* the view an IN-FLIGHT follow will land on (see effectiveView) — null when no follow is queued */

    blockIdx: 1,                /* default to SYNTH, the common case */
    comp: 'synth',

    banks: [],
    /* discover() skipped the flat banks because the page grid is on screen;
     * built by ensureBanks() only if davebox's own editor has to draw. */
    banksDeferred: false,
    sections: [],
    bankIdx: 0,
    moduleId: '',

    /* Hosting: a module that DECLARES `capabilities.host_canvas_ui` draws
     * itself through its own bank_editor, and `banks` stays as the fallback.
     * See hostedCtx(). Null for every module that does not declare it. */
    hosted: null,
    hostedCtx: null,
    hostedPage: {},             /* "slot:comp:module" -> persisted bank index */
    hostedOpened: false,        /* onOpen fired for THIS block yet? */
    /* Whether WE currently hold the host's edit-CC claim. Mirrors what we last
     * told host_edit_cc_block (the shadow UI's tool-facing global over the
     * claims union), so reconcile only calls on a real change. */
    editCcClaimed: false,

    values: {},
    rawValues: {},
    knobAccum: [0, 0, 0, 0, 0, 0, 0, 0],
    touchedIdx: -1,
    touchedTick: 0,
    touchHeld: false,
    turnedSinceTouch: false,

    browseList: [],
    browseIdx: 0,

    /* presets */
    presetSpec: null,           /* baked bank {listKey,countKey,nameKey} or null */
    presetSrcIdx: 0,
    srcRows: [],                /* [{kind,label}] — user / baked (if any) / menu */
    /* Module menu: the module's own parameter hierarchy, walked directly. The
     * knob pages are a lossy projection of this (knobs[] only), so anything a
     * module declares but doesn't knob-map is reachable ONLY here. */
    levels: null,
    rootKey: null,
    modes: null,                /* level keys when the module's top screen is a mode CHOICE */
    modeParam: '',              /* the engine key that mode choice also writes */
    cpMap: null,
    menuStack: [],              /* [{levelKey, cursor, child}] — breadcrumb for Back */
    menuKey: null,
    menuIdx: 0,
    menuChild: -1,              /* chosen repeated element on a child_prefix level */
    /* Live pad focus. `livePress` is the module's declaration (see
     * livePressSpec); `padVouch` is a press waiting to be sent. The vouch is
     * LATENCY-CRITICAL — the module correlates it against a note it has already
     * seen, inside a window measured in render blocks — so it jumps the write
     * queue rather than joining the back of it. */
    livePress: null,
    padVouch: false,
    /* After a vouch we WATCH for the module's focus to move rather than reading
     * once at a fixed delay — see the tick. `padWatchFrom` is where focus sat
     * before the vouch, so "not there yet" is distinguishable from "it moved". */
    padWatchUntil: -1,          /* ms deadline of the pad watch; -1 = none */
    padWatchPhase: 0,           /* read on every OTHER tick of the watch */
    lastIdlePollMs: 0,          /* when the idle value poll last ran */
    padWatchFrom: -1,
    padLastSeen: -1,            /* last selection we READ; the vouch's baseline */
    /* The note-naming key last DISCOVERED. Outside sound mode no discovery has
     * run, so this is how the co-run path knows what to write. */
    lastNoteParam: '',
    pollCursor: -1,             /* spread bank re-read; <0 = idle */
    padVouchTries: 0,           /* the vouch write can be DROPPED; retry it */
    menuRowsCache: [],
    help: null,                 /* Module Help: { title, stack: [frame] }, see openModuleHelp */
    menuEditing: false,         /* jog edits the highlighted param instead of scrolling */
    fileState: null,            /* shared filepath_browser state, when browsing */
    fileKey: '',                /* param the browse will write on select */
    userPresets: [],
    userIdx: 0,                 /* 0 = the [Save current...] row; presets start at 1 */
    bakedCount: 0,
    bakedIdx: 0,
    bakedNames: [],
    bakedScan: -1,              /* prescan cursor; -1 = idle */
    bakedScanRestore: 0,        /* index to put back when the scan finishes */
    bakedCacheKey: '',          /* moduleId|comp|count the cached names belong to */
    bakedFp: '',                /* fingerprint of the preset SET those names came from */
    presetMsg: '',

    /* Audition. Scrolling applies the highlighted preset so you hear it before
     * committing; Back puts the original sound back. Debounced through tick so
     * a fast scroll doesn't reload state on every detent. Disabled when the
     * original can't be captured — better no preview than no way back. */
    origState: null,
    previewIdx: -1,
    previewAt: -1,              /* ms at which the debounced audition fires; -1 = none */

    /* Shift+click on a preset asks to delete it; plain click loads. */
    confirmDel: false,
    confirmDelPage: false,      /* the DELETE? came from the Module page's Delete row */
    confirmItem: null,          /* dynamic-list row awaiting "are you sure" */
    confirmIdx: 0,              /* 0 = No, 1 = Yes */

    pendingWrites: [],
    inflight: [],               /* drained-but-unconfirmed writes: {slot,comp,key,val,tick,tries} */
    pendingDiscover: 0,
    /* Single-slot navigation queue. Knob edits were always deferred, but the
     * VIEW transitions are the expensive ones — a discovery pass is dozens of
     * get_params and the browser is a filesystem scan. Doing either from the
     * MIDI handler is the exact mistake this module's header warns about, so
     * every one of them is queued here and run in soundTick(). Latest wins:
     * you can only be navigating to one place at a time. */
    pendingAction: null,
    needsPoll: false,           /* forced re-read owed (bank change) */
    blockNames: [],             /* loaded module id per block, for the picker */
    blockBypass: [],            /* 1 = that block is bypassed (host `<comp>:bypassed`) */
    muteHeld: false,
    deleteHeld: false,
    autoLedPaint: false,      /* the knob rings are showing automation status (Mute held) */
    touchedFullKey: null,     /* the parameter under the touched knob, from the editor's hook */            /* tracked HERE: the global one is a different S */
    enterSession: false,        /* the VIEW this screen was called from; leaving it ends us */
    gmac: false,                /* the GLOBAL MACROS page (Session's MACROS bank): track -1, slot 0, no bus */
    bus: null,                  /* null = editing a TRACK's slot; else a bus descriptor
                                 * (FX_BUSES entry, or a Move bus from moveBusFor) */
    coRunRequest: -1,           /* track whose Move editor to open; -1 = none */
    busIdx: 0,                  /* cursor on the bus LIST */
    busLevelEditing: false,     /* jog is editing the return level, not scrolling */
    busLevelDirty: false,       /* changed → save chain state when leaving the bus */
    pickRows: [],               /* picker rows: {kind:'bus'|'block'|'settings'} */
    pickRow: 0,                 /* cursor in the block PICKER (rows, not blocks) */
    pickLandHome: false,        /* the next buildPickRows lands on the instrument row */
    blockRows: [],              /* block indices this host actually supports */
    /* `Track to` edit state. DEFERRED COMMIT, and not for tidiness: applying a
     * route on every detent would tear down and rebuild Track Control once per
     * click as you scrolled past Schwung / Move / MIDI — and scrolling PAST an
     * EXT route would close the screen out from under the row you were turning.
     * Scroll previews, click commits. */
    instrEditing: false,
    instrSel: 0,
    slotRows: [],               /* the active settings row set */
    /* The track's own CONFIG rows now live INLINE at the foot of this menu
     * (2026-09-19), so one of them can be taking the jog the way a bus level
     * does. Preview/commit is only for `commitOnClick` rows — see cfgRowStep. */
    cfgRowEditing: false,
    cfgRowPreview: null,
    cfgRowKey: null,            /* WHICH row the edit belongs to — see cfgRowLive */
    capFx34: false,
    capSends: false,
    /* The module-bus cache. Its resting state is UNRESOLVED, never "none" —
     * modBusInitState is the only correct way to build one, because a plain
     * {} would read as a resolved slot with no buses. */
    modBus: ModBus.modBusInitState(),
    modBusIdx: 0,
    modBusGroup: -1,        /* which bus VIEW_MODBUS_GROUP is editing */
    modBusActIdx: 0,
    modBusEditing: false,   /* a send row is taking the jog */
    modBusVoiceIdx: 0,
    modBusChainIdx: 0,
    modBusConfirm: null,    /* { t: 'delete' } while the modal is up */
    modBusConfirmIdx: 0,
    slotCfgIdx: 0,
    slotCfgVals: [],            /* live values, index-aligned with slotRows */
    slotCfgEditing: false,
    /* The open enum picker: { label, options, sel, commit(i), from }. Null when
     * none is open — its VIEW_TREE parent reads `from`, so this is also what
     * says where Back goes. */
    enumPick: null,
    slotCfgDirty: false,        /* something changed; save on leaving the screen */
    pendingSlotWrites: [],      /* slot-param writes, drained in tick */

    /* Knob editor (P7 absorb): per-slot knob->target:param assignment. */
    knobIdx: 0,                 /* cursor, 0-7 */
    /* 8 entries, ONE cache with two fillers: the editor reads all eight at open,
     * a knob TOUCH lazily reads the one it needs. `null` = not read yet, and it
     * has to be distinguishable from `{target:'',param:''}` (= read, unassigned)
     * or every touch would re-pay two round trips to learn nothing. */
    knobAsn: [null, null, null, null, null, null, null, null],
    knobTargets: [],            /* [{id, name}] — components with modules */
    knobTargetIdx: 0,
    knobParams: [],             /* [{key, label}] for the chosen target */
    knobParamIdx: 0,
    knobTarget: '',             /* target chosen in the picker */

    /* MACROS (spec §2): the page's own caches. Metadata per component is
     * S.knobMeta (per slot); cells and values per knob below, seeded in tick
     * and owned optimistically on a turn — see macroTick and the turn law. */
    knobMeta: {},               /* comp -> chain_params array, cached per slot */
    macCells: [null, null, null, null, null, null, null, null],
    macVals:  [null, null, null, null, null, null, null, null],
    /* MAPPED knobs only (more than one leg, or a ranged leg): the cells and
     * last-known values PER LEG, since two legs on one knob can be different
     * components. A plain one-leg whole-range macro uses macCells/macVals
     * above and never touches these. */
    macLegCells: [null, null, null, null, null, null, null, null],
    macLegVals:  [null, null, null, null, null, null, null, null],
    macLastDir: [0, 0, 0, 0, 0, 0, 0, 0],   /* for the reversal reset */
    macSeededFor: '',           /* slot/bus/track the caches belong to */
    macRevSeen: {},             /* macrosRev each MACROS page ('g' or a track) last read its knobs at */
    macPoll: 0,                 /* round-robin re-read cursor */
    macPollTick: 0,
    macReadsThisTick: 0,
    macMigrateFor: -1,          /* track whose chain knob store is being walked */
    macMigrateK: 0,
    macMigrateTmp: null,
    macMergeWanted: false,      /* re-run the chain-store merge (a patch loaded) */
    macBankTodo: [],            /* bank targets' values still to re-read this seed: [track, bank] */
    macSilent: {},              /* parameters that do not answer: read key -> { n empty reads, at: next try } */
    gLevels: new Map(),         /* the GLOBAL page's Levels, by address (legLevelCtx) */
    gLevelPending: new Map(),   /* ...written this tick: address -> { t, c } */
    gLevelDirty: false,         /* ...changed since the last save */
    macTurnMs: [0, 0, 0, 0, 0, 0, 0, 0],   /* last turn per knob, for the poll's hand rule */
    /* The LEG list (VIEW_KNOBLEGS): the cursor over its rows, which leg the
     * target picker is about to write (-1 = APPEND a new one), and whether a
     * Lo/Hi row is being turned. */
    /* WHICH DOOR a bus screen was opened by (2026-09-10). null = the session
     * FX list, the original and still the common case; a TRACK door records
     * where to put you back.
     * ⚠⚠ The comment on leaveBus records why this is a RECORD and not an
     * inference: a bus briefly had two doors before, the code worked out which
     * one from `S.slot`, and slot 0 is a VALID slot — so Back from a Master FX
     * effect landed on track 1's sound page. The door is stated by whoever
     * opens it, never derived. */
    busDoor: null,
    mfxDoor: null,              /* a Move track's MIDI FX open: the bus to return to (mfxDoorEnter) */
    knobLegRow: 0,
    knobLegIdx: -1,
    /* { track, clip } while the MACROS picker is choosing the target of a NEW
     * AUTOMATION LANE (the AUTOMATION list's "+ Add lane") rather than a knob's;
     * null otherwise. Set by soundAutoAddLane, spent by its commit or any exit. */
    knobPickFor: null,
    /* True while a module pick began on a TRACK CONFIG row (the Instrument row,
     * a block row): the pick lands back on the menu instead of entering the
     * module's editor (Josh, 2026-10-21). A pick from anywhere else — the bank
     * map's module pads, Shift + hold Note, the editor's own Module page —
     * still enters the editor. Set where each pick starts (the action
     * dispatcher, the Instrument row), read by applyModulePick. */
    pickFromMenu: false,
    knobLegEditing: false,
    gmPick: null,               /* the global picker's scope: {track, slot, bus} — what knobTargetList & co. address */
    gmScopeRows: [],            /* [{label, track, slot, bus}] — built on the tick (instrument names are reads) */
    gmScopeIdx: 0,
    gmScopeFrom: 0,             /* where Back from the scope list lands: VIEW_MACROS or VIEW_KNOBLEGS */
    /* A mapped knob's `v` lives in the STORE, so a sweep dirties the sidecar
     * the way a MIDI knob's value does. ⚠ Its own flag: `midiValsDirty` means
     * "GS.trackMidiVals changed" and riding it would be a lie to the next
     * reader — and the only thing persisting `v` at all. */
    macDirty: false,
    /* ⭑ A per-knob signature of its MAPPING's shape. The cells and values
     * cached for a knob belong to the legs that were there when they were
     * read, and the store can change under them without going through the
     * commit that clears them — a PROJECT LOAD replaces GS.trackMacros
     * wholesale. A stale cell is not an error: the knob just stops writing,
     * silently. One string per knob per tick is the cheapest honest answer. */
    macShape: ['', '', '', '', '', '', '', ''],
    /* The RANGES last seen on each knob, and the apply owed when they change.
     * Separate from macShape ON PURPOSE: a range edit does not invalidate a
     * single cached cell or value — it only changes what `v` MEANS — so
     * folding lo/hi into the shape signature dropped every cell and forced a
     * full re-seed (a chain round trip per leg) on EVERY detent of a Lo/Hi
     * turn. Identity invalidates caches; a range schedules a write. */
    macRange: [null, null, null, null, null, null, null, null],
    macApplyRange: [null, null, null, null, null, null, null, null],   /* which LEGS owe a write */
    /* The last value we saw on a MULTI knob's anchor leg, so the poll can tell
     * "something else moved it" from "that is our own write echoing back". */
    macAnchorVal: [null, null, null, null, null, null, null, null],
    levelPoll: 0,               /* the SOUND + CONFIG card's round-robin re-read cursor */
    midiValsDirty: false,       /* a MIDI knob moved: sidecar write owed (on release) */
    pbShiftTurned: false,       /* this touch turned the bend with Shift: latch on release */

    /* LFO editor (P7 absorb): lfoN:* slot params, values cached at open and
     * kept current optimistically on edit (reads are SHM round-trips). */
    lfoNum: 0,                  /* which LFO, 0/1 */
    lfoIdx: 0,                  /* cursor in the items list */
    lfoEditing: false,          /* jog edits the highlighted value */
    lfoVals: {},                /* key -> raw string value */
    lfoComps: [],               /* target picker: [{key, label}] */
    lfoCompIdx: 0,
    lfoParams: [],              /* target param picker: [{key, label}] */
    lfoParamIdx: 0,

    /* Whole-chain patches (P5 absorb — same patches/ store as the host,
     * through the host_patch_* API so the index space and serializer stay
     * the host's own). */
    patchNames: [],             /* store listing, index-aligned with the DSP */
    patchIdx: 0,                /* cursor: 0=[Save], 1=[Save as], 2+=patches */
    patchCur: '',               /* the slot's current patch name, '' untitled */
    patchMsg: '',
    patchConfirm: null,         /* {t:'overwrite'|'delete', index, name} */
    patchConfirmIdx: 0,
    patchRelistAt: -1,          /* ms at which the post-mutation re-list runs; -1 = none */

    shiftHeld: false,
    tickCount: 0,
    dirty: true,
    ledDirty: false,   /* text entry repainted the pads; davebox must re-assert */

    /* Slot level on the master knob. Claimed for the whole of sound mode, so
     * plain Volume means "this chain's level" and Move's master is untouched
     * until you leave. */
    volLevel: 1,
    volShownUntil: -1,
    volTouched: false,
    volDirtySave: false,   /* level changed since the last persist */
    volPending: false,     /* level write owed to the engine (drained in tick) */
    /* THE SOUND + CONFIG BANK'S KNOBS (spec §2, Josh 2026-09-02): K1 Volume,
     * K2 Pan, K3 Send A, K4 Send B, K5 Module Level (chain slot only) — the
     * track's mixer levels, live on the bank card AND on the menu's non-editor
     * screens. Values are cached here (a knob turn runs in the MIDI handler,
     * where the engine cannot be read), seeded once per context in the tick,
     * written coalesced per tick, persisted once when the hand lifts. */
    levelVals: [1, 0.5, 0, 0, 1, 0, 0, 0.5, 0, 0],
    levelSeededFor: '',    /* "<slot>/<bus id>" the cache was seeded for */
    levelPending: 0,       /* bitmask of level knobs owed to the engine */
    levelDirtySave: false,
    /* MIX's page: 0 the levels, 1 the channel strip (STRIP: comp + 3-band
     * EQ — Josh, 2026-11-15: "second page of mix"), turned by the jog */
    mixPage: 0,
    levelGr: 0,            /* the comp's gain reduction now (dB, <= 0), for its dot */
    levelGrTick: 0,
    stripTurnAt: 0,        /* when an EQ knob last moved (the curve card's window) */
    stripTurnKey: '',
};

function log(msg) {
    if (typeof console !== 'undefined' && console.log) console.log('[sound] ' + msg);
}

/* Read-only view of the pick list, for tests. Blind row-sweeping was the
 * alternative and it is worse than an accessor: it clicked whatever happened to
 * be under the cursor, which after the row set changed meant entering `Track
 * to`'s edit and committing a destination — a test that both failed falsely and
 * (earlier) passed falsely. Exposes no mutation. */
export function soundPickStateForTest() {
    /* `shift` is sound mode's OWN copy of the key, re-read from the physical
     * one on entry. Exposed because a gesture that SPENDS Shift has to be
     * checked here, not on the global: the global is already false by then, and
     * it is this re-read that would resurrect it. */
    return { kinds: S.pickRows.map(r => r.kind), comps: S.pickRows.map(r => r.comp || null),
             labels: S.pickRows.map(r => r.label || null),
             names: S.pickRows.map(r => r.name || null),
             bypassed: S.pickRows.map(r => r.bypassed || 0),
             row: S.pickRow, view: S.view, shift: S.shiftHeld,
             enumPick: S.enumPick ? S.enumPick.label : null };
}

/* Read-only view of the knob HUD's CONTENT decision, for tests. The card's text
 * goes down one set_pixel at a time, so a render stub can prove that lines were
 * drawn but never that they say the right thing — this pins the decision, and
 * the render test pins that the draw path runs. Exposes no mutation. */
export function soundInflightForTest() { return S.inflight; }
/* The CONFIG / SOUND CONTROL screen's rows, by key — which rows a track gets is
 * a decision per route (a MIDI track has no Looper), and this is how a test
 * reads that decision without rendering. */
export function soundSlotRowsForTest() { return S.slotRows.map(r => r.key); }
/* The track's own CONFIG rows, which live INLINE at the foot of the sound menu
 * since 2026-09-19 rather than behind a door. Keys in the order they appear. */
export function soundCfgRowsForTest() {
    return S.pickRows.filter(r => r.kind === 'cfg').map(r => r.spec.key);
}
/* The real spec for one of them, so a test steps what the menu steps. */
export function soundCfgRowForTest(key) {
    const r = S.pickRows.find(x => x.kind === 'cfg' && x.spec.key === key);
    return r ? r.spec : null;
}
/* Whether a row is taking the jog, and what it is previewing. */
export function soundCfgEditForTest() {
    return { editing: !!S.cfgRowEditing, key: S.cfgRowKey, preview: S.cfgRowPreview };
}
/* The spec under the cursor, when the cursor is on a config row. Lets a test
 * jog to a named row instead of assuming an index. */
export function soundPickRowSpecForTest() {
    const r = S.pickRows[S.pickRow];
    return (r && r.kind === 'cfg') ? r.spec : null;
}
/* Park the cursor, for the stale-edit case: it has to be possible to move off a
 * row WITHOUT the click that would close its edit. */
export function soundPickRowSetForTest(i) { S.pickRow = i | 0; }
/* The real row object, so a test can step the REAL spec through slotCfgStep. */
export function soundSlotRowForTest(key) { return S.slotRows.find(r => r.key === key) || null; }
/* The hosted canvas's ctx, for the read-shield behaviour test. Exposes the same
 * object the kit is handed — nothing a test could not already reach by faking a
 * kit module, minus the fixture. */
export function soundHostedCtxForTest() { return hostedCtx(); }
export function soundBusCountForTest() { return FX_BUSES.length; }
/* What the editor believes is loaded. Stale after a swap is the whole bug the
 * pendingDiscover rescue fixes, and it is not visible through any other export. */
export function soundModuleIdForTest() { return S.moduleId; }
/* WHICH COMPONENT the editor is pointed at. ⚠ `soundModuleIdForTest` alone
 * cannot answer "did this block load": S.moduleId is only ever cleared by
 * soundRetarget and runDiscovery, so it SURVIVES soundExit and a test that
 * asserts on it after a re-entry may be reading the previous screen's module.
 * That is a real trap — it made a control step in test_sound_bus_editor pass
 * against stale state. The pair (comp, moduleId) is the honest answer. */
export function soundCompForTest() { return S.comp; }
/* The knob grid's current page (level + name) while the editor is up, else null. */
export function soundEditorPageForTest() { return ppOn ? currentParamPage() : null; }
/* The automation lane a knob touch on the editor addresses: {clip, target}. */
export function soundKnobLaneForTest(k) {
    const fk = ppOn ? paramPagesFullKeyAt(k) : null;
    return fk ? { clip: effectiveClip(S.track), target: S.slot + ':' + fk } : null;
}
export function soundQueueDiscoverForTest(n) { S.pendingDiscover = n | 0; }
/* ⚠ busLevelEditing lives on sound mode's OWN S, not the global one — a rig
 * that sets it through ui_state is writing a different object entirely (the
 * two-objects-called-S trap) and pins nothing. */
export function soundBusLevelEditingForTest(v) {
    if (v !== undefined) S.busLevelEditing = !!v;
    return S.busLevelEditing;
}
export function soundBusLevelDirtyForTest(v) {
    if (v !== undefined) S.busLevelDirty = !!v;
    return S.busLevelDirty;
}
/* WHICH bus screen is up, and which door it was opened by — the pair a Back
 * test has to distinguish (see leaveBus). null = not on a bus. */
/* The pinned head of a chain screen's breadcrumb: the track, or — on a session
 * effect bus, where there is no track (S.track is -1) — the bus. It read "T0"
 * there. */
const BUS_CRUMB = { master: 'Master', sendA: 'Send A', sendB: 'Send B' };
export function soundCrumbHead() {
    if (S.bus && S.bus.kind === 'global') return BUS_CRUMB[S.bus.id] || S.bus.title;
    /* the global macro page has no track either (device, 2026-11-22: its
     * picker read "T0 > MACROS > K1") */
    if (S.gmac) return 'Global';
    return 'T' + (S.track + 1);
}
export function soundBusForTest() {
    return S.bus ? { id: S.bus.id, kind: S.bus.kind, door: S.busDoor ? S.busDoor.kind : null } : null;
}
export function soundPendingActionForTest() { return S.pendingAction; }
/* Sound mode's repaint flag: read it, and clear it when asked (so a test can
 * see whether a tick with no input asked for a repaint). */
export function soundDirtyForTest(clear) { const d = !!S.dirty; if (clear) S.dirty = false; return d; }
/* Put a full-screen canvas up without a module on disk: the screen's INPUT
 * rules are what a test of it needs, not a real overlay. */
export function soundOpenCanvasForTest(meta, io) {
    if (!canvasEditOpen({ key: meta.key, fullKey: meta.key, meta, comp: 'synth', slot: 0, io })) return false;
    S.view = VIEW_CANVAS; S.dirty = true; return true;
}
/* The canvas screen through its REAL io (the live feed's reads and clock), on
 * the current slot/component — the door a hierarchy dive uses. */
export function soundOpenCanvasScreenForTest(fullKey, meta) {
    if (!openCanvasScreen(fullKey, meta, null)) return false;
    S.view = VIEW_CANVAS; S.dirty = true; return true;
}
export function soundQueueActionForTest(a) { S.pendingAction = a; }
/* Audition test hooks: arm a preview baseline as the preset list would, and read it back. */
export function soundArmAuditionForTest(origBlob, previewIdx) { S.origState = origBlob; S.previewIdx = previewIdx | 0; S.previewAt = 0; }
export function soundAuditionStateForTest() { return { hasOriginal: S.origState !== null, previewIdx: S.previewIdx }; }
/* The param-pages editor's live state: whether it took the screen, and the page
 * the jog is on. Pins the OUTCOME (which pages exist) rather than ppApplies()'s
 * boolean — a gate can be right while the plan it produces is wrong. */
export function soundPPForTest() {
    return {
        on: ppOn, page: ppOn ? currentParamPage() : null, applies: ppApplies(),
        /* The lane-focus decorations last handed to the editor (JSON or null). */
        focusDec: ppFocusDec,
        /* ...and what the editor's controller actually holds. */
        decorations: ppOn ? paramPagesDecorations() : null,
        /* Whether the enum peek is up over the grid right now. */
        peek: ppOn ? paramPagesOverlayShown() : false,
        /* ⭑ The TERMS, so a test can prove which one decided. A control that
         * asserts only `!applies` passes for any reason at all — including a
         * precondition it lost by accident. */
        terms: { flag: PP_EDITOR, active: S.active,
                 slot: S.slot >= 0, notHosted: !S.hosted, moduleId: !!S.moduleId },
    };
}
export function soundValueForTest(key) { return S.values[key]; }

/* The file browser, driveable off-device.
 *
 * ⚠⚠ IT HANDS BACK PRODUCTION'S OWN io OBJECT, never a stand-in. The whole
 * reason this seam needed a test is that `queueWrite` returns UNDEFINED, which
 * the shared code reads as "the write did not take" — a hand-written test io
 * that returned true would prove the wiring correct and ship the bug. Same
 * lesson as the wave editor's rig, which had no `siblingKey` and therefore
 * asserted the fallback path was right.
 *
 * `leave` is the close every door goes through, and `state` is the live browser
 * state so a test can read what the audition actually armed. */
/* The `visible_if` adapter and its per-tick read memo, driveable off-device.
 *
 * ⭑ Hands back PRODUCTION'S adapter, not a copy: the thing being measured is
 * how many reads it makes, and a restatement would measure the restatement. */
export function soundVisibilityForTest() {
    return {
        /* Through the installed ctx — the same object the vendored planner
         * calls, so this cannot drift from what actually runs. */
        evaluate: (cond, levelDef) => ppCtx.evaluateVisibilityCondition(cond, levelDef),
        dropMemo: () => ppCondReadsDrop(),
        /* The modulation answer, through the installed ctx — the same path the
         * grid uses to decide whether to draw the dot and the `~`. */
        isModulated: (slot, fullKey) => ppCtx.isParamModulated(slot, fullKey),
        dropModMemo: () => ppModReadsDrop(),
        memoSize: () => ppCondReads.size,
        write: (key, val) => queueWrite(key, val),
        /* Straight at the binding, the way reload_level and the preset scan
         * write — the paths that bypass the queue entirely. */
        engineWrite: (fullKey, val) => globalThis.shadow_set_param(S.slot, fullKey, val),
        directSet: (fullKey, val) => globalThis.shadow_set_param(S.slot, fullKey, val),
        setContext: (slot, comp) => { S.slot = slot; S.comp = comp; },
    };
}

/* The component-error read, driveable off-device. ⭐ Production's own function,
 * not a restatement: a pin on the CALL SHAPE stayed green when the body was
 * replaced with `return null` — the refusal was still spelled correctly and
 * could never fire. Mutation found that; this closes it. */
export function soundComponentErrorForTest(slot, comp) {
    S.slot = slot;
    return componentError(comp);
}

export function soundFileBrowserForTest() {
    return {
        io: FILE_BROWSER_PARAM_IO,
        open: (row) => openFileBrowser(row),
        activate: () => fileActivate(),
        leave: () => leaveFileBrowser(),
        state: () => S.fileState,
        setContext: (slot, comp) => { S.slot = slot; S.comp = comp; },
        pendingWrites: () => S.pendingWrites.map(w => [w.slot, w.comp, w.key, w.val]),
        clearWrites: () => { S.pendingWrites.length = 0; },
    };
}
/* The knob TARGET rows, built the way the picker builds them — the list is
 * assembled fresh on every open from live component probes, so this exercises
 * the real path rather than a copy of it. */
export function soundKnobTargetsForTest() { return knobTargetList(); }
export function soundKnobParamsForTest() { return S.knobParams; }
/* The picker's rows as OPENED (filtered for a lane pick), and the lane intent. */
export function soundKnobPickRowsForTest() { return (S.knobTargets || []).map(t => t.id); }
export function soundKnobPickForForTest() { return S.knobPickFor; }
export function soundLevelCellsForTest() { return midiTrack() ? midiMixCells() : levelCells(); }
/* MIX page 2: the page on screen, and the EQ knob the curve card is for (or null). */
export function soundMixPageForTest() { return S.mixPage; }
export function soundStripCardForTest() { return stripCardKey(); }
export function soundLevelValSetForTest(i, v) { S.levelVals[i] = v; }
export function soundMacroMergeForTest() { macroMergeAfterPatch(); }
/* Drives the view directly so a Back edge can be exercised without walking the
 * whole entry gesture. ⚠ Test-only: the real transitions go through the
 * openers, which also seed the state each screen reads. */
export function soundSetViewForTest(v) { S.view = v; }
/* A fake hosted canvas, for pinning what a hosted module may and may not take. */
export function soundSetHostedForTest(h) { S.hosted = h; }
/* The two display forms, so a test can pin them without a live slot. */
export function compLabelsForTest(id, param) {
    return { short: compShort(id), wide: compWide(id), pair: compParamLabel(id, param) };
}
export function soundLfoCompsForTest() { return lfoCompList(); }
/* The commit a target pick performs, exposed so a test can assert WHICH KEY the
 * write lands on. The address differs by track kind (chain params vs the host's
 * per-bus rack LFOs) and that is exactly the half of Block 5 worth pinning. */
export function soundCommitLfoTargetForTest(compKey, paramKey) {
    commitLfoTarget(compKey, paramKey);
}
export function soundMacrosForTest() {
    return {
        active: macrosActive(), view: S.view,
        store: macroStore().slice(), cells: S.macCells.slice(), vals: S.macVals.slice(),
        accum: S.knobAccum.slice(), cursor: S.knobIdx,
        drawn: macroCells(S.track, true),
    };
}

/* ⭑ TWO PREDICATES (2026-09-03, Josh: "on the overview page the knobs don't
 * do anything"). A track on MACROS keeps sound mode OPEN at rest — the tick
 * invariant opens it unlatched — so the eight knobs are the macros on the
 * overview as any bank's knobs are, and a knob touch PEEKS the live page. But
 * davebox must keep treating that rest as "no sound screen is up": the jog
 * click latches bank mode, Note/Session is at the overview, step record can
 * start. So:
 *   soundOpen()   — the raw state: the mode exists (tick, reconcile, exits,
 *                   the knob steering in ui.js).
 *   soundActive() — a sound SCREEN is up and steers input: open and not
 *                   resting. Every davebox gate that asks "am I behind sound
 *                   mode?" reads this one.
 * The 09-01 bug this is written against: holding the SOUND + CONFIG prompt
 * open at rest made soundActive() true at idle and the click never latched.
 * Rest is MACROS-only and invisible by construction (soundRender declines the
 * page while the card is not visible). */
export function soundOpen() { return S.active; }
/* A click on a sound bank's CARD — the one seam, used by the card itself and
 * (Bank Lock off) by the overview's click, which skips the lock and does the
 * card's click straight away. True when a card view handled it.
 *   MIX: no door, except under a touched Send A / Send B knob — that send's
 *        effects (Josh, 2026-10-01; "take the click to enter the menu off of
 *        sound+config", 2026-09-26)
 *   CONFIG: the list goes live, from its top
 *   MACROS: the touched macro's editor (soundMacroKnobClick); untouched, the
 *           click is spent and does nothing (2026-10-04) */
export function soundCardClick() {
    if (S.view === VIEW_PROMPT) { soundMixSendClick(S.touchedIdx); return true; }
    if (S.view === VIEW_CFGCARD) { S.pickRow = pickHomeRow(S.pickRows); soundShowMenu(); return true; }
    if (S.view === VIEW_MACROS) { soundMacroKnobClick(S.touchedIdx); S.dirty = true; return true; }
    return false;
}

/* A knob is touched in sound mode's own book (it takes the touch while it
 * steers) — the bank map must not take that touch + click. */
export function soundKnobTouched() { return S.active && S.touchedIdx >= 0; }

export function soundResting() {
    /* A follow in flight is never at rest, whatever S.view says mid-chain: a
     * fast Shift+scroll crossing a Move track passed through its PROMPT
     * between two detents, read as resting, and the next detent CLOSED sound
     * mode — the overview dump (device, 2026-09-05). */
    if (followInFlight()) return false;
    return !!(S.active && isCardView(S.view) && !soundIsGlobal() && !GS.bankCardLatched);
}
/* Where the screen is GOING, not where it is. Every follow lands through a
 * queued action (retarget → then), so between two detents faster than a tick
 * S.view holds an intermediate state — VIEW_BLOCKS from a retarget, VIEW_PROMPT
 * from a Move entry — and a plan read off it forgot it was walking editors:
 * a fast Shift+scroll from an editor landed on the MENU, and onto a NONE track
 * on its menu instead of the message (device, 2026-09-05; reproduced by
 * test_track_switch_follows_editor_cc). The plan reads the destination. */
function followInFlight() { return !!(S.pendingAction && S.followDest !== null && S.followDest !== undefined); }
function effectiveView() { return followInFlight() ? S.followDest : S.view; }
function followDestOf(plan) {
    if (plan.editor || plan.fromEditor) return VIEW_EDIT;
    if (plan.noEditor) return VIEW_NOEDITOR;
    const th = plan.then;
    if (!th) return VIEW_BLOCKS;
    if (th.t === 'view') return th.view | 0;
    if (th.t === 'slotcfg') return VIEW_SLOTCFG;
    if (th.t === 'lfo') return VIEW_LFO;
    if (th.t === 'knobs') return VIEW_MACROS;   /* the macro screens follow onto the card */
    return VIEW_BLOCKS;
}
export function soundActive() { return S.active && !soundResting(); }
/* Sound mode is open ON ITS ROOT SCREEN — the block picker, i.e. what the bank
 * walk calls SOUND + CONFIG — as opposed to being open somewhere deeper (a
 * block editor, a preset list, slot settings).
 *
 * Exists for exactly one caller: Shift+Note/Session. That gesture is a toggle
 * whose closer runs first, and sitting on SOUND + CONFIG made the closer eat the
 * press — Josh, 2026-08-26: "the first time you do shift+note/session it sends
 * the bank back to the first one and you have to do it again to get into the
 * instrument. it should just go right to the instrument."
 *
 * ⭑ Root is the ONE depth where closing is not the useful answer, because the
 * screen you are on is the one the gesture would otherwise open FROM. Every
 * deeper screen keeps the one-press exit the 08-24 retirement created — which is
 * why this is a root test and not `!generatorOpen`. */
export function soundAtBlockRoot() { return S.active && S.view === VIEW_BLOCKS; }
/* For tests: the module browser's state. Exposed because the EMPTY-generator
 * route is only observable as "which screen am I on and what does it say" —
 * asserting the popup that used to stand in for it would now pass against a
 * gesture that never opened anything. */
export function soundBrowseStateForTest() {
    return { browsing: S.active && S.view === VIEW_BROWSE,
             prompt: S.browsePrompt, count: S.browseList.length,
             names: S.browseList.map(m => String(m.name)), idx: S.browseIdx };
}
export function soundTrack() { return S.track; }
export function soundSlot()  { return S.slot; }

/* The keyboard is fully modal and wants the RAW message (it reads pads, jog and
 * buttons itself), so it hooks in ahead of every other dispatch rather than
 * through soundOnCC/soundOnNote. It paints its own pad LEDs, so davebox's have
 * to be re-asserted when it closes — see soundConsumeLedDirty. */
export function soundOnMidiRaw(data) {
    if (!S.active || !isTextEntryActive()) return false;
    /* ONE OWNER PER TAP (see ppAteBackPress in soundOnCC). Back navigates on
     * the RELEASE here, and the keyboard cancels on the PRESS — so a Back that
     * cancelled a keyboard also stepped back in the editor a moment later:
     * cancel Save As and you were out of the module. The keyboard owns this
     * tap, whichever keyboard it is (Save As, a rename, a module page's
     * search); the release is swallowed. */
    if (data && (data[0] & 0xF0) === 0xB0 && data[1] === 51 && data[2] >= 64)
        ppAteBackPress = true;
    handleTextEntryMidi(data);
    if (!isTextEntryActive()) { S.ledDirty = true; S.dirty = true; }
    return true;
}

export function soundConsumeLedDirty() {
    const d = S.ledDirty; S.ledDirty = false; return d;
}
export function soundDirty() { const d = S.dirty; S.dirty = false; return d; }
export function markSoundDirty() { S.dirty = true; }

/* ---- lifecycle ---- */

/* Show the MENU on an ALREADY-OPEN sound mode — the tap gesture's destination.
 * From any depth: it collapses the whole stack back to the menu root, which is
 * the one-press way out of a deep chain now that the gesture never closes.
 * ⚠ Entry itself is NOT here: it is route-aware and deferred to the tick (a
 * Move-routed track opens its bus, not a chain slot). */
/* The current view, for a caller that needs to record where the user was. */
export function soundViewForTest() { return S.view; }
export function soundModBusVoiceIdxForTest() { return S.modBusVoiceIdx; }
/* ui_sound's own `S.deleteHeld` — the modifier latch. Exposed because the
 * MACROS-clear gesture must RELEASE it itself (its release never arrives, see
 * the opener), and a latched Delete silently clears automation on every later
 * knob touch. A test can only see that from outside. */
export function soundDeleteHeldForTest() { return S.deleteHeld; }
/* The module menu (VIEW_MENU) as the user sees it: which level, how deep, the
 * cursor, and the row kinds/labels. */
export function soundMenuForTest() {
    return { key: S.menuKey, depth: S.menuStack.length, idx: S.menuIdx,
             rows: S.menuRowsCache.map(r => ({ kind: r.kind, label: r.label || r.name || '' })) };
}
/* Which module editor is live. Exported for the RIGS, not for the UI: two
 * assertions in test_sound_write_verify measure davebox's OWN optimistic value
 * and its own poll, machinery the vendored editor replaces wholesale. A rig
 * that cannot tell which editor is running would either contort itself to
 * satisfy both or quietly stop measuring anything. */
export function soundPpEditorForTest() { return PP_EDITOR; }
/* 2026-09-24: whether discovery deferred davebox's own banks, and how many exist. */
export function soundBanksForTest() { return { deferred: S.banksDeferred, count: S.banks.length }; }
/* The state drawParamPages' decline leaves behind (renderSound sets it when the
 * grid will not draw a page); the next tick hands the screen to davebox's own
 * editor, which is what needs the deferred banks. */
export function soundDeclineGridForTest() { if (ppOn) ppDeclinedDraw = true; }

/* ⚠ No in-flight value edit survives (re)opening the menu. The flag is sound
 * mode's own state, so leaving and coming back would otherwise arrive with the
 * jog still bound to a row from the screen before — and the first jog would be
 * eaten by an edit the user cannot see. */
export function soundShowMenu() {
    S.cfgRowEditing = false; S.cfgRowPreview = null; S.cfgRowKey = null;
    if (!S.active) return;
    /* Opening the menu never changes the bank (Josh, 2026-09-24: the SOUND+CFG
     * bank is a bank like any other) — from MACROS, Back returns to MACROS. */
    S.view = VIEW_BLOCKS;
    S.dirty = true;
}

export function soundEnter(track, slot) {
    /* Track view only (Josh, 2026-08-08): the track flavour belongs to track
     * view; session view has its own entry (soundEnterBuses). Guard the
     * mechanism so every door is covered. */
    if (GS.sessionView) return;
    S.active = true;
    armBankDisplay();   /* the banks' display window: the screen
                                         * shows, then falls back to the overview
                                         * unless the jog is touched (soundRender) */
    S.enterSession = false;     /* called from TRACK view */
    /* A TRACK context is not a bus one. Without this the previous session's bus
     * survived — S.bus is what soundIsGlobal() and buildPickRows() read, so
     * entering a track's sound landed you back on the bus's blocks. Third bug
     * of this shape today: state that outlives the screen it belonged to. */
    clearBusContext();
    S.track = track;
    S.slot = slot;
    /* ⭑ The BANK's screen, not the menu (Josh, 2026-08-28). Every path into
     * here is the bank — the jog reaching SOUND + CONFIG, a track switch onto a
     * track stored there, the tick reconcile, the co-run return — and the bank
     * now OFFERS the menu rather than being it. `soundOpenMenu()` is the door
     * for the gesture that asks for the menu by name.
     * ⭑ The screen is the TRACK'S BANK's (2026-09-24): its card on
     * SOUND+CFG, its page on MACROS, and the menu on any other bank — sound
     * mode no longer takes the bank to open, so a card can only show while the
     * track is on that bank. */
    S.view = soundCardViewFor(GS.activeBank);
    /* Land on the INSTRUMENT row — unless the cursor follows a block you were
     * in (buildPickRows keeps that). It sat at row 0 = the instrument until
     * MIDI FX moved above it (2026-10-15). */
    S.pickLandHome = !(S.comp && S.comp !== 'synth' && BLOCKS.some((b) => b.comp === S.comp));
    /* ⚠ SYNC to the physical key, do not assume it is up. Clearing this on a
     * retarget made Shift+jog a ONE-SHOT: stepping a track retargets, the
     * retarget forgot Shift was still down, and the next turn was read as an
     * unshifted jog that moved the cursor instead of the track. Shift is a
     * physical state — a stale copy is wrong, not safe. davebox tracks it
     * globally (soundOnCC passes the CC through for exactly that reason). */
    S.shiftHeld = GS.shiftHeld === true;
    S.touchedIdx = -1;
    S.turnedSinceTouch = false;
    resetKnobAsn();
    S.pendingWrites.length = 0;
    S.blockNames = [];
    S.pendingAction = { t: 'names' };
    claimVolume(slot);
    /* The level cache is per VISIT: it is seeded once per "<slot>/<bus>" and
     * that key is the same on the next entry — after automation, the web UI
     * or another project moved the levels. Read them again. (Not while a
     * turn is still owed to the engine: the seed would overwrite it.) */
    if (!S.levelPending) S.levelSeededFor = '';
    S.dirty = true;
    log('enter: track ' + track + ' slot ' + slot);
}

/* Follow the track. Sound mode is bound to one track's slot, so a track change
 * used to close it; now it re-points at the new track instead. Your PLACE in the
 * chain is kept — if you were on SYNTH you stay on SYNTH — because the usual
 * reason to switch mid-edit is comparing the same block across two tracks.
 * An empty block on the new track falls back to the picker rather than the
 * module browser, which would be a startling thing to land in unasked. */
/* Land everything queued against the track we are LEAVING. Shared by both
 * retarget paths (chain slot and Move bus): these edits were made to that track
 * and must not follow you to the next one. */
function flushForRetarget() {
    /* ⚠ FIRST, and inside this helper rather than at either call site: the
     * volume knob's target depends on the CURRENT context (chain level vs Move
     * bus strip), so a queued turn has to land before S.bus changes underneath
     * it — otherwise the bus's value is written to a chain slot's key. */
    if (S.volPending) {
        S.volPending = false;
        writeVolLevel(S.slot, S.volLevel);
    }
    for (const w of S.pendingWrites) {
        engineSet(w.slot, w.comp, w.key, w.val);
        /* Entries carry their own address, so the verifier can still confirm
         * them after the retarget points the screen elsewhere. */
        trackInflight(w.slot, w.comp, w.key, w.val);
    }
    S.pendingWrites.length = 0;
    /* Slot params carry their own slot, so landing them here is correct rather
     * than merely tidy. */
    for (const w of S.pendingSlotWrites) {
        engineSetSlotParam(w.slot, w.key, w.int ? String(w.val) : lvWire(w.key, w.val));
    }
    S.pendingSlotWrites.length = 0;
    if (S.slotCfgDirty || S.busLevelDirty) {
        S.slotCfgDirty = false;
        S.busLevelDirty = false;
        engineSaveState();
    }
}

/* ⭑ SOUND + CONFIG and MACROS are BANKS LIKE ANY OTHER (Josh, 2026-09-24:
 * "bottom line is that sound+config bank shouldn't get any treatment and work
 * just like every other bank"). Sound mode — the MENU and its screens — never
 * writes the bank, live or recorded: only the jog walk, the lane jump, the
 * Chord layout and the sidecar do, exactly as for every bank. The two card
 * screens exist only while the track is ON that bank; any other bank opens the
 * menu. (Before 2026-09-24, opening the menu by any gesture took BANK_SOUND and a
 * set of patches tried to undo that: an origin crumb, record-only-on-the-walk,
 * save/switch skips. They are gone.) */
/* The three bank cards — MIX, MACROS, CONFIG — as opposed to the menu or
 * anything opened from it. */
function isCardView(v) { return v === VIEW_PROMPT || v === VIEW_MACROS || v === VIEW_CFGCARD; }
function soundCardViewFor(bank) {
    return bank === BANK_MACROS ? VIEW_MACROS : bank === BANK_SOUND ? VIEW_PROMPT : bank === BANK_CONFIG ? VIEW_CFGCARD : VIEW_BLOCKS;
}

/* Is the screen the SOUND+CFG card or the MACROS page — the bank itself, as
 * opposed to the menu or anything opened from it? */
export function soundHasPendingAction() { return !!S.pendingAction; }
export function soundOnCard() {
    return S.active && !soundIsGlobal() && isCardView(S.view);
}

/* Back out of the menu to the screen UNDER it, which is the track's bank: on
 * SOUND+CFG / MACROS that is the card (latched) or the resting overview; on any
 * other bank, sound mode closes and that bank is there — its card if bank mode
 * is latched. Never changes the bank or the latch. */
export function soundBackToBank() {
    if (!soundIsGlobal() && S.track === GS.activeTrack && isSoundBank(GS.activeBank)) {
        S.view = soundCardViewFor(GS.activeBank);
        S.touchedIdx = -1;
        S.presetMsg = '';
        S.dirty = true;
        return;
    }
    soundExit();
}

/* The jog's walk between the two cards while the mode is open: a bank step
 * like any other, so it records. The caller saves the sidecar. */
export function soundSetBank(bank) {
    if (!S.active || soundIsGlobal() || S.track < 0 || !isSoundBank(bank)) return;
    S.view = soundCardViewFor(bank);
    GS.activeBank = bank;
    GS.trackActiveBank[S.track] = bank;
    S.touchedIdx = -1;
    S.dirty = true;
}


/* ⭑ ITEM 20 (Josh, 2026-09-05: "Yes, follow into the editor"). A track switch
 * made from INSIDE a module editor lands in the NEW track's editor. The 08-24
 * ruling ("a track switch always LEAVES sound mode") stands for every other
 * screen — the menu, the prompt, a browser, the macros page — because that is
 * where the complaint came from: scrolling tracks from the menu made every
 * track report SOUND + CONFIG. The editor is different: you are comparing two
 * sounds, and being dumped to the sequencer is the wrong answer.
 *
 * "Inside an editor" is VIEW_EDIT (the param-pages grid and the hosted canvas
 * both run under it) or a dive-out the grid still owns (an enum list, a
 * keyboard). Not a global bus: Master/Send FX are not a track's sound. */
export function soundInEditor() {
    return !!(S.active && !soundIsGlobal() &&
              (S.view === VIEW_EDIT || (ppOn && ppOwnsView())));
}
/* The chain component whose editor is up ('synth', 'midi_fx1', 'fx1'..), else
 * null — what the bank map marks as where you are (an editor sits OVER the
 * bank, which stays underneath for Back). */
export function soundEditorComp() { return soundInEditor() && S.comp ? S.comp : null; }

/* The follow itself, route-aware, the same choice tick's reconcile and the
 * `reflavour` action make: a Move-routed track's sound is its bus, a Schwung
 * one's is its chain. A track with NO chain of its own — MIDI out, NONE — has
 * no editor to land in, so its MENU is the destination (item 13's Instrument
 * row, item 14's Instrument + Config); keepPlace is turned off for it, or the
 * retarget would reopen the PARKED chain's editor on a track that is not
 * playing it. Synchronous, on the switch edge: no per-tick read, and the
 * tick's own follow sees track === soundTrack() and stays quiet. */
/* ⭑ FOLLOW FROM ANYWHERE (Josh, 2026-09-05, extending item 20: "tracks should
 * switch under everything except where it just doesn't make any sense, would
 * cause problems, or isn't feasible"). The switch lands on the SAME KIND of
 * screen on the new track, where that track has one:
 *   editor (and its dive-outs: hierarchy menu, file browser, the preset
 *     screens) → the same block's editor; a running audition is KEPT (Josh,
 *     2026-09-05: it is what you are hearing) and becomes the preset record
 *   menu / module browser / slot presets → the menu
 *   CONFIG → the new track's CONFIG (a MIDI track has one, item 14); the LFOs
 *     screen → a Schwung track or a MOVE track (its bus's rack LFOs, Block 5),
 *     else its menu
 *   an LFO editor → the same LFO on the new track (Schwung or Move), else its
 *     menu; its target/param sub-pickers collapse to that LFO
 *   MACROS → MACROS; the K-list and its sub-pickers → the K-list
 *   the bank prompt → the prompt; the Session FX gateway → the gateway (global,
 *     not per track)
 *   an open enum picker → CLOSED without committing, then its parent's rule
 * A Move-routed destination is its bus (soundEnterMove), whatever the source.
 * The whole decision is taken on the switch edge from S.view — no per-tick
 * read — and lands through ONE retarget action plus an optional `then`. */
function followPlan(fromView, route) {
    const v = fromView;
    const chain = route === 0;
    const isEditorish = v === VIEW_EDIT || v === VIEW_MENU || v === VIEW_HELP || v === VIEW_FILE ||
        v === VIEW_PRESET_SRC || v === VIEW_PRESET_LIST || v === VIEW_PRESET_BAKED ||
        v === VIEW_NOEDITOR || (ppOn && ppOwnsView());
    /* ⭑ RULED (Josh, 2026-09-05, after the build-23 pass: "there's too much
     * to account for with all the different track types"): from an EDITOR (or
     * any of its dive-outs) the switch lands on the new track's SOUND MENU, on
     * its INSTRUMENT row — every track kind, every route. No editor reopened,
     * no message screen. `fromEditor` keeps the rule live across a fast burst
     * (followDestOf reads it as VIEW_EDIT), so the last track of a burst lands
     * the same way the first would have. */
    if (isEditorish) return { editor: false, noEditor: false, fromEditor: true, then: { t: 'instrrow' } };
    if (v === VIEW_SLOTCFG) {
        /* ⚠ Only the LFO list lives here now, and only a chain has LFOs — the
         * MIDI-track clause that used to follow the CONFIG list onto the new
         * track went with the door (the rows travel with the menu instead). */
        if (chain) return { editor: false, then: { t: 'slotcfg', which: 'sound' } };
        return { editor: false, then: null };
    }
    if (v === VIEW_LFO || v === VIEW_LFO_TARGET || v === VIEW_LFO_PARAM)
        /* ⭐ A MOVE track has LFOs too now (Block 5) — its bus's rack LFOs — so
         * the same LFO follows onto it exactly as onto a Schwung track. Only a
         * track with no LFOs at all (MIDI, or no instrument) falls back to its
         * menu. Was `chain ?`, which sent a Move track to its menu. */
        return { editor: false, then: (chain || route === 1) ? { t: 'lfo', lfo: S.lfoNum | 0 } : null };
    if (v === VIEW_KNOBS || v === VIEW_KNOBLEGS || v === VIEW_KNOB_TARGET || v === VIEW_KNOB_PARAM)
        return { editor: false, then: { t: 'knobs' } };
    if (v === VIEW_BUSES) return { editor: false, then: { t: 'view', view: VIEW_BUSES } };
    return { editor: false, then: null };            /* menu, browser, slot presets */
}

export function soundFollowTrack(track) {
    /* Dive-outs first: a picker mid-choice closes WITHOUT committing (the
     * switch is not a click), and its parent decides the destination. */
    if (S.view === VIEW_ENUM) closeEnumPicker(false);
    if (S.view === VIEW_PRESET_SRC || S.view === VIEW_PRESET_LIST || S.view === VIEW_PRESET_BAKED)
        keepAudition();
    const route = GS.trackRoute[track];
    const plan = followPlan(effectiveView(), route);
    S.followDest = followDestOf(plan);
    /* S1 INSTRUMENTATION (device, 2026-09-05): the NONE-track and fast-scroll
     * caveats pass in the harness — log the plan and every landing so ONE
     * repro on the device names the path. debug.log only. */
    log('follow: track ' + track + ' route ' + route + ' from view ' + S.view + ' plan ' + JSON.stringify(plan) +
        ' pending ' + (S.pendingAction ? S.pendingAction.t : '-') + ' active ' + S.active);
    /* ⚠ ARRIVING IS NOT A BANK GESTURE (the "silent on return" law, 08-25):
     * a follow must not open the bank display window over the track overview
     * mid-switch, so the stamp the entry paths write is put back afterwards. */
    const stamp = bankDisplayStamp();
    if (route === 1) {
        /* A Move track's sound is its bus: enter it, then land on the same
         * KIND of screen it has — its menu (with CONFIG behind it), its MACROS
         * page, the gateway — or its prompt, which is where soundEnterMove lands. */
        soundEnterMove(track);
        const th = plan.then;
        if (th && th.t === 'view' && (th.view === VIEW_MACROS || th.view === VIEW_BUSES || th.view === VIEW_CFGCARD)) S.view = th.view;
        else if (!(th && th.t === 'view' && th.view === VIEW_PROMPT)) {
            soundShowMenu();
            if (th && th.t === 'slotcfg' && th.which === 'config') S.pendingAction = th;
            /* From an editor: the Instrument row, queued behind the bus entry's
             * own `names` action so it is not overwritten a tick later. */
            if (th && th.t === 'instrrow') S.pendingAction = Object.assign({}, S.pendingAction, { then: th });
        }
        restoreBankDisplay(stamp);
        return;
    }
    /* soundRetarget keeps your place inside a block only when it sees
     * VIEW_EDIT; every other source lands on the menu and `then` takes it on. */
    S.view = plan.editor ? VIEW_EDIT : VIEW_BLOCKS;
    clearBusContext();
    soundRetarget(track, slotIndex(track));
    if (plan.then) S.pendingAction = Object.assign({}, S.pendingAction, { then: plan.then });
    restoreBankDisplay(stamp);
}

/* The words of the no-editor screen, from the track's route. */
export function noEditorWords(track) {
    const r = GS.trackRoute[track];
    return r === 1 ? 'Move track' : r === 2 ? 'MIDI track' : 'this track';
}

/* Read-only, for tests: where a follow landed. */
export function soundFollowStateForTest() {
    return { view: S.view, lfoNum: S.lfoNum | 0,
             enumPick: S.enumPick ? S.enumPick.label : null };
}

export function soundRetarget(track, slot) {
    /* ⚠⚠ BEFORE the slot moves — see wavEditCloseIfOpen. The wave editor holds
     * a component and reads/writes against S.slot, so leaving it open across a
     * retarget lands an edit on a track the user never opened.
     *
     * ⚠ NOT ON A SESSION BUS. That path returns a few lines below WITHOUT
     * moving `S.slot` or `S.comp` — its whole point is to leave the view alone
     * — so there is no cross-track edit to prevent, and closing anyway tore the
     * waveform down for nothing on EVERY track press while a session send was
     * being edited. The guard is the same condition as that return, read here
     * because `S.bus` cannot change in between. */
    if (!(S.bus && S.bus.kind === 'global')) wavEditCloseIfOpen();
    if (!(S.bus && S.bus.kind === 'global')) canvasCloseIfOpen();
    S.gmac = false;            /* a retarget is a TRACK's context, never the global page */
    if (!(S.bus && S.bus.kind === 'global')) chainCloseIfOpen();
    flushForRetarget();

    S.track = track;
    /* A SESSION bus is global — following the active track must not drag its
     * editing context off slot 0. Remember where to return and leave the view
     * alone. A MOVE bus is the opposite: it belongs to the track we are leaving,
     * so it must be dropped or the new track's chain would render underneath the
     * old track's Move header. */
    if (S.bus && S.bus.kind === 'global') { S.dirty = true; return; }
    const leftMoveBus = !!S.bus;
    /* WHERE you were, read before anything below moves it.
     *
     * "Keep your place" only ever meant something for one case: you were INSIDE
     * a block's editor, and the reason to switch tracks mid-edit is to compare
     * the same block across two of them. From anywhere else — the picker, slot
     * settings, a preset list — there is no place inside a block to keep, and
     * reopening one drops you a level DEEPER than you were.
     *
     * That distinction was missing: chain -> chain reopened the block whenever
     * the new track had one loaded, so switching from the picker landed on the
     * synth canvas while the same switch off a Move bus landed on the picker.
     * Josh caught the asymmetry on hardware, 2026-08-11. Cross-flavour is
     * always the picker anyway — the rows are not the same rows. */
    /* ⚠ A retarget collapses deep screens to the root — but if you were on the
     * BANK'S PROMPT it must leave you there. Switching tracks is not asking for
     * the menu, and promoting the prompt into it on every track step is the
     * other half of the same bug. */
    const wasPrompt = S.view === VIEW_PROMPT, wasMacros = S.view === VIEW_MACROS, wasCfg = S.view === VIEW_CFGCARD;
    const keepPlace = !leftMoveBus && S.view === VIEW_EDIT;
    if (leftMoveBus) {
        /* Leaving a Move bus: nothing about WHERE you were transfers, because
         * the rows aren't the same rows. Land on the new track's picker, on its
         * synth — not on an fx index that meant a bus insert a moment ago. */
        clearBusContext();
        S.view = wasMacros ? VIEW_MACROS : wasPrompt ? VIEW_PROMPT : wasCfg ? VIEW_CFGCARD : VIEW_BLOCKS;
        S.pickRow = 0; S.pickLandHome = true;
        S.comp = 'synth';
        S.blockIdx = 1;
    }
    S.slot = slot;
    /* ⚠ SYNC to the physical key, do not assume it is up. Clearing this on a
     * retarget made Shift+jog a ONE-SHOT: stepping a track retargets, the
     * retarget forgot Shift was still down, and the next turn was read as an
     * unshifted jog that moved the cursor instead of the track. Shift is a
     * physical state — a stale copy is wrong, not safe. davebox tracks it
     * globally (soundOnCC passes the CC through for exactly that reason). */
    S.shiftHeld = GS.shiftHeld === true;
    S.touchedIdx = -1;
    S.turnedSinceTouch = false;
    resetKnobAsn();
    /* Everything below described the PREVIOUS module: an audition baseline, a
     * name cache, a half-open dialog, a browser position. None of it transfers. */
    S.origState = null;
    S.previewIdx = -1;
    S.previewAt = -1;
    S.confirmDel = false;
    dropBakedNames();
    /* ⚠ A DROP, deliberately, not `leaveFileBrowser()`: `S.slot` moved a few
     * lines above, so a restore issued here would write into the NEW track. The
     * audition was already put back by `wavEditCloseIfOpen` at the top of this
     * function, while the addressing was still the old track's. */
    S.fileState = null;
    S.menuStack = [];
    S.menuKey = null;
    S.menuChild = -1;
    S.modes = null;
    S.modeParam = '';
    S.menuRowsCache = [];
    S.menuEditing = false;
    S.banks = [];
    S.banksDeferred = false;
    S.sections = [];
    S.bankIdx = 0;
    S.moduleId = '';
    /* The declaration belongs to the module we are leaving. Re-derived by the
     * discovery this retarget queues; until then there is nothing to vouch to,
     * and a stale spec would aim a write at the NEW slot using the OLD module's
     * key — the silent kind of wrong. */
    S.livePress = null;
    S.padVouch = false;
    S.padWatchUntil = -1;
    S.padVouchTries = 0;
    S.pollCursor = -1;
    S.blockNames = [];
    S.presetMsg = '';
    S.pendingDiscover = 0;
    S.pendingAction = { t: 'retarget', picker: !keepPlace };
    /* The pending level already landed in flushForRetarget, against the context
     * it was turned in. The claim itself stays up — we're still in sound mode. */
    flushVolumeSave();
    /* Coming FROM a Move bus the claim is down — soundEnterMove released it,
     * because a Move bus has no slot level for the knob to mean. Re-claim it
     * here or the master knob would silently stop being this chain's level for
     * the rest of the session. claimVolume also reads the new level. */
    if (leftMoveBus) claimVolume(slot);
    else {
        S.volLevel = readSlotVolume(slot);
        S.volShownUntil = -1;
    }
    S.dirty = true;
    log('retarget: track ' + track + ' slot ' + slot + ' comp ' + S.comp);
}

/* Everything that only means something inside a bus. Cleared on both edges —
 * leaving sound mode and entering a track — so neither direction can inherit it. */
function clearBusContext() {
    S.bus = null;
    S.gmac = false;             /* the global macros are a session context too */
    S.mfxDoor = null;
    S.busIdx = 0;
    S.busLevelEditing = false;
    S.busLevelDirty = false;
}

/* Where you land, in one place, because there are three different answers and
 * they used to be spread across the call sites:
 *
 *   soundExit()                — a deliberate CLOSE: the bank you CAME FROM.
 *                                Back, Shift+Note/Session, a view change, co-run
 *                                taking the OLED.
 *                                ⚠⚠ SUPERSEDED 2026-08-26. This used to land on
 *                                the track's DEFAULT bank, per Josh 2026-08-25:
 *                                "back inside a bank should always go to the
 *                                default bank." He RETIRED that on 2026-08-26 —
 *                                "we can get rid of the back goes to default
 *                                bank entirely" — after living with the gesture
 *                                return, which lands you where you pressed. Two
 *                                ways out that disagreed about where "out" is
 *                                was the thing that felt wrong; now there is one
 *                                answer everywhere: you go back where you came
 *                                from. Do not reinstate BANK_DEFAULT here.
 *   soundExit({landOn: n})     — an explicit destination: the JOG's top-edge
 *                                left turn, and the gesture return. Same law as
 *                                the default above, just named outright.
 *   soundExit({leaving: true}) — going somewhere the track comes WITH us from
 *                                (the track switch). The outgoing track STAYS
 *                                recorded on this bank, so returning returns
 *                                here.
 */
export function soundExit() {
    /* S1 INSTRUMENTATION: "a fast scroll can dump you to the track overview" —
     * name who closed sound mode. debug.log only; exits are rare. */
    log('exit: view ' + S.view + ' track ' + S.track + ' from ' +
        String(new Error().stack || '').split('\n').slice(2, 5).map((l) => l.trim()).join(' | '));
    /* A macro knob still under the hand: its release will not reach us, so it
     * is let go here - its gesture ends, and a bend goes back to center. */
    if (macrosActive() && S.touchedIdx >= 0) macroTouch(S.touchedIdx, false);
    pbSpringFinish();
    wavEditCloseIfOpen();
    canvasCloseIfOpen();      /* nothing may outlive sound mode itself */
    chainCloseIfOpen();
    S.help = null;
    /* …INCLUDING the MACROS-clear confirm, which is about a bank that only exists
     * while this mode is open. It draws over everything, so an exit that left it
     * standing would paint it on the track overview with no way to dismiss it. */
    macroClearConfirmReset();
    /* Any exit at all spends the gesture crumb. A crumb that outlives its screen
     * is how a return point goes stale and lands you somewhere you never were —
     * see the note on genReturn in ui_state. */
    GS.genReturn = null;
    S.knobPickFor = null;
    /* Give the edit CCs back to Move FIRST. Everything below can throw or take a
     * slow path, and a stranded claim silently steals the user's native Undo. */
    reconcileEditCcClaim(true);
    /* The keyboard is modal and driven ONLY by soundOnMidiRaw, which gates on
     * S.active — so leaving with it open would strand it: still "active", never
     * fed another message, never drawn. Close it first. */
    if (isTextEntryActive()) closeTextEntry();
    releaseVolume();
    /* Slot edits are FLUSHED on the way out, not dropped like in-flight module
     * writes: a send you just dialled should survive leaving sound mode, and
     * each carries its own slot so landing them late is still correct. */
    for (const w of S.pendingSlotWrites) {
        engineSetSlotParam(w.slot, w.key, w.int ? String(w.val) : lvWire(w.key, w.val));
    }
    S.pendingSlotWrites.length = 0;
    if (S.slotCfgDirty) { S.slotCfgDirty = false; engineSaveState(); }
    /* Component writes are flushed too, not dropped. They were dropped back when
     * the only thing in this queue was a param edit mid-turn; a send's RETURN
     * level rides the same queue now, and leaving the screen is exactly when you
     * would expect the value you just dialled to stick. Each carries its own
     * slot and comp, so landing them here is correct, not merely tidy. */
    for (const w of S.pendingWrites) engineSet(w.slot, w.comp, w.key, w.val);
    S.pendingWrites.length = 0;
    /* Exit-flush is UNVERIFIED — soundTick stops running, so in-flight
     * entries could never be checked. Accepted residual risk of the
     * fire-and-forget mailbox on the way out. */
    S.inflight.length = 0;
    /* ⚠ The editor must be told, not just stopped being drawn: its exit is
     * where the knob-ring LEDs are handed back (shadow_restore_knob_leds +
     * both LED cache invalidations). Leaving sound mode without it strands the
     * rings lit — the same class as the 08-26 linger, which was a missed
     * teardown rather than a painter bug. Asked of the BINDING, not of ppOn: if
     * the two ever disagree the binding's answer is the one that owns the LEDs. */
    if (ppOn || paramPagesActive()) { exitParamPages(); ppOn = false; ppEditLatched.clear(); }
    /* ⚠ The editor's navigation crumbs die with the session. A stale one would
     * swallow a Back or retrace to a screen from a previous visit — the failure
     * this whole pass was about, arriving by a different door. */
    ppAteBackPress = false; ppDivedOut = false; ppErrandView = null; wavErrand = false;
    ppFileErrand = false;
    ppSuppressOnce = false; ppRestorePage = null;
    chainReturn = null;
    if (S.busLevelDirty) engineSaveState();
    S.active = false;
    /* ⭑ An exit NEVER touches the bank (2026-09-24): sound mode does not own it.
     * Whatever bank the track is on — SOUND+CFG included — it is still on. */
    clearBusContext();
    S.pendingAction = null;
    S.followDest = null;
    S.pendingDiscover = 0;
    /* An in-flight vouch is DROPPED, not flushed. Its whole meaning is "focus
     * the pad I am looking at right now", and we are no longer looking. */
    S.padVouch = false;
    S.padWatchUntil = -1;
    S.padVouchTries = 0;
    S.pollCursor = -1;
    S.levelSeededFor = '';     /* every door back in reads the levels again (see soundEnter) */
    S.dirty = true;
    log('exit');
}

/* Which module each block holds — drives the picker and the empty-block flow. */
function refreshBlockNames() {
    mfxDoorReturn();
    if (!S.bus) probeCaps();
    buildPickRows();
    /* Names and bypass are read per ROW, so a bus context reads its own four
     * components rather than the track's six. A bus reports a DSP PATH where a
     * chain slot reports a module id — show the basename, which is the module
     * directory and reads the same as the id would. */
    for (const r of S.pickRows) {
        if (r.kind === 'buslevel') {
            /* A bus level addresses a component (`move_fx:N`); a SLOT level is
             * in the slot: namespace and has no component. One row kind, two
             * backing stores — see SLOT_LEVELS. */
            const raw = parseFloat(r.spec.slot
                ? engineGetSlotParam(S.slot, r.spec.key)
                : engineGet(S.slot, r.spec.comp, r.spec.key));
            /* Unity is the right fallback for a level that passes signal
             * through (a return, a strip volume) but NOT for a send: an
             * unreadable send would come up fully open into a bus. */
            const passThrough = !r.spec.toggle &&
                                r.spec.key !== 'send_a' && r.spec.key !== 'send_b';
            r.val = isFinite(raw) ? raw : (passThrough ? 1 : 0);
            continue;
        }
        if (r.kind === 'trackto') {
            /* The generator's id, read HERE so the row can show it without a
             * round-trip per frame. Only a Schwung track has one. */
            r.gen = (!S.bus && GS.trackRoute[S.track] === 0)
                ? moduleIdOf(engineLoadedModule(S.slot, 'synth')) : '';
            continue;
        }
        if (r.kind !== 'block') continue;
        r.name = moduleIdOf(engineLoadedModule(rowSlot(r.comp), r.comp));
        r.bypassed = engineGet(rowSlot(r.comp), r.comp, 'bypassed') === '1' ? 1 : 0;
    }
}

/* ---- slot level on the master knob ----
 *
 * Plain Volume, for the whole of sound mode. Shift+Volume was the obvious
 * gesture and is unavailable: the host reserves Shift+Vol as its shadow-UI
 * entry prefix (Settings / Tools), and the shim eats it before a module sees
 * it. Claiming the knob outright avoids the collision and needs no modifier.
 *
 * The claim is what stops Move ALSO moving its master level and covering the
 * screen with its own volume overlay — CC 79 and touch note 8 are passed to
 * Move unconditionally otherwise, ahead of and independent of the module's
 * button_passthrough list, so there is no module.json way to opt out. */
/* WHAT the volume knob moves, in the one place both flavours agree on it.
 *
 * In sound mode plain Volume means "the level of the thing on this screen", and
 * both answers are now the same KIND of thing: for a chain that is the slot's
 * output (`slot:volume`, via SLOT_LEVEL_KEY), for a Move bus the bus strip's own
 * Volume. Two families, one mixer position, one ceiling (SLOT_LEVEL_MAX).
 *
 * ⚠ Returning null here is NOT an option, and getting this wrong is exactly the
 * bug Josh found: with the Move flavour excluded from soundIsGlobal(), the CC 79
 * branch still consumed the turn and wrote the SLOT level key against S.slot,
 * which a Move bus pins to 0 — so turning the knob moved a DIFFERENT track's
 * chain level, while Move (claim released) moved its master underneath. */
/* ---- the SOUND + CONFIG bank's knobs: the mixer levels ---------------------
 *
 * ⭑RULED (Josh, 2026-09-02): the bank is a real knob bank and its knobs are
 * the track's levels — both routes alike — on the bank page and on the sound
 * menu's non-editor screens; the jog-click still enters the menu. They are
 * ordinary automatable parameters (`slot:` / `move_fx:N:` keys), so a turn
 * goes through the automation owner exactly as an editor knob does: a held
 * step makes it a lock, Record makes it a take, a plain turn is a plain turn.
 * The chain's per-knob ASSIGNMENT layer that used to own these knobs on the
 * list screens moves to the MACROS bank (next in the plan). */
const LEVEL_KNOB_SPECS = [
    { key: 'volume',       label: 'Vol',  name: 'Volume',       widget: 'vbar',   def: 1.0, max: SLOT_LEVEL_MAX, units: 200, fmt: VOL_FMT, fader: true },
    { key: 'pan',          label: 'Pan',  name: 'Pan',          widget: 'arcbip', def: 0.5, max: 1.0,            units: 200, fmt: PAN_FMT },
    { key: 'send_a',       label: 'SndA', name: 'Send A',       widget: 'arc',    def: 0.0, max: 1.0,            units: 100, fmt: PCT_FMT },
    { key: 'send_b',       label: 'SndB', name: 'Send B',       widget: 'arc',    def: 0.0, max: 1.0,            units: 100, fmt: PCT_FMT },
    /* ⚠ OFF THE PAGE (Josh, 2026-09-03): a macro target only. K5 on the
     * SOUND + CONFIG card is blank, and the bottom row carries the door. */
    { key: 'synth_volume', label: 'ModL', name: 'Module Level', widget: 'vbar',   def: 1.0, max: SLOT_LEVEL_MAX, units: 200, fmt: GAIN_FMT, slotOnly: true, macroOnly: true },
    /* MIX page 2 — THE CHANNEL STRIP (ui_strip.mjs): K1 Low, K2 Mid, K3 Freq,
     * K4 High, K5 Comp. Signed (the EQ gains), stepped on their own grid, and
     * read from the host in ONE `strip` read. Indices 5..9; `knob` is the
     * knob on page 2. */
    ...STRIP_SPECS.map((sp, k) => Object.assign({}, sp, { strip: true, page: 1, knob: k })),
];
for (const m of LEVEL_KNOB_SPECS) if (m.step === undefined) m.step = m.max / m.units;
const STRIP_BASE = LEVEL_KNOB_SPECS.findIndex((m) => m.strip);
/* The EQ curve card: up while an EQ knob is touched, and for a moment after
 * a turn or the release. */
const STRIP_CARD_LINGER_MS = 700;
const STRIP_GR_TICKS = 8;              /* one comp_gr read per this many ticks (~12 a second) */
/* The EQ knob the curve card is for, or null: MIX page 2's card on screen, an
 * EQ knob in hand or just turned / released. */
function stripCardKey() {
    if (S.mixPage !== 1 || !mixPagingHere()) return null;
    const li = levelIdxForKnob(S.touchedIdx);
    const m = li >= 0 ? LEVEL_KNOB_SPECS[li] : null;
    if (m && m.strip && isStripEqKey(m.key)) return m.key;
    return (S.stripTurnKey && nowMs() - S.stripTurnAt < STRIP_CARD_LINGER_MS) ? S.stripTurnKey : null;
}
function stripVals() {
    const v = {};
    for (let i = STRIP_BASE; i < LEVEL_KNOB_SPECS.length; i++) v[LEVEL_KNOB_SPECS[i].key] = S.levelVals[i];
    return v;
}
/* Tick: the comp's gain reduction for its dot (MIX page 2 on screen, the comp
 * on — one read every STRIP_GR_TICKS), and the curve card's window closing. */
let _stripCardWas = null;
function stripTick() {
    const k = stripCardKey();
    if (k !== _stripCardWas) { _stripCardWas = k; S.dirty = true; }
    const on = S.mixPage === 1 && mixPagingHere() && bankCardShown() && S.levelVals[STRIP_BASE + 4] > 0;
    if (!on) { if (S.levelGr) { S.levelGr = 0; S.dirty = true; } return; }
    if (++S.levelGrTick < STRIP_GR_TICKS) return;
    S.levelGrTick = 0;
    const comp = levelComp();
    const raw = parseFloat(comp === 'slot' ? engineGetSlotParam(S.slot, 'comp_gr') : engineGet(S.slot, comp, 'comp_gr'));
    const gr = isFinite(raw) ? Math.min(0, Math.round(raw * 4) / 4) : 0;
    if (gr !== S.levelGr) { S.levelGr = gr; S.dirty = true; }
}
const levelMin = (m) => (m && m.min !== undefined) ? m.min : 0;
/* The level spec index under knob k on MIX's current page, or -1. */
/* MIX's page as the knobs see it: the card's page on the card; the menu's
 * screens keep the levels (page 1). */
function mixPageNow() { return S.view === VIEW_PROMPT ? S.mixPage : 0; }
function levelIdxForKnob(k) {
    if (mixPageNow() === 1) return (k >= 0 && k < STRIP_SPECS.length) ? STRIP_BASE + k : -1;
    return (k >= 0 && k < STRIP_BASE && !(LEVEL_KNOB_SPECS[k] || {}).page) ? k : -1;
}
/* THE JOG TURNS MIX'S PAGE (the levels, the channel strip). Two callers:
 * sound mode's own CC handler (the card latched open, sound mode steering) and
 * davebox's jog handler — at REST on MIX (sound mode open, the card peeking on
 * a touch) only the knobs reach sound mode and the jog stays davebox's
 * (ui.js), so a turn there is offered here. True when it was MIX's. */
export function soundMixJog(delta) {
    if (!S.active || soundIsGlobal() || S.track !== GS.activeTrack || !mixPagingHere() || GS.heldStep >= 0) return false;
    const p = delta > 0 ? 1 : delta < 0 ? 0 : S.mixPage;
    if (p !== S.mixPage) { S.mixPage = p; S.levelGr = 0; S.dirty = true; forceRedraw(); }
    armBankDisplay();
    return true;
}
/* MIX's header right: the track and instrument, then the page as "n/N" (the
 * audio editors' mark). */
function mixHeaderRight() {
    const r = bankHeaderRight(false);
    return mixPagingHere() ? (r ? r + ' ' : '') + (S.mixPage + 1) + '/2' : r;
}
/* Is MIX on this screen, so the jog turns its page? (the card, a track's
 * levels — not a MIDI track's mix, not MACROS) */
function mixPagingHere() {
    return S.view === VIEW_PROMPT && levelsActive() && !midiTrack();
}
/* A level's value as its knob prints it (dB, L/R, %), for a lane drawn
 * elsewhere (the Screen view's AUTOMATION lanes); null for any other key. */
export function soundLevelValueText(key, v) {
    const m = LEVEL_KNOB_SPECS.find((x) => x.key === key);
    return m && isFinite(v) ? String(m.fmt(v)) : null;
}

/* Where the levels live for the current context: a chain slot addresses
 * `slot:<key>`, a Move bus `move_fx:N:<key>` (no Module Level there). */
function levelComp() {
    if (S.bus && S.bus.kind === 'move') return S.bus.prefix.slice(0, -1);
    return 'slot';
}
function levelKnobSpec(idx) {
    const m = LEVEL_KNOB_SPECS[idx];
    if (!m) return null;
    if (m.slotOnly && levelComp() !== 'slot') return null;
    return m;
}
/* The levels ON THE PAGE (the SOUND + CONFIG card and the menu screens): the
 * four that are not macro-only. */
function levelPageSpec(idx) {
    const m = levelKnobSpec(idx);
    return (m && !m.macroOnly) ? m : null;
}
/* The knobs are the levels on every sound-mode screen that is NOT the module
 * editor — the bank card, the block list, the settings — for a track (a global
 * bus has no track and keeps its own rows). */
function levelsActive() {
    return !!(S.active && S.view !== VIEW_EDIT && !soundIsGlobal() && !macrosActive() && !midiTrack() && !onConfigBank());
}
/* The CONFIG bank has NO knobs (Josh, 2026-09-26: "no knobs"): on its card and
 * in the menu entered from it, the levels (and a MIDI track's mix) are off.
 * Keyed on the BANK, not the view: the menu opened by Shift+Note from another
 * bank keeps the level knobs it always had. */
function onConfigBank() {
    return !soundIsGlobal() && S.track >= 0 && S.track === GS.activeTrack && GS.activeBank === BANK_CONFIG;
}

/* ── A MIDI TRACK'S SOUND + CONFIG CARD (spec §2b): the standard controllers
 * and the clip's Program / Bank. No chain, no levels. K1 Expression, K2 Pan,
 * K3 Mod, K4 Sustain (a switch); K5 Program, K6 Bank MSB, K7 Bank LSB — per
 * CLIP, `--` = unset, sent on launch and when changed (tN_cC_program…). The
 * CC knobs are automation targets like a macro's. */
const MIDI_MIX_SPECS = [
    { target: 'cc:11', label: 'Expr',  name: 'Expression' },
    { target: 'cc:10', label: 'Pan',   name: 'Pan', widget: 'arcbip' },
    { target: 'cc:1',  label: 'Mod',   name: 'Mod Wheel' },
    { target: 'cc:64', label: 'Sust',  name: 'Sustain', widget: 'pill' },
    { clip: 0, key: 'program',  label: 'Prog',  name: 'Program' },
    { clip: 1, key: 'bank_msb', label: 'BkMSB', name: 'Bank MSB' },
    { clip: 2, key: 'bank_lsb', label: 'BkLSB', name: 'Bank LSB' },
    null,
];
function midiTrack() { return !!(S.active && !soundIsGlobal() && S.track >= 0 && GS.trackRoute[S.track] === 2); }
function midiMixActive() { return midiTrack() && S.view !== VIEW_EDIT && !macrosActive() && !onConfigBank(); }
function midiCellFor(target, v, spec) {
    const cell = { label: (spec && spec.label) || midiTargetShort(target),
                   name: ((spec && spec.name) || midiTargetName(target)).toUpperCase(),
                   text: target === 'pb' ? pbText(v) : String(v) };
    const w = spec && spec.widget;
    if (target === 'pb') { cell.kind = 'arcbip'; cell.signed = Math.max(-1, Math.min(1, (v - PB_CENTRE) / PB_CENTRE)); }
    else if (w === 'pill') { cell.kind = 'pill'; cell.norm = v >= 64 ? 1 : 0; cell.text = v >= 64 ? 'ON' : 'OFF'; }
    else if (w === 'arcbip') { cell.kind = 'arcbip'; cell.signed = Math.max(-1, Math.min(1, (v - 64) / 64)); }
    else { cell.kind = 'arc'; cell.norm = Math.max(0, Math.min(1, v / 127)); }
    return cell;
}
function midiMixCells() {
    const t = S.track, c = effectiveClip(t);
    const cells = [];
    cells.focusIdx = -1;
    const focus = t === GS.activeTrack ? autoLaneFocus() : null;
    for (let i = 0; i < 8; i++) {
        const sp = MIDI_MIX_SPECS[i];
        if (!sp) { cells.push({ kind: 'blank', label: '' }); continue; }
        if (sp.target) {
            const fo = focus && focus.target === sp.target;
            const hv = t === GS.activeTrack ? autoHeldValue(sp.target) : null;
            const fv = hv ? parseInt(hv.wire, 10) : NaN;
            if (fo && isFinite(fv)) cells.focusIdx = i;
            const cell = midiCellFor(sp.target, isFinite(fv) ? fv : midiVal(t, sp.target), sp);
            if (fo) cell.lock = true;
            const st = automationStateFor(t, c, sp.target);
            if (st) cell.auto = st.active ? 'auto' : 'auto-off';
            cells.push(cell);
        } else {
            const p = GS.clipProgram[t][c][sp.clip];
            cells.push({ kind: 'valsq', label: sp.label, name: sp.name.toUpperCase(), text: p < 0 ? '--' : String(p) });
        }
    }
    return cells;
}
function onMidiMixTurn(idx, delta) {
    const sp = MIDI_MIX_SPECS[idx];
    if (!sp) return;
    const t = S.track, c = effectiveClip(t);
    if (sp.target) {
        const cur = midiVal(t, sp.target);
        let nv;
        if (sp.widget === 'pill') nv = delta > 0 ? 127 : 0;          /* a switch */
        else nv = Math.max(0, Math.min(127, cur + delta));
        if (nv !== cur) { midiSendValue(t, sp.target, nv, cur, true); S.dirty = true; }
        return;
    }
    const cur = GS.clipProgram[t][c][sp.clip];
    const nv = Math.max(-1, Math.min(127, cur + delta));
    if (nv === cur) return;
    GS.clipProgram[t][c][sp.clip] = nv;
    host_module_set_param('t' + t + '_c' + c + '_' + sp.key, String(nv));
    S.midiValsDirty = true;
    S.dirty = true;
}
function levelFullKey(idx) { return levelComp() + ':' + LEVEL_KNOB_SPECS[idx].key; }
function levelSeedKey() { return S.slot + '/' + (S.bus ? S.bus.id : 'slot'); }
/* Tick only: reads the engine. Once per context. */
function levelSeedIfNeeded() {
    if (S.gmac) return;                               /* its levels are its legs' (S.gLevels) */
    if (!levelsActive() && !macrosActive()) return;   /* a level MACRO shares the cache */
    const k = levelSeedKey();
    if (S.levelSeededFor === k) return;
    const comp = levelComp();
    let strip = null;                  /* the channel strip: all five in ONE read */
    for (let i = 0; i < LEVEL_KNOB_SPECS.length; i++) {
        const m = levelKnobSpec(i);
        if (!m) { S.levelVals[i] = LEVEL_KNOB_SPECS[i].def; continue; }
        if (m.strip) {
            if (!strip) strip = stripParseWire(comp === 'slot' ? engineGetSlotParam(S.slot, 'strip') : engineGet(S.slot, comp, 'strip'));
            S.levelVals[i] = strip[m.key];
            continue;
        }
        const raw = parseFloat(comp === 'slot' ? engineGetSlotParam(S.slot, m.key) : engineGet(S.slot, comp, m.key));
        S.levelVals[i] = (isFinite(raw) && raw >= 0) ? raw : m.def;
    }
    S.levelSeededFor = k;
    S.levelPending = 0;
}
/* Put captured level values back and let the tick push them, exactly as a knob
 * turn does (the cache plus the pending bit). Deliberately NOT automationParamEdit:
 * an undo restores a value, it does not record a move.
 * ⚠ Only when that slot is still the one showing — S.levelVals is the CURRENT
 * context's cache, so writing it for another slot would corrupt the screen and push
 * the wrong slot's levels. An undo after navigating away restores nothing rather
 * than something wrong; stated so the limit is deliberate. */
function levelApplyValues(slot, vals) {
    if (slot !== S.slot || S.gmac) return;
    for (let i = 0; i < LEVEL_KNOB_SPECS.length; i++) {
        if (!levelPageSpec(i)) continue;
        if (S.levelVals[i] === vals[i]) continue;
        S.levelVals[i] = vals[i];
        S.levelPending |= (1 << i);
        S.levelDirtySave = true;
    }
    S.dirty = true;
}

/* One turn of a level: its next value from `prev`, within `bounds` when a
 * macro leg's range sets them. */
function levelStep(m, prev, delta, bounds) {
    /* ⭑ Volume steps on the FADER LAW, keeping its 200-unit throw. Pan and the
     * sends step on THE PAGE LAW (Josh, 2026-09-13: the mixer elements besides
     * volume feel like the module editor's knobs) — 0.5 % of the range a
     * detent, Shift a tenth of that. */
    /* The channel strip steps on its own grid (0.5 dB a detent, Shift a
     * fifth; the gains stop at 0 dB on the way across — ui_strip). */
    let v = m.strip ? stripStep(m, prev, delta, S.shiftHeld)
          : m.fader ? faderStep(prev, delta, m.units)
                    : prev + delta * pageFloatStep(0, m.max) * (S.shiftHeld ? PAGE_KNOB.fine : 1);
    if (v < levelMin(m)) v = levelMin(m);
    if (v > m.max) v = m.max;
    /* A macro leg's range, when one is set (ui_sound's legBounds). */
    if (bounds) v = Math.max(bounds[0], Math.min(bounds[1], v));
    /* ⚠ A fader value is NOT rounded to three decimals — faderTravelToGain has
     * already snapped it to 0.1 dB, and 0.001 of gain is 6 dB at the bottom. */
    return m.fader ? v : Math.round(v * 1000) / 1000;
}
/* MIDI handler: cache + queue + the automation owner. */
function onLevelTurn(idx, delta, bounds) {
    const m = levelKnobSpec(idx);
    if (!m) return;
    const prev = S.levelVals[idx], v = levelStep(m, prev, delta, bounds);
    if (m.strip && isStripEqKey(m.key)) { S.stripTurnAt = nowMs(); S.stripTurnKey = m.key; }
    if (v === prev) return;
    S.levelVals[idx] = v;
    if (m.key === 'volume') volumeMirror(v, 'level');
    S.levelPending |= (1 << idx);
    S.levelDirtySave = true;
    automationParamEdit(S.track, effectiveClip(S.track), S.slot, levelFullKey(idx), lvWire(m.key, v), lvWire(m.key, prev));
    S.dirty = true;
}
/* Re-read ONE level from the engine into the cache (the automation moves
 * it under playback). False when unchanged or not on this route. */
function levelPollOne(li) {
    const m = levelKnobSpec(li);
    if (!m) return false;
    const comp = levelComp();
    const raw = parseFloat(comp === 'slot' ? engineGetSlotParam(S.slot, m.key) : engineGet(S.slot, comp, m.key));
    if (!isFinite(raw) || raw < levelMin(m)) return false;
    const v = Math.round(raw * 1000) / 1000;
    if (v === S.levelVals[li]) return false;
    S.levelVals[li] = v;
    return true;
}
/* The SOUND + CONFIG card's levels under playback: one re-read per tick,
 * round-robin, the knob under the hand excepted — so an automated level's
 * fader moves like a macro's does. Only while the transport runs and the
 * card is the screen (the page draws nothing else that changes). */
function levelPollTick() {
    if (!levelsActive() || S.view !== VIEW_PROMPT || !GS.playing || S.levelPending) return;
    for (let n = 0; n < LEVEL_KNOB_SPECS.length; n++) {
        const li = (S.levelPoll + n) % LEVEL_KNOB_SPECS.length;
        /* the page on screen only; the knob under the hand excepted */
        if (!levelPageSpec(li) || (LEVEL_KNOB_SPECS[li].page | 0) !== mixPageNow() || li === levelIdxForKnob(S.touchedIdx)) continue;
        if (levelPollOne(li)) S.dirty = true;
        S.levelPoll = li + 1;
        break;
    }
}
/* Tick: the writes, then keep any on-screen level row in step. */
function drainLevelWrites() {
    if (S.gLevelPending.size) drainGlobalLevels();
    if (!S.levelPending) return;
    const comp = levelComp();
    for (let i = 0; i < LEVEL_KNOB_SPECS.length; i++) {
        if (!(S.levelPending & (1 << i))) continue;
        const m = LEVEL_KNOB_SPECS[i];
        const v = lvWire(m.key, S.levelVals[i]);
        if (comp === 'slot') engineSetSlotParam(S.slot, m.key, v);
        else engineSet(S.slot, comp, m.key, v);
        const row = S.pickRows.find(r => r.kind === 'buslevel' && r.spec && r.spec.key === m.key);
        if (row) row.val = S.levelVals[i];
    }
    S.levelPending = 0;
    S.dirty = true;
}
function flushLevelSave() {
    if (!S.levelDirtySave) return;
    S.levelDirtySave = false;
    engineSaveState();
}
/* The bank card's cells: the five levels with their values and, when the
 * parameter is automated in this clip, the circle (filled = active, empty =
 * deactivated). K6-K8 are unassigned. */
function levelCells() {
    const t = S.track, c = effectiveClip(t);
    const cells = [];
    cells.focusIdx = -1;
    const focus = t === GS.activeTrack ? autoLaneFocus() : null;
    for (let k = 0; k < 8; k++) {
        const i = levelIdxForKnob(k);
        const m = i >= 0 ? levelPageSpec(i) : null;
        if (!m) { cells.push({ kind: 'blank', label: '' }); continue; }
        const tg = S.slot + ':' + levelFullKey(i);
        /* The lane a jump came from is marked; while a step is held, every
         * level with a lane shows what it plays there (autoHeldValue). */
        const fo = focus && focus.target === tg;
        const hv = t === GS.activeTrack ? autoHeldValue(tg) : null;
        const fv = hv ? parseFloat(hv.wire) : NaN;
        const v = isFinite(fv) ? fv : S.levelVals[i];
        if (fo && isFinite(fv)) cells.focusIdx = k;
        const st = automationStateFor(t, c, tg);
        let cell;
        if (m.strip) cell = stripCell(m, v, S.levelGr);   /* the comp's dot rides its arc */
        else {
            cell = { label: m.label, name: m.name, text: m.fmt(v) };
            if (m.widget === 'arcbip') { cell.kind = 'arcbip'; cell.signed = Math.max(-1, Math.min(1, (v - 0.5) * 2)); }
            else { cell.kind = m.widget;
                   /* A fader's bar shows TRAVEL — see THE FADER LAW in ui_engine. */
                   cell.norm = m.fader ? faderGainToTravel(v) : Math.max(0, Math.min(1, v / m.max)); }
        }
        if (fo) cell.lock = true;
        if (st) cell.auto = st.active ? 'auto' : 'auto-off';
        if (mixSendBus(k)) cell.opens = true;        /* touch + click: the send's effects */
        cells.push(cell);
    }
    return cells;
}
/* MIX: TOUCH Send A or Send B and CLICK = that send's effects, the same place
 * Shift + click on the send row of TRACK CONFIG goes (Josh, 2026-10-01: "touch
 * click send a/b knob support in mix bank and session mixer to jump to
 * respective send effects menu (just like shif+send in track configuration
 * menu)"). The cells wear the corner brackets that say a click works there.
 * Back returns to the MIX card (leaveBus, door 'mix'). */
function mixSendBus(i) {
    if (S.view !== VIEW_PROMPT || midiTrack()) return null;
    const li = levelIdxForKnob(i);
    const m = li >= 0 ? levelPageSpec(li) : null;
    if (!m || (m.key !== 'send_a' && m.key !== 'send_b')) return null;
    return FX_BUSES.find(b => b.id === (m.key === 'send_a' ? 'sendA' : 'sendB')) || null;
}
export function soundMixSendClick(i) {
    const bus = mixSendBus(i);
    if (!bus) return false;
    /* Back lands on the overview: nothing locks a bank page (2026-10-04). */
    S.pendingAction = { t: 'bus', bus: bus, door: { kind: 'mix', slot: S.slot, bus: S.bus } };
    S.dirty = true;
    return true;
}
/* ⭑ A MACRO'S EDITOR from its knob (Josh, 2026-10-04: "macro editor, each knob
 * gets touch+jog to enter that knobs editor"): touch macro k on the MACROS card
 * and click. The door rule is the K-list's (09-04): a macro with a choice made
 * is ENTERED — its legs and ranges — an empty one goes straight to choosing.
 * Back lands on the MACROS card (VIEW_TREE parents) — shown while a knob or the
 * jog is touched, as every bank page is since 2026-10-04. */
export function soundMacroKnobClick(k) {
    if (S.view !== VIEW_MACROS || k < 0 || k >= NUM_KNOBS || (S.track < 0 && !S.gmac)) return false;
    openKnobEditor();
    S.knobIdx = k;
    if (macroLegs(macroMapping(k)).length) openKnobLegs();
    else if (S.gmac) { S.knobLegIdx = -1; queueGmacScope(VIEW_MACROS); }   /* the global picker starts at its scope */
    else { S.knobLegIdx = -1; S.pendingAction = { t: 'knobtarget' }; }   /* probes components — tick only */
    S.dirty = true;
    return true;
}
/* A touched knob's click on a card sound mode owns: MIX's sends, MACROS'
 * editors. False when that knob opens nothing here. */
export function soundKnobCardClick(k) {
    if (S.view === VIEW_PROMPT) return soundMixSendClick(k);
    if (S.view === VIEW_MACROS) return soundMacroKnobClick(k);
    return false;
}

/* The session mixer's twin: from Session View, on its SEND A / SEND B page.
 * Back returns to that page (door 'sessmix'). */
export function soundEnterSendFromSessionMixer(key) {
    const bus = FX_BUSES.find(b => b.id === (key === 'send_a' ? 'sendA' : key === 'send_b' ? 'sendB' : ''));
    if (!bus) return false;
    soundEnterBuses();
    queueBusEntry({ t: 'bus', bus: bus, door: { kind: 'sessmix' } });
    return true;
}

/* A sound bank card's jog pair: JOG STEP under a held step, else HLD BANKS
 * (the map) unless a knob is touched. */
function cardJogHints(knobTouched) {
    return heldStepHints() || (knobTouched ? [] : [['HLD', 'BANKS']]);
}
/* BACK OUT ends a card's row, except under a held step (heldStepHints). */
function withBack(h) { return heldStepHints() ? h : h.concat([['BACK', 'OUT']]); }
function levelCardHints() {
    /* MIX is no door (2026-09-26): a click opens the bank map — or, with a
     * step held, the jog reveals its page (spec §2) — and Back leaves. A
     * touched send knob takes the click to its effects; any other touched
     * knob keeps the map shut, so no CLK pair. */
    const _tk = S.touchedIdx >= 0 ? S.touchedIdx : GS.knobTouched;
    const _sb = _tk >= 0 ? mixSendBus(_tk) : null;
    if (_sb) return [['CLK', _sb.id === 'sendA' ? 'SEND A' : 'SEND B'], ['BACK', 'OUT']];
    /* The jog turns MIX's two pages: JOG PAGE leads, as on every paged screen
     * (Josh, 2026-11-16) — the row holds one pair beside BACK, so HLD BANKS
     * gives way here. A held step's JOG STEP still wins (the hold suspends
     * paging). */
    if (!heldStepHints() && mixPagingHere()) return [['JOG', 'PAGE'], ['BACK', 'OUT']];
    return withBack(cardJogHints(_tk >= 0));
}

function volTarget() {
    if (S.bus && S.bus.kind === 'move') {
        return { comp: S.bus.prefix.slice(0, -1), key: 'volume' };
    }
    return null;                                /* null = the slot's own level */
}

function readSlotVolume(slot) {
    const t = volTarget();
    const raw = t ? engineGet(slot, t.comp, t.key) : engineGetSlotParam(slot, SLOT_LEVEL_KEY);
    const v = parseFloat(raw);
    return (isFinite(v) && v >= 0) ? v : 1;
}

function writeVolLevel(slot, v) {
    const t = volTarget();
    if (t) engineSet(slot, t.comp, t.key, faderWire(v));
    else engineSetSlotParam(slot, SLOT_LEVEL_KEY, faderWire(v));
}

/* ONE VALUE, THREE COPIES. The track / bus volume is held by the level knobs
 * (S.levelVals[0]), by Shift+Volume (S.volLevel) and by the VOLUME row of the
 * menu (its r.val). Each is seeded once and steps from its own copy, so a
 * write through one must tell the other two — or the next turn through
 * another door jumps back to wherever that copy was left. `from` is the
 * writer, which already holds the value. */
function volumeMirror(v, from) {
    if (from !== 'level' && S.levelSeededFor === levelSeedKey() && levelKnobSpec(0)) S.levelVals[0] = v;
    if (from !== 'vol') S.volLevel = v;
    if (from !== 'row') {
        const r = S.pickRows.find(r => r.kind === 'buslevel' && r.spec.key === 'volume');
        if (r) r.val = v;
    }
}

/* ⚠ Renamed in spirit, 2026-08-24: these no longer touch host_vol_block.
 * The knob CLAIM rides the Shift key globally (ui_input_cc's MoveShift
 * handler) — plain volume is Move's main output everywhere now, and
 * Shift+volume is the active track's volume. What remains here is the
 * per-context level cache (seed on entry/retarget) and the save flush. */
function claimVolume(slot) {
    S.volLevel = readSlotVolume(slot);
    S.volShownUntil = -1;
    S.volTouched = false;
    S.volDirtySave = false;
}

function releaseVolume() {
    flushVolumeSave();
    S.volTouched = false;
    S.volShownUntil = -1;
}

/* The host's slot-level setter updates runtime state but never persists, so
 * the write and the SAVE are separate acts. Saving is a synchronous file write,
 * so it happens once when the gesture ends — never per detent. */
function flushVolumeSave() {
    if (!S.volDirtySave) return;
    S.volDirtySave = false;
    engineSaveState();
}

function onVolumeTurn(delta) {
    /* THE FADER LAW, the same throw as Shift+Volume everywhere else — this is
     * that gesture's second owner (see SHIFT_VOL_THROW). */
    let v = faderStep(S.volLevel, delta, SHIFT_VOL_THROW);
    if (v < VOL_MIN) v = VOL_MIN;
    if (v > VOL_MAX) v = VOL_MAX;
    if (v === S.volLevel) return;
    S.volLevel = v;
    volumeMirror(v, 'vol');
    S.volDirtySave = true;
    S.volShownUntil = nowMs() + VOL_SHOW_MS;
    /* Queued, NOT written here — this runs in the MIDI handler and
     * engineSetSlotParam is a synchronous SHM round-trip. A single flag is
     * enough: the level is one value, so a fast spin coalesces to one write per
     * tick for free. Drained in soundTick with everything else. */
    S.volPending = true;
    S.dirty = true;
}

/* ---- discovery ---- */

/* THE MIDI FX DOOR on a Move track. Its screen is the Move BUS (S.bus, S.slot
 * 0, keys addressed by bus prefix and loaded by PATH), but its MIDI FX block
 * belongs to the track's parked CHAIN slot (loaded by id, addressed by slot).
 * So opening that block steps out of the bus into the slot, exactly as a
 * Schwung track's MIDI FX is reached, and remembers the bus: the block list
 * puts it back (mfxDoorReturn, from refreshBlockNames). Any fresh entry into
 * sound mode drops the door with the rest of the context. */
/* The slot a ROW's component lives in: the screen's, except a Move track's
 * MIDI FX row, whose block is the track's chain slot while the screen is the
 * bus (slot 0). For the reads and writes made from the block LIST itself. */
function rowSlot(comp) {
    return (S.bus && S.bus.kind === 'move' && /^midi_fx\d$/.test(comp || '')) ? slotIndex(S.track) : S.slot;
}
function mfxDoorEnter(comp) {
    if (!comp || !/^midi_fx\d$/.test(comp) || !S.bus || S.bus.kind !== 'move') return;
    S.mfxDoor = { bus: S.bus };
    S.bus = null;
    S.slot = slotIndex(S.track);
}
function mfxDoorReturn() {
    if (!S.mfxDoor || S.view !== VIEW_BLOCKS) return;
    S.bus = S.mfxDoor.bus;
    S.slot = 0;
    S.mfxDoor = null;
}

function openBlock(comp) {
    mfxDoorEnter(comp);
    S.comp = comp;
    const bi = BLOCKS.findIndex(b => b.comp === comp);
    if (bi >= 0) S.blockIdx = bi;          /* meaningless on a bus, unused there */
    const id = engineLoadedModule(S.slot, S.comp);
    if (!id) { openBrowse(); return; }     /* empty block -> add something */
    /*
     * ⭐ THE MODULE MAY BE LOADED AND NOT RUNNING. The chain DSP publishes a
     * load failure as a readable param, and until now davebox never asked — so
     * a generator that could not find its assets handed you a full editor whose
     * knobs moved and whose sound never arrived. Stock refuses with a warning;
     * this is the same refusal.
     *
     * ⚠ It fails OPEN by construction (see component_error.mjs): only a
     * non-empty error refuses. A key nobody serves reads "" and must not be
     * mistaken for a failure, or a healthy module becomes uneditable.
     */
    /* A different component, or the same one again: the previous decline said
     * nothing about this contract. */
    ppDeclinedDraw = false;
    const err = componentError(comp);
    if (err) {
        showActionPopupFor(4000, (engineModuleDisplayName(id) || 'Module') + ' failed', err);
        return;
    }
    S.view = VIEW_EDIT;
    runDiscovery();
    openChainScreenIfOwed();
}

/*
 * ⭐ STOCK'S PRECEDENCE, step for step (shadow_ui.js enterComponentEdit): a
 * module that publishes a ui_hierarchy gets the grid; one that does not gets
 * its own screen script if it ships one. dAVEBOx's one addition, a module that
 * declares host_canvas_ui, keeps its place ahead of both. Everything else
 * falls through to dAVEBOx's own editor, as it always did.
 */
function openChainScreenIfOwed() {
    if (S.view !== VIEW_EDIT || S.hierarchyPublished || S.hosted || !S.moduleId) return false;
    const path = engineChainUiPath(S.comp, S.moduleId);
    if (!path) return false;
    const slot = S.slot, comp = S.comp, track = S.track;
    chainUiOpen({ path, slot, comp, io: {
        load: (p) => shadow_load_ui_module(p),
        shiftHeld: () => !!GS.shiftHeld,
        /* The module's own grid marks what dAVEBOx automates, with the circle
         * dAVEBOx's own editor draws (its isModulated below answers the same
         * way): filled = the lane plays, empty = switched off. A key the
         * module's controller asks without a component is this screen's. */
        isAutomated: (fullKey) => {
            const k = fullKey.indexOf(':') >= 0 ? fullKey : comp + ':' + fullKey;
            const st = automationStateFor(track, effectiveClip(track), slot + ':' + k);
            return st ? (st.active ? 'auto' : 'auto-off') : false;
        },
        replayPad: (st, d1, d2) => { if (chainPadReplay) chainPadReplay(st, d1, d2); },
        /* A parameter the module's screen changed is an edit, exactly as a
         * knob in dAVEBOx's own editor (ppIo's onParamEdit): a held step makes
         * it a lock, Record a take. Private keys (not in chain_params) are
         * left alone. */
        wantsPrev: (k) => automationIsParam(slot, comp, k) && automationNeedsPrev(slot, comp + ':' + k),
        onParamEdit: (k, wire, prevWire) => {
            if (!automationIsParam(slot, comp, k)) return;
            automationParamEdit(track, effectiveClip(track), slot, comp + ':' + k, wire, prevWire);
        },
        /* ⭐ THE "My Presets" AND "Module" PAGES (stock's trailing pages for a
         * module-owned grid): dAVEBOx's own rows and actions, the very ones its
         * editor's last two pages offer. The action runs after the call
         * (chainAfterInput -> chainRunAction). */
        trailingMenus: () => moduleTrailingMenus(),
        isAction: (a) => MODULE_ACTIONS.has(a),
    } });
    if (chainUiDead()) {
        /* Could not run it: say so, and leave the block editable the way it
         * was before this screen existed. */
        log('chain ui: ' + S.moduleId + ' ' + chainUiError());
        showActionPopupFor(4000, 'MODULE SCREEN FAILED', chainUiError());
        chainUiClose();
        return false;
    }
    S.view = VIEW_CHAIN;
    S.dirty = true;
    return true;
}

/* dAVEBOx's own pad path, registered by ui.js (which owns the dispatch), for a
 * pad the module hands back. */
let chainPadReplay = null;
export function soundSetChainPadReplay(fn) { chainPadReplay = fn; }

/* Does the module screen take this pad? Stock's rule: only while it holds the
 * pad block. It then decides what plays. */
export function soundChainTakesPad(status, d1, d2) {
    if (!S.active || S.view !== VIEW_CHAIN || !chainUiActive() || !chainUiHoldsPads()) return false;
    chainUiMidi(status, d1, d2);
    chainAfterInput();
    return true;
}

function chainAfterInput() {
    if (chainUiTakeSwap()) { closeChainScreen(); openBrowse(); }
    const act = chainUiTakeAction();
    if (act) chainRunAction(act);
    S.dirty = true;
}

/*
 * ⭐ A ROW ON THE MODULE'S OWN My Presets / Module PAGE, run as dAVEBOx's
 * editor runs it (moduleRunAction) — and the way back.
 *
 * A row that opens a screen (Load, Delete, Swap, Help, the Module Menu, Buses)
 * leaves the module's screen for it, and every one of those screens comes back
 * to the editor's door (VIEW_EDIT: the errand crumb, a committed Load, a
 * finished Delete). For a module that draws its own grid the door is its own
 * screen, not dAVEBOx's grid — so the crumb below brings it back there, the
 * script RELOADED (stock does the same: init() runs again and re-asks for the
 * trailing rows, so a preset saved or loaded on the way is what it shows), and
 * hands it the page to land on through its optional restorePage hook.
 *
 * ⚠ ADAPTED: the page is the one the row LIVES on (My Presets for the preset
 * rows, Module for the rest), which is where the user left from — dAVEBOx's own
 * grid lands there too (ppRestorePage). Stock hard-codes "My Presets" for
 * Swap's way back. `enter` follows stock: back inside the menu, except after a
 * committed Load ("finished": the jog goes back to paging).
 *
 * Save, Save As and Position act in place: the module's screen stays up and
 * hears onPresetsChanged instead (trailingChanged). Remove empties the place,
 * so there is nothing to come back to.
 */
let chainReturn = null;   /* { slot, comp, moduleId, page, enter, swap } */
function chainRunAction(action) {
    if (!chainUiActive() || S.view !== VIEW_CHAIN) return;
    const menus = moduleTrailingMenus();
    const pg = menus.find((m) => m && Array.isArray(m.entries) && m.entries.some((e) => e && e.action === action));
    const from = { slot: S.slot, comp: S.comp, moduleId: S.moduleId, page: pg ? pg.name : 'My Presets',
                   enter: true, swap: action === 'swap_module' };
    chainReturn = action === 'remove_module' ? null : from;
    moduleRunAction(action);
    chainReturnSync();
}
/* Reconciled from the tick (ahead of ppSync, which would otherwise put
 * dAVEBOx's own grid on a module that draws its own) and once right after the
 * action: asks what is on screen, never which action ran. */
function chainReturnSync() {
    const r = chainReturn;
    if (!r) return;
    /* The action's screen is up: the module's screen has been left. */
    if (S.view !== VIEW_CHAIN && chainUiActive()) chainUiClose();
    if (S.view === VIEW_CHAIN) {
        /* Nothing left (yet): a queued errand (the Module Menu, Buses) opens
         * from the tick; anything else stayed in place. */
        if (!(S.pendingAction && S.pendingAction.errand)) chainReturn = null;
        return;
    }
    if (S.view === VIEW_BLOCKS) { chainReturn = null; return; }   /* left the module altogether */
    if (S.view !== VIEW_EDIT) return;                              /* still on the errand */
    if (S.slot !== r.slot || S.comp !== r.comp) { chainReturn = null; return; }
    /* A module picked on the way is still settling: its id is not known yet. */
    if (r.swap && S.pendingDiscover > 0) return;
    chainReturn = null;
    if (!S.moduleId) return;
    /* A different module now: through its own door, on its first page (stock:
     * openComponentEditor, no restore). The same module: back on the page. */
    if (openChainScreenIfOwed() && S.moduleId === r.moduleId) chainUiRestorePage(r.page, { enter: r.enter });
}
/* The trailing rows changed under whoever is showing them: dAVEBOx's grid
 * re-plans, a module's own screen is told (stock's notifyModuleUiPresetsChanged). */
function trailingChanged() {
    if (ppOn) paramPagesRefreshTrailing();
    if (chainUiActive()) chainUiPresetsChanged();
}

/* ONE EXIT for every way out: Back, a swap, a retarget, leaving sound mode. */
function closeChainScreen(toView = VIEW_BLOCKS) {
    if (!chainUiActive()) return;
    chainUiClose();
    if (S.view === VIEW_CHAIN) S.view = toView;
    S.dirty = true;
}
function chainCloseIfOpen() { if (chainUiActive()) closeChainScreen(); }
export function soundChainStateForTest() { return { view: S.view === VIEW_CHAIN, active: chainUiActive() }; }
/* The rows dAVEBOx's own editor offers on its last two pages, for this block. */
export function soundTrailingMenusForTest() { return moduleTrailingMenus(); }

/* The failure this component reports, or null. Reads at CALL TIME against the
 * slot in scope — never a captured one. */
function componentError(comp) {
    return readComponentError(
        (key) => engineGetSlotParam(S.slot, key), comp);
}

/* ---- presets ---- */

/* Jog-click inside a module lands here, NOT on the module picker: once you're
 * editing a sound, "click" means "give me another sound for this thing", and
 * swapping the module out from under yourself is the rarer, more destructive
 * move. That one moved to Shift+click on the block picker. */
/* ⭐ WHICH USER PRESET THIS COMPONENT IS ON — the thing davebox never tracked,
 * and the reason its My Presets page could only offer "Presets" and "Save As".
 * Stock's page is Preset / Save / Save As / Delete, and three of those four need
 * an answer to "on what?": Save overwrites it, Delete removes it, and the Preset
 * row NAMES it.
 *
 * ⭑ `hash` is the state as it was when the preset was loaded or saved, so
 * "modified since" is a hash compare against the live state rather than a file
 * read — the same thing stock's `*` means. Keyed by slot AND component: the same
 * module in two slots is two independent answers.
 *
 * ⭑ PERSISTED since 2026-08-31: the record rides the UI sidecar (`upr` in
 * ui_persistence's writeSidecar), which is already the per-project file that
 * survives a relaunch — davebox's answer to stock riding slot_N.json. The live
 * map is GS.presetRec so the sidecar owns it wholesale: restoreUiSidecar
 * REPLACES it on every project load, which also closes the leak this map had
 * while session-lived — keyed by position, not by set, a project switch kept
 * the old project's records attached to the new project's slots.
 *
 * ⭑ `hash` (shared current_preset.mjs, FNV-1a over the blob) replaced the full
 * `blob` the record used to carry — a hash can live in the sidecar, a blob
 * cannot. Same discipline as before on what gets hashed: the read-back from
 * the device, never the string we wrote, because a module is free to normalise
 * state on the way in. And isModified inherits the shared module's rule that
 * an UNKNOWN never becomes a `*` — the old string compare here read a FAILED
 * engineGetState (null) as "modified", which was a lie.
 *
 * ⚠ `mod` is checked LAZILY, at the accessor: a sidecar can be older than the
 * slot it describes (the module swapped by anything that is not this editor),
 * and restore-time is too early to ask — module identity seeds async, and a
 * one-shot decision gated on async state must WAIT for the state (the
 * custom-panels race). The accessor runs when the editor is OPEN on the
 * component, when S.moduleId is real. */
const presetRecKey = () => S.slot + ':' + S.comp;
function presetRecord() {
    const r = GS.presetRec[presetRecKey()] || null;
    if (r && r.mod && S.moduleId && r.mod !== S.moduleId) {
        /* Stale: the slot holds a different module than the record was made
         * against. Drop it — a record must never offer another module's file
         * as this module's Save/Delete target. */
        setPresetRecord(null);
        return null;
    }
    return r;
}
function setPresetRecord(rec) {
    if (rec) GS.presetRec[presetRecKey()] = rec;
    else delete GS.presetRec[presetRecKey()];
    /* Records change on explicit, rare gestures (load/save/delete/module
     * pick), so each one is worth a synchronous sidecar write — the guards in
     * writeSidecar cover the mid-switch windows. */
    writeSidecar();
}
/* Test hook: point the record accessors at a (slot, comp, module) and hand
 * them over — the guard in presetRecord (stale `mod` drops the record) can
 * only be proven to fire through the accessor itself, and a guard never
 * exercised is a bug report, not a guard. */
export function soundPresetRecForTest(slot, comp, moduleId) {
    S.slot = slot; S.comp = comp; S.moduleId = moduleId;
    return { get: presetRecord, set: setPresetRecord };
}
/* Has the sound moved since it was loaded or saved? */
function presetDirty() {
    const r = presetRecord();
    if (!r) return false;
    return isModified(r, engineGetState(S.slot, S.comp));
}
/* What the Preset row shows: the name, marked when modified — stock's `*`. */
function presetRowValue() {
    const r = presetRecord();
    if (!r) return '(none)';
    return (presetDirty() ? '* ' : '') + r.name;
}

function openPresets() {
    S.presetMsg = '';
    /* Built fresh each time: the baked row only exists for modules that publish
     * a bank. "Module Menu" is always here, which is also why this picker is
     * never a one-row dead click any more — the old skip-straight-to-user
     * special case is gone, so Back always retraces through here. */
    S.srcRows = [{ kind: 'user', label: 'User Presets' }];
    if (S.presetSpec) S.srcRows.push({ kind: 'baked', label: modLabel() + ' Presets' });
    S.srcRows.push({ kind: 'menu', label: 'Module Menu' });
    /* Swap Module: the same thing Shift+click does on the block picker, offered
     * here as a plain row (Josh, 2026-08-24). Shift+click is fine when you are
     * LOOKING at the block list — the modifier reads as "not that block, the
     * question of what it is". Inside a module's own canvas there is no block
     * list on screen to shift-click, so without this row the gesture is simply
     * unreachable from where you are. Last in the list, because it is still the
     * destructive one: it throws away the sound you are editing. */
    S.srcRows.push({ kind: 'swap', label: 'Swap Module' });   /* (drawn "Swap Module...": renderPresetSrc) */
    if (S.presetSrcIdx >= S.srcRows.length) S.presetSrcIdx = 0;
    S.view = VIEW_PRESET_SRC;
}

function openUserPresets() {
    S.userPresets = engineListUserPresets(S.moduleId);
    /* On the preset the sound is already on, not the top of the list. Matched
     * by PATH, as the record's Save and Delete are: two files may carry one
     * name. A record whose file is gone opens on the first preset, as before. */
    const rec = presetRecord();
    S.userIdx = cursorForPreset(S.userPresets.map((p) => p.path), rec && rec.path,
                                S.userPresets.length ? 1 : SAVE_ROW, 1);
    S.confirmDel = false;
    S.confirmDelPage = false;
    S.view = VIEW_PRESET_LIST;
    S.presetMsg = '';
    captureOriginal();
    log('user presets: ' + S.userPresets.length + ' for ' + S.moduleId);
}

/* Audition needs somewhere to go back TO. If the module won't hand over its
 * state there is no way to undo a preview, so preview is disabled rather than
 * leaving the user stranded on a sound they only meant to hear. */
function captureOriginal() {
    S.origState = engineGetState(S.slot, S.comp) || null;
    S.previewIdx = -1;
    S.previewAt = -1;
}

function revertOriginal() {
    if (S.origState !== null) engineSetState(S.slot, S.comp, S.origState);
    S.previewIdx = -1;
    S.previewAt = -1;
}

/* A track switch mid-audition KEEPS the previewed sound (Josh, 2026-09-05:
 * "20) shouldn't be reverted" — it is what you are hearing). The captured
 * original is dropped so nothing later resurrects it, and if the preview was
 * a named user preset it becomes the slot's preset record, exactly as a
 * click would have made it. Back inside the list still reverts, as before. */
function keepAudition() {
    if (S.origState === null && S.previewIdx < 0) return;
    const p = S.previewIdx > 0 ? S.userPresets[S.previewIdx - 1] : null;
    if (p) setPresetRecord({ name: p.name, path: p.path, mod: S.moduleId,
                             hash: hashState(engineGetState(S.slot, S.comp)) });
    S.origState = null;
    S.previewIdx = -1;
    S.previewAt = -1;
}

function applyUserPreset(listIdx) {
    const p = S.userPresets[listIdx - 1];
    if (!p) return false;
    const blob = engineReadUserPreset(p.path);
    if (blob === null) { S.presetMsg = 'UNREADABLE'; return false; }
    engineSetState(S.slot, S.comp, blob);
    return true;
}

/* Commit: the previewed sound becomes the sound. The captured original is
 * dropped so a later Back can't resurrect it. */
function loadUserPreset() {
    if (!applyUserPreset(S.userIdx)) return;
    const p = S.userPresets[S.userIdx - 1];
    /* The sound IS this preset now — remember which, so Save/Delete have a
     * target and the Preset row has a name. */
    if (p) setPresetRecord({ name: p.name, path: p.path, mod: S.moduleId,
                             hash: hashState(engineGetState(S.slot, S.comp)) });
    S.origState = null;
    S.presetMsg = '';
    S.pendingDiscover = 4;      /* a preset moves every param */
    if (chainReturn) chainReturn.enter = false;   /* finished: back to paging */
    /* Loading is the END of the errand — drop straight back to the canvas
     * pages so you're looking at the sound you just chose. Staying in the list
     * makes you Back out of somewhere you're already done with. */
    S.view = VIEW_EDIT;
}

function deleteUserPreset() {
    const p = S.userPresets[S.userIdx - 1];
    S.confirmDel = false;
    if (!p) return;
    let ok = false;
    try { ok = (os.remove(p.path) === 0); } catch (e) { ok = false; }
    S.presetMsg = ok ? 'DELETED' : 'DELETE FAILED';
    if (ok) dropPresetRecordsFor(p.path);
    S.userPresets = engineListUserPresets(S.moduleId);
    if (S.userIdx > S.userPresets.length) S.userIdx = S.userPresets.length;
}

/* ⭑ A DELETED FILE TAKES ITS NAME WITH IT. Every record that names the file —
 * this component's and any other track's or bus's that loaded the same preset —
 * is dropped, so no Preset row goes on naming a file that is gone. The sounds
 * stay as they are; only the name they came from is forgotten. (Deleting the
 * loaded preset from the list once left its name on the Preset row, and that
 * row's Delete then failed on the missing file and kept it for good.) */
function dropPresetRecordsFor(path) {
    let dropped = false;
    for (const k of Object.keys(GS.presetRec)) {
        const r = GS.presetRec[k];
        if (r && r.path === path) { delete GS.presetRec[k]; dropped = true; }
    }
    if (dropped) writeSidecar();
}

/* Save NEVER overwrites — a name collision gets a number, matching the host so
 * the two stores stay interchangeable. */
function saveUserPreset(rawName) {
    const name = uniqueName(String(rawName || '').trim() || 'Preset');
    const dir = PRESET_ROOT + '/' + S.moduleId;
    const stateJson = engineGetState(S.slot, S.comp);
    if (!stateJson) { S.presetMsg = 'NO STATE'; return; }
    host_ensure_dir(dir);
    /* Parsed object when the state is JSON, raw string otherwise — the same
     * opaque-state fallback the host's writer uses. */
    let state;
    try { state = JSON.parse(stateJson); } catch (e) { state = stateJson; }
    const payload = JSON.stringify({
        name, module: S.moduleId, version: 1, state,
    });
    const path = uniquePath(dir, safeStem(name));
    const ok = host_write_file(path, payload);
    S.presetMsg = ok ? 'SAVED' : 'SAVE FAILED';
    if (!ok) return;
    S.userPresets = engineListUserPresets(S.moduleId);
    const i = S.userPresets.findIndex(p => p.name === name);
    S.userIdx = (i >= 0) ? i + 1 : SAVE_ROW;
    /* What was just saved IS the live sound, so there is nothing to revert to. */
    S.origState = null;
    setPresetRecord({ name, path, mod: S.moduleId, hash: hashState(stateJson) });
}

/* Overwrite the preset this component is on, in place and under its own name —
 * stock's Save, as against Save As. ⚠ davebox's saveUserPreset deliberately
 * NEVER overwrites (uniqueName/uniquePath: a collision gets a number), which is
 * right for Save As and is exactly what Save must not do. */
function overwriteUserPreset() {
    const r = presetRecord();
    if (!r) { S.presetMsg = 'NO PRESET'; return; }
    const stateJson = engineGetState(S.slot, S.comp);
    if (!stateJson) { S.presetMsg = 'NO STATE'; return; }
    let state;
    try { state = JSON.parse(stateJson); } catch (e) { state = stateJson; }
    const ok = host_write_file(r.path, JSON.stringify({
        name: r.name, module: S.moduleId, version: 1, state,
    }));
    S.presetMsg = ok ? 'SAVED' : 'SAVE FAILED';
    if (!ok) return;
    setPresetRecord({ name: r.name, path: r.path, mod: S.moduleId,
                      hash: hashState(stateJson) });
    S.origState = null;
    S.userPresets = engineListUserPresets(S.moduleId);
}

/* Delete the preset this component is on. */
function deleteRecordedPreset() {
    const r = presetRecord();
    if (!r) { S.presetMsg = 'NO PRESET'; return; }
    let ok = false;
    try { ok = (os.remove(r.path) === 0); } catch (e) { ok = false; }
    /* A file already gone (removed some other way) has nothing left to
     * delete: the name goes, and the row says the file is gone. */
    const gone = !ok && !host_file_exists(r.path);
    S.presetMsg = ok ? 'DELETED' : (gone ? 'ALREADY GONE' : 'DELETE FAILED');
    if (!ok && !gone) return;
    /* The sound stays; only the file it came from is gone. */
    dropPresetRecordsFor(r.path);
    S.userPresets = engineListUserPresets(S.moduleId);
}

/* The Module page's Delete row asks first (Josh, 2026-12-04): the user preset
 * list's own DELETE? screen, on the preset the page is on. Yes deletes it, No
 * or Back keeps it, and either way you are back on the page. A preset the list
 * no longer shows (its file already gone) has nothing to ask about: the delete
 * says the file is already gone and forgets its name. */
function openRecordedPresetDelete() {
    const r = presetRecord();
    if (!r) { S.presetMsg = 'NO PRESET'; return; }
    openUserPresets();
    const i = S.userPresets.findIndex((p) => p && p.path === r.path);
    if (i < 0) { S.view = VIEW_EDIT; deleteRecordedPreset(); ppRefreshPresets(); return; }
    S.userIdx = i + 1;
    S.confirmDel = true;
    S.confirmIdx = 0;                   /* No first */
    S.confirmDelPage = true;
    ppErrandView = S.view;
}
function closeRecordedPresetDelete() {
    S.confirmDel = false;
    S.confirmDelPage = false;
    ppErrandView = null;
    S.view = VIEW_EDIT;
    S.dirty = true;
}

/* The on-screen keyboard is a shared host component with a host-agnostic
 * contract (isTextEntryActive / handleTextEntryMidi / drawTextEntry), so it
 * drops into davebox's own dispatch the same way it does into shadow_ui.
 * It takes the pads while open — naming is a deliberate modal moment, and the
 * sequencer keeps running underneath. */
function startSaveFlow() {
    if (!S.moduleId) { S.presetMsg = 'NO MODULE'; return; }
    openTextEntry({
        title: '',
        initialText: defaultSaveName(),
        onConfirm: (name) => { S.pendingAction = { t: 'usrsavedo', name }; S.dirty = true; },
        onCancel:  () => { S.presetMsg = 'CANCELLED'; S.dirty = true; },
    });
}

/* Seed the keyboard with the module's own idea of the current sound's name
 * where it has one (a baked bank's name_param), else the module name. */
function defaultSaveName() {
    const sp = S.presetSpec;
    if (sp) {
        const n = engineGet(S.slot, S.comp, sp.nameKey);
        if (n) return String(n);
    }
    return S.moduleId || 'Preset';
}

/* ---- whole-chain patches (P5 absorb) ----
 *
 * The store, the serializer, and the index space are the HOST's, reached
 * through host_patch_list/current/load/save/delete — davebox owns only this
 * screen. That split is the point: two UIs over one store cannot disagree
 * about what a patch is. All host_patch_* calls are synchronous host JS
 * doing SHM/file work, so every entry runs from tick via pendingAction,
 * never from the MIDI handler. */

function openChainPatches() {
    S.patchNames = host_patch_list();
    S.patchCur = host_patch_current(S.slot);
    const cur = S.patchNames.indexOf(S.patchCur);
    S.patchIdx = (cur >= 0) ? cur + 2 : (S.patchNames.length ? 2 : 0);
    S.patchMsg = '';
    S.patchConfirm = null;
    S.patchRelistAt = -1;
    S.view = VIEW_PATCHES;
    log('chain patches: ' + S.patchNames.length + ' in store');
}

/* What loading patch `index` would strand: the lanes, and the macro targets of
 * both stores, on every component whose MODULE it changes (the same rule as a
 * module swap, moduleChangeImpact). A component keeping its module keeps
 * everything. Not counted: the track knobs' first chain targets, which the
 * preset's own knob assignments replace (macroMergeAfterPatch). */
function patchLoadImpact(index) {
    const out = { legs: [], lanes: [] };
    if (S.bus || S.track < 0) return out;
    const next = host_patch_modules(index);
    for (const comp of ['synth', 'midi_fx1', 'fx1', 'fx2', 'fx3', 'fx4']) {
        /* (null: the file cannot be read - every module may change) */
        if (next && (next[comp] || '') === moduleIdOf(engineLoadedModule(S.slot, comp))) continue;
        const im = moduleChangeImpact(S.track, S.slot, comp);
        for (const [i, l, owner] of im.legs)
            if (owner !== S.track || l !== macroChainLegIdx(macroStoreOf(owner)[i])) out.legs.push([i, l, owner]);
        out.lanes.push(...im.lanes);
    }
    return out;
}
/* Loads it, or ASKS first when something would be stranded (the module swap's
 * confirm; its Yes comes back here as `confirmed`, on the tick). */
function doChainPatchLoad(index, confirmed) {
    const impact = patchLoadImpact(index);
    if (!confirmed && (impact.legs.length || impact.lanes.length)) {
        GS.confirmModuleChange = { patch: index, macros: impact.legs.length, lanes: impact.lanes.length,
                                   name: String(S.patchNames[index] || 'PRESET') };
        GS.confirmModuleChangeSel = 1;                  /* opens on No */
        S.dirty = true;
        return;
    }
    if (!host_patch_load(S.slot, index)) { S.patchMsg = 'LOAD FAILED'; return; }
    pruneForModuleChange(S.track, impact, true);
    S.patchCur = S.patchNames[index] || '';
    S.patchMsg = '';
    macroMergeAfterPatch();       /* the patch's knob mappings become the macros */
    morphInvalidate(S.slot);      /* ...and a SnapMorph asks again which modules are there */
    /* ...and its MIDI FX play through the track again (silent otherwise). */
    if (!S.bus && S.track >= 0) midiFxResyncAfterPatch(S.track);
    /* A patch swaps every module in the chain — land back on the overview
     * with the block names re-read, looking at what just loaded. */
    S.view = VIEW_BLOCKS;
    S.pendingAction = { t: 'names' };
}

/* [Save]: overwrite the slot's current patch (confirmed) when it still
 * exists in the store; otherwise behave as Save As. */
function startPatchSave() {
    const existing = S.patchCur ? S.patchNames.indexOf(S.patchCur) : -1;
    if (existing >= 0) {
        S.patchConfirm = { t: 'overwrite', index: existing, name: S.patchCur };
        S.patchConfirmIdx = 0;
    } else {
        startPatchSaveAs(S.patchCur || 'Chain');
    }
}

function startPatchSaveAs(prefill) {
    openTextEntry({
        title: '',
        initialText: String(prefill || 'Chain'),
        onConfirm: (name) => {
            const trimmed = String(name || '').trim() || 'Chain';
            const existing = S.patchNames.indexOf(trimmed);
            if (existing >= 0) {
                /* An existing name is an overwrite, and overwrites confirm —
                 * unlike module presets, patches have no auto-number rule
                 * because replacing "the" patch by name is the common intent. */
                S.patchConfirm = { t: 'overwrite', index: existing, name: trimmed };
                S.patchConfirmIdx = 0;
            } else {
                S.pendingAction = { t: 'patchsavedo', name: trimmed, overwrite: -1 };
            }
            S.dirty = true;
        },
        onCancel: () => { S.patchMsg = 'CANCELLED'; S.dirty = true; },
    });
}

function doChainPatchSave(rawName, overwriteIndex) {
    const name = String(rawName || '').trim() || 'Chain';
    const ok = host_patch_save(S.slot, name, overwriteIndex);
    S.patchMsg = ok ? 'SAVED' : 'SAVE FAILED';
    if (!ok) return;
    S.patchCur = name;
    if (overwriteIndex < 0 && S.patchNames.indexOf(name) < 0) {
        /* Optimistic insert keeps the cursor meaningful until the store's
         * truth arrives on the delayed re-list. */
        S.patchNames.push(name);
    }
    S.patchRelistAt = nowMs() + PATCH_RELIST_MS;
}

function doChainPatchDelete(index) {
    const name = S.patchNames[index];
    const ok = host_patch_delete(S.slot, index);
    S.patchMsg = ok ? 'DELETED' : 'DELETE FAILED';
    if (!ok) return;
    if (name === S.patchCur) S.patchCur = '';
    S.patchNames.splice(index, 1);
    if (S.patchIdx > S.patchNames.length + 1) S.patchIdx = S.patchNames.length + 1;
    S.patchRelistAt = nowMs() + PATCH_RELIST_MS;
}

/* Post-mutation re-list once the DSP has had time to touch the files. */
function tickChainPatches() {
    if (S.patchRelistAt < 0) return;
    if (GS.clockMs < S.patchRelistAt) return;
    S.patchRelistAt = -1;
    if (S.view !== VIEW_PATCHES) return;
    S.patchNames = host_patch_list();
    S.patchCur = host_patch_current(S.slot);
    if (S.patchIdx > S.patchNames.length + 1) S.patchIdx = S.patchNames.length + 1;
    S.dirty = true;
}

function safeStem(name) {
    let out = '';
    for (const ch of String(name)) {
        out += /[A-Za-z0-9 _-]/.test(ch) ? ch : '_';
    }
    out = out.trim().replace(/\s+/g, ' ');
    return out.slice(0, 40) || 'Preset';
}

function uniqueName(base) {
    const taken = {};
    for (const p of S.userPresets) taken[p.name] = true;
    if (!taken[base]) return base;
    for (let n = 2; n < 1000; n++) {
        if (!taken[base + ' ' + n]) return base + ' ' + n;
    }
    return base + ' ' + Date.now();
}

function uniquePath(dir, stem) {
    let path = dir + '/' + stem + '.json';
    if (!fileExists(path)) return path;
    for (let n = 2; n < 1000; n++) {
        path = dir + '/' + stem + ' ' + n + '.json';
        if (!fileExists(path)) return path;
    }
    return dir + '/' + stem + ' ' + Date.now() + '.json';
}

function fileExists(path) {
    return !!host_file_exists(path);
}

/* ---- module menu ----
 *
 * The module's own parameter hierarchy, walked in place. Nothing here is
 * privileged: `ui_hierarchy` and every param come through the same
 * (slot, comp, key) reads shadow_ui uses, so anything its menu can reach, this
 * one can. What it buys over the canvas pages is coverage — those are built
 * from `knobs[]` alone, so a param a module declares but never knob-maps is
 * invisible in them and reachable ONLY here. What it buys over co-run is the
 * landing point: we own navigation, so we open on the module's own root level
 * instead of the slot's component list.
 *
 * 99.3% of params across the installed fleet are float/enum/int (738/234/176
 * against 8 of everything else), so value editing reuses ui_cells rather than
 * growing a second engine. The handful of exotic types render read-only for
 * now and are one hop from the chain editor if they ever matter. */
function openMenu() {
    if (!S.levels || !(S.rootKey || S.modes)) { S.presetMsg = 'NO MENU'; return; }
    S.menuStack = [];
    /* A modes hierarchy has no root — its top screen is the mode list, so the
     * menu opens with no level at all. Anything else opens on root. */
    S.menuKey = S.modes ? null : S.rootKey;
    S.menuIdx = 0;
    S.menuChild = -1;
    S.menuEditing = false;
    refreshMenuRows();
    S.view = VIEW_MENU;
    log('menu: ' + S.moduleId + ' root=' + S.rootKey + ' rows=' + S.menuRowsCache.length);
}

/* A DYNAMIC level lists items the module hands back when asked (obxd's FXB
 * banks) rather than params declared in the hierarchy. menuRows cannot build
 * these — they don't exist until we read them — so they're built here, where
 * engine reads already happen and the tick budget is understood. */
function itemRows(lv, levelKey) {
    const raw = engineGet(S.slot, S.comp, lv.items_param);
    let items = [];
    try { items = raw ? JSON.parse(raw) : []; }
    catch (e) { log('items parse failed for ' + lv.items_param + ': ' + e); }
    if (!Array.isArray(items)) items = [];
    const selectKey = lv.select_param || '';
    const commits = levelCommits(lv, levelKey);
    const cur = selectKey ? parseInt(engineGet(S.slot, S.comp, selectKey), 10) : NaN;
    return items.map((it, i) => {
        const index = (it && typeof it.index === 'number') ? it.index : i;
        return {
            kind: 'item', index, selectKey, commits,
            navigateTo: lv.navigate_to || '',
            label: String((it && (it.label || it.name)) || ('Item ' + (index + 1))),
            selected: index === cur,
        };
    });
}

function refreshMenuRows() {
    if (!S.menuKey && S.modes) {
        S.menuRowsCache = modeRows(S.modes, S.levels);
        if (S.menuIdx >= S.menuRowsCache.length) S.menuIdx = 0;
        return;
    }
    const lv = (S.levels && S.levels[S.menuKey]) || null;
    if (lv && lv.items_param) {
        S.menuRowsCache = itemRows(lv, S.menuKey);
        if (S.menuIdx >= S.menuRowsCache.length) S.menuIdx = 0;
        return;
    }
    S.menuRowsCache = menuRows(S.levels, S.menuKey, S.cpMap, S.menuChild);
    if (S.menuIdx >= S.menuRowsCache.length) S.menuIdx = 0;
    /* Values for the params on this page only — a deep hierarchy is far more
     * params than one screen, and reading them all would be the lab rig's
     * mistake at a larger scale. */
    for (const r of S.menuRowsCache) {
        if (r.kind !== 'param') continue;
        /* Metadata by the declared key, value by the resolved address — inside
         * a repeated element those differ (see childSpec in ui_discover). */
        const cell = menuCell(r.key, S.levels, S.menuKey, S.cpMap);
        r.cell = cell;
        const raw = engineGet(S.slot, S.comp, r.pkey || r.key);
        r.raw = raw;
        r.val = parseValue(cell, raw);
    }
}

/* `os` is a QuickJS MODULE here, not a global. filepath_browser's default
 * adapter reads `globalThis.os`, which is undefined in davebox — passing this
 * explicitly is the difference between a working browser and an empty one. */
const FS_ADAPTER = {
    readdir(path) {
        const out = os.readdir(path) || [];
        if (Array.isArray(out[0])) return out[0];
        if (Array.isArray(out)) return out;
        return [];
    },
    stat(path) { return os.stat(path); },
};

/* How the browser reads and writes a parameter.
 *
 * ⚠⚠ `setParam` MUST RETURN TRUTHY, and `queueWrite` returns undefined. To the
 * shared code an undefined return means "the write did not take", so a preview
 * would never record what it had set: it would re-write the same path on every
 * pass and the cancel path would compare against a value that never moved.
 * Returning true here is not a lie — the queue is last-writer-wins per key and
 * always accepts — but it has to be SAID.
 *
 * ⭑ Bare hook keys stay bare (the browser is opened with an empty prefix) and
 * are addressed against the component in scope AT CALL TIME, the same reason
 * queueWrite captures the slot at call time: a browser can outlive the track it
 * was opened on. A key that already names its component is split instead. */
const FILE_BROWSER_PARAM_IO = {
    getParam(key) {
        const i = key.indexOf(':');
        return i > 0 ? engineGet(S.slot, key.slice(0, i), key.slice(i + 1))
                     : engineGet(S.slot, S.comp, key);
    },
    setParam(key, value) {
        const i = key.indexOf(':');
        if (i > 0) queueWrite(key.slice(i + 1), value, key.slice(0, i));
        else queueWrite(key, value);
        return true;
    },
};

function openFileBrowser(row) {
    const c = row.cell;
    S.fileKey = row.pkey || row.key;
    const meta = {
        name: c.label, key: S.fileKey,
        root: c.fileRoot, filter: c.fileFilter, start_path: c.fileStartPath,
        live_preview: c.filePreview, browser_hooks: c.fileHooks,
    };
    S.fileState = buildFilepathBrowserState(meta, row.raw || '');
    /* Before the first listing: an on_open hook may set the very params
     * (start_path) the listing is about to be read from. */
    initFilepathPreview(S.fileState, meta, S.fileKey, row.raw || '', '', FILE_BROWSER_PARAM_IO);
    refreshFilepathBrowser(S.fileState, FS_ADAPTER);
    syncFilepathPreviewToSelection(S.fileState, FILE_BROWSER_PARAM_IO);
    S.view = VIEW_FILE;
}

/* Leaving the browser, by ANY door — a pick, a Back, an errand returning, a
 * module swapped underneath it. Either the pick stands, or every write the
 * audition made is put back.
 *
 * ⭐ ONE OWNER, not a guard at each exit. VIEW_FILE has five doors and the
 * count is not stable; a browser that left by an unguarded one would leave the
 * previewed sample loaded and nothing would report it. Called from the tick,
 * which sees the view change however it happened. */
function leaveFileBrowser() {
    if (!S.fileState) return;
    finishFilepathPreview(S.fileState, FILE_BROWSER_PARAM_IO);
    S.fileState = null;
}

/* ---- host capabilities ----
 *
 * FX blocks 3-4 and the Send A/B buses are fork/daily-driver features, not
 * upstream Schwung. Offering rows the host cannot answer would give you
 * controls that silently do nothing, which is worse than not having them.
 *
 * Probed rather than assumed: a host without the feature returns nothing for
 * the key, so we ask it once per entry instead of hardcoding a host version.
 * Cheap — four reads on a screen you just opened. */
/* Enter / leave a global bus. The bus IS a slot-0 context, so everything below
 * (editor, menu, presets, bypass) keeps working on `(S.slot, S.comp, key)` with
 * no idea it's addressing a bus rather than a track's chain. */
/* Session-wide FX, entered from the SESSION view rather than from a track:
 * Master and the two Sends belong to the set, not to whichever track happens to
 * be selected. Sound mode hosts the screen because everything below it — block
 * picker, editor, menu, presets, bypass — already works on any (slot, comp). */
/* True while sound mode is showing SESSION-wide FX — either the bus list or a
 * bus's blocks. Nothing here belongs to a track, so the caller's
 * "follow the active track" logic must sit this out. */
export function soundIsGlobal() {
    /* A MOVE bus is a track's sound, not the session's — it belongs to whichever
     * track is routed to Move, so the follow-the-active-track logic must treat it
     * exactly like a chain slot. Only the session buses sit this out. */
    return S.view === VIEW_BUSES || !!(S.bus && S.bus.kind === 'global');
}

/* The Move flavour of sound mode: the track's Move instrument bus.
 *
 * Same door as soundEnter (Shift+Note/Session from track view) — the ROUTE picks
 * the flavour, not a different gesture. The volume knob is CLAIMED here exactly
 * as it is for a chain, and points at the bus strip's own Volume — in sound mode
 * plain Volume always means "the level of the thing on this screen".
 *
 * ⚠ Releasing it instead (the first attempt) was wrong twice over: Move took the
 * knob back and covered the screen with its native master overlay, AND sound
 * mode still consumed the CC, writing the turn into chain slot 0's module level
 * — a different track's sound. Found by Josh on hardware, 2026-08-11. */
export function soundEnterMove(track) {
    if (GS.sessionView) return;
    /* Also the RETARGET path (the active track switched to a Move-routed one),
     * so anything queued against the previous track has to land first — while
     * that track is still the volume knob's target. */
    const wasActive = S.active;
    if (S.active) flushForRetarget();
    S.active = true;
    /* Only a genuine ENTRY opens the banks' display window. Arriving here as the
     * track-FOLLOW — Shift+jog stepping onto a Move-routed track, ui_tick's
     * reconcile block — is not a bank gesture, and stamping made the SOUND +
     * CONFIG screen jump back over the track overview on every such step while
     * every other bank stayed put. soundRetarget, the chain-side twin of this
     * call, has never stamped; this is the two paths agreeing. (Josh, 2026-08-24) */
    if (!wasActive) armBankDisplay();   /* same display window as soundEnter */
    S.enterSession = false;
    S.track = track;
    S.gmac = false;
    S.slot = 0;                 /* move_fx: keys ignore the slot argument */
    S.bus = moveBusFor(track);
    S.mfxDoor = null;
    S.busIdx = 0;
    S.busLevelEditing = false;
    S.busLevelDirty = false;
    /* ⭑ THE BANK'S PROMPT, exactly as soundEnter does. Both flavours arrive by
     * the same door — the jog reaching SOUND + CONFIG, a track switch, the tick
     * reconcile — so both must land on the same screen. Missing this here was
     * the bug Josh hit on device: a MOVE-routed track walked straight into the
     * full menu while a Schwung one stopped at the prompt, and the gesture,
     * which enters through this same path, looked broken on Move tracks.
     * ⭑ By the track's bank (2026-09-24), as in soundEnter. */
    S.view = soundCardViewFor(GS.activeBank);
    S.pickRow = 0; S.pickLandHome = true;   /* the rows are built later: buildPickRows */
    S.comp = '';                /* no chain component is in scope on a Move bus */
    /* Sync, never assume up — see the note in soundEnter. */
    S.shiftHeld = GS.shiftHeld === true;
    S.pendingWrites.length = 0;
    S.blockNames = [];
    S.pendingAction = { t: 'names' };
    /* AFTER S.bus is set — claimVolume reads through volTarget(), which is what
     * makes the knob the BUS strip's Volume rather than a chain slot's level. */
    claimVolume(S.slot);
    S.dirty = true;
    log('enter move bus ' + S.bus.bus + ' (track ' + track + ')');
}

/* Sound mode asking to hand over to Move's own editor. Consumed by the tick,
 * which owns the co-run entry — importing ui_corun here would close a cycle
 * (co-run reads sound mode's state on the way back). Same take-semantics as
 * soundConsumeLedDirty. */
/* The Shift key is the volume gesture now; its RELEASE is the end of it and
 * the one moment worth persisting (saving is a synchronous file write). */
export function soundVolGestureEnd() { if (S.active) flushVolumeSave(); }

/* Sound mode's own copy of Shift follows EVERY edge davebox applies, not only
 * the CC 49 that reaches soundOnCC. That handler is one route among several: a
 * release dropped by the input ring is applied by the tick's reconcile, and a
 * release under a screen covering sound mode goes straight to davebox — either
 * way this copy stayed held, and the next plain click read as Shift+click
 * (Josh, 2026-10-12: Shift+click a block, then the module picker opened the
 * Lists menu instead of loading). */
export function soundShiftEdge(held) {
    if (S.shiftHeld !== held) { S.shiftHeld = held; S.dirty = true; }
}
export function soundShiftHeld() { return S.shiftHeld === true; }

/* Open a track's GENERATOR editor in one press — sound mode, then straight into
 * the generator's own canvas UI, without walking the block picker.
 *
 * ⭑ "Generator", not "instrument". A track's INSTRUMENT is its DESTINATION (the
 * `Track to` row, TRACK_OWNS_ITS_INSTRUMENT.md); the thing with a canvas UI on a
 * Schwung-routed track is the Generator block. Josh asked for "instrument edit"
 * in the everyday sense — this is the row he means.
 *
 * ⚠ The open is QUEUED, not done here: openBlock() runs discovery, which reads
 * params, and this is called from a MIDI handler. Same rule as every other
 * pendingAction on this screen.
 *
 * Returns false when the track has no generator to open (an empty block), so the
 * caller can say so rather than leaving the user on a picker they did not ask
 * for. */
/* Return from a GESTURE-entered generator editor to wherever the gesture was
 * pressed (Josh, 2026-08-26). Two answers, one rule — the return point is the
 * place you pressed from:
 *   pressed from a normal bank  -> LEAVE sound mode, land on that bank
 *   pressed while already in it -> stay in sound mode, back on the picker
 * ("always leaves sound mode entirely unless you were already in sound mode").
 *
 * ⚠ SCOPED TO THE GESTURE, deliberately. Josh ruled on 2026-08-25 that "back
 * inside a bank should always go to the default bank" — that is SOUND + CONFIG
 * behaving like every other bank, and it stays exactly as it was. This is a
 * shortcut to a LEAF, so it retraces the shortcut; it is not the bank walk.
 *
 * Returns false when no gesture crumb is armed, so every ordinary Back and Menu
 * falls through to the behaviour it has always had. */
export function soundGestureReturn() {
    const g = GS.genReturn;
    if (!g || !S.active) return false;
    if (g.track !== S.track) { GS.genReturn = null; return false; }
    GS.genReturn = null;                      /* spent, whichever way it goes */
    if (g.autoSel != null) {
        /* A LANE JUMP (plan 6c2) came from the AUTOMATION menu: back onto that
         * bank — recorded again, since the jump recorded where it landed like
         * any bank step (2026-09-24) — into the menu, cursor on the lane. */
        soundExit();
        GS.activeBank = BANK_AUTOMATION;
        GS.trackActiveBank[g.track] = BANK_AUTOMATION;
        armBankDisplay();               /* the open menu shows itself (autoMenuUp) */
        autoBankRestoreMenu(g.autoSel);
    } else if (g.wasActive) {
        /* ⭑ The SCREEN you pressed from: the menu, or the card / MACROS page
         * if that is where the gesture was pressed. */
        S.view = isCardView(g.view) ? g.view : VIEW_BLOCKS;
        S.pendingAction = { t: 'names' };
        S.presetMsg = '';
        S.dirty = true;
    } else {
        /* Out, onto the bank you pressed from — it never moved (2026-09-24) — and
         * onto the SCREEN you pressed from (Josh, 2026-09-05): a latched card
         * comes back as the card. On SOUND+CFG / MACROS that screen is sound
         * mode's own card, so it stays open there rather than closing. */
        soundBackToBank();
        if (g.latched) { GS.bankCardLatched = true; armBankDisplay(); }
        else if (soundOnCard()) standDownBankDisplay(true);
    }
    return true;
}

export function soundGestureArmed() { return !!GS.genReturn; }

/* ⭑ THE LANE JUMP (plan 6c2, Josh 2026-09-11: "Shift+automation lane in
 * automation menu top level jumps to the bank/mode with that param on it").
 * A module parameter's lane opens that component's editor ON THE PAGE HOLDING
 * THE PARAMETER; Back from the editor's top returns to the AUTOMATION menu,
 * cursor on the lane (the same return crumb Shift+Note's hold stamps, carrying
 * the lane). Returns false — and changes nothing — when the component has no
 * module loaded any more. */
export function soundJumpToParam(track, comp, key, autoSel) {
    /* A Move bus insert (move_fx:N:fxK) lives on the bus, not a chain slot:
     * its editor is entered through the bus (move_fx keys ignore the slot). */
    const bus = /^move_fx:\d+:fx\d+$/.test(comp);
    const slot = bus ? 0 : slotIndex(track);
    if (!engineLoadedModule(slot, comp)) return false;
    GS.genReturn = { track, wasActive: false, view: -1, bank: GS.activeBank | 0,
                     latched: !!GS.bankCardLatched, autoSel };
    if (bus) soundEnterMove(track); else soundEnter(track, slot);
    ppJumpKey = { slot, comp, key };
    S.pendingAction = { t: 'open', comp };
    return true;
}
/* A track's MIDI FX or audio FX editor, straight from the bank map's module
 * pads (Josh, 2026-10-15) — what clicking that block's row on the sound menu
 * does (an empty block opens the module list), entered the way the menu is
 * entered for the track's route. The caller stamps the return crumb, so Back
 * retraces to where the map was held. */
export function soundOpenModule(track, comp) {
    if (GS.trackRoute[track] === 1) {
        soundEnterMove(track);
        if (!S.bus) return false;
        S.pendingAction = { t: 'open', comp: comp === 'midi_fx1' ? comp : S.bus.prefix + comp };
    } else {
        soundEnter(track, slotIndex(track));
        S.pendingAction = { t: 'open', comp };
    }
    return true;
}
/* The same return for the sound-mode CARDS (SOUND + CONFIG, MACROS), which the
 * jump reaches through the ordinary deferred entry: spent only when the crumb
 * came from a lane jump, so Shift+Note's retrace keeps its own screens. */
function soundLaneJumpReturn() {
    return !!(GS.genReturn && GS.genReturn.autoSel != null) && soundGestureReturn();
}

export function soundOpenGenerator(track) {
    soundEnter(track, slotIndex(track));
    if (!engineLoadedModule(S.slot, 'synth')) {
        /* NOTHING LOADED: go straight to the module picker (Josh, 2026-08-27).
         * It used to return false, and the caller dropped you on the block list
         * with a popup saying to pick one — an instruction where the picker
         * itself would do. The gesture means "edit this track's sound"; with no
         * sound yet, choosing one IS the edit.
         *
         * ⭑ Wording: INSTRUMENT since 2026-08-27. The rule that a track's
         * INSTRUMENT is its DESTINATION still holds — the destination row simply
         * carries the name now, so there is no longer a second thing competing
         * for it. Before that rename this said GENERATOR, deliberately.
         * ⚠ 118px in the header font against drawKitHeader's 124px budget. */
        S.pendingAction = { t: 'instrpick' };   /* ONE picker (2026-09-04): the generators live in the Instrument list */
        return true;
    }
    S.pendingAction = { t: 'open', comp: 'synth' };
    return true;
}

export function soundConsumeCoRunRequest() {
    const t = S.coRunRequest;
    S.coRunRequest = -1;
    return t;
}

/* Which view this screen was opened FROM. Sound mode and the bus screen are not
 * two modes of davebox — they are things you call from INSIDE a view, and the
 * view is what owns them (Josh, 2026-07-29). Both doors are the same gesture
 * split on exactly this flag: Shift+Note/Session in session view opens the
 * buses, in track view it opens that track's sound. So leaving the view you
 * called it from ends it, in BOTH directions — one rule, no special cases, and
 * you land back on the view you actually navigated to. */
export function soundEnteredInSession() { return S.enterSession; }

/* The session bus context, staged on VIEW_BUSES for the queued entry into one
 * bus (soundEnterBusFx); the list itself is retired (renderBuses). */
export function soundEnterBuses() {
    /* Flush any pending level save for the track we came from (the knob
     * itself is Move's unless Shift is held — nothing to hand back). */
    releaseVolume();
    /* ⚠ A live BUS LEVEL edit is over — mirror leaveBus. Both doors into this
     * list are an entry or a collapse, never a continuation, and leaving the
     * flag set makes the next Back a DEAD PRESS: sound mode's Back chain tests
     * busLevelEditing before VIEW_BUSES, so it silently spends the press
     * clearing a stale flag. The dirty level is queued here rather than at
     * soundExit, so it is not carried further than the edit it belongs to. */
    S.busLevelEditing = false;
    if (S.busLevelDirty) { S.busLevelDirty = false; S.pendingAction = { t: 'slotsave' }; }
    /* A screen opened on purpose: it stays until Back (no session latch to
     * hold it up since 2026-10-04 — it never yields). */
    S.active = true;
    S.enterSession = true;      /* called from SESSION view */
    S.bus = null;
    S.gmac = false;
    S.track = -1;
    S.slot = 0;
    S.busIdx = 0;
    S.view = VIEW_BUSES;
    S.presetMsg = '';
    S.dirty = true;
    log('buses: open');
}

/* ⭑ THE GLOBAL MACROS PAGE (2026-11-22): Session's MACROS bank. The track
 * MACROS bank's model exactly — sound mode open AT REST on VIEW_MACROS, so the
 * eight knobs are the macros on the session overview and a touch peeks the
 * page — under a context of its own: no track (-1), slot 0, no bus. Opened
 * SILENTLY by the tick while Session is on the bank (ui_tick); a mixer pick
 * on the map closes it. Every leg names its own track (or -1, a session bus),
 * so the engine addresses each leg through legT / legSlot, never S.track. */
export function soundEnterGlobalMacros() {
    if (!GS.sessionView) return false;
    releaseVolume();
    S.active = true;
    S.enterSession = true;      /* called from SESSION view: leaving it ends us */
    clearBusContext();
    S.gmac = true;
    S.track = -1;
    S.slot = 0;
    S.view = VIEW_MACROS;
    S.shiftHeld = GS.shiftHeld === true;
    S.touchedIdx = -1;
    S.turnedSinceTouch = false;
    resetKnobAsn();            /* knobMeta and every macro cache belong to the last context */
    S.gmPick = null;
    S.pendingWrites.length = 0;
    S.presetMsg = '';
    S.dirty = true;
    log('global macros: open');
    return true;
}
/* Sound mode is showing the GLOBAL macros (any of its screens). */
export function soundGlobalMacros() { return !!(S.active && S.gmac); }
/* ...and resting on the page itself, as the track MACROS bank rests. */
export function soundGlobalMacrosOnCard() { return !!(S.active && S.gmac && S.view === VIEW_MACROS); }

/* Straight into MASTER FX from session view (Shift + hold Note/Session, Josh
 * 2026-09-24). It is the list's own door plus the Master row's own click, so
 * Back lands on the SESSION FX list exactly as if the row had been clicked. */
export function soundEnterMasterFx() { soundEnterBusFx('master'); }

/* Straight into one effect bus — the bank pad map's FX column in Session View
 * (Josh, 2026-10-02: "3 pads for session effects"). The same door as Master
 * above, so Back lands on the SESSION FX list whichever bus it was. */
export function soundEnterBusFx(busId) {
    const bus = FX_BUSES.find((b) => b.id === busId);
    if (!bus) return false;
    soundEnterBuses();
    queueBusEntry({ t: 'bus', bus: bus, door: { kind: 'session' } });
    return true;
}
/* ⚠ Never OVER a level save soundEnterBuses queued: one action slot, and
 * overwriting it dropped a bus level edited just before the jump. The save
 * rides behind the entry (it is the whole state, not this slot's), so the
 * staging view never gets a frame of its own. */
function queueBusEntry(a) {
    const prev = S.pendingAction;
    S.pendingAction = prev && prev.t === 'slotsave' ? Object.assign({}, a, { then: prev }) : a;
}

function enterBus(bus, door) {
    S.busDoor = door || null;
    S.bus = bus;
    S.slot = 0;
    S.blockIdx = 0;
    S.pickRow = 0;
    S.view = VIEW_BLOCKS;
    refreshBlockNames();
    log('bus: ' + bus.id);
}

/* Back at a bus's top follows the DOOR its opener stated (S.busDoor) — never
 * `S.slot`: inferring it once sent Back from a Master FX effect to a TRACK's
 * sound page, because slot 0 is a valid slot. A session door (the map's FX
 * pads, Shift + Note/Session, the session mixer's sends) closes out. */
function leaveBus() {
    S.busLevelEditing = false;
    if (S.busLevelDirty) { S.busLevelDirty = false; S.pendingAction = { t: 'slotsave' }; }
    /* A MOVE bus was entered from a TRACK, not from the session FX list, so its
     * one level up is out of sound mode entirely — sending it to VIEW_BUSES would
     * drop you into the session's Master/Send list, which you never asked for. */
    if (S.bus && S.bus.kind === 'move') { soundExit(); return; }
    /* ⭐ THE SECOND DOOR (Josh, 2026-09-10): "shift+click on send a/b should
     * land you on the corresponding send fx menu. from there, back should take
     * you back to the track's sound menu." So Back follows the DOOR, which the
     * opener stated — never `S.slot`, which is what made this ambiguous last
     * time (see above). */
    const door = S.busDoor;
    S.busDoor = null;
    S.bus = null;
    /* MIX card / session mixer doors (Josh, 2026-10-01: touch a send knob and
     * click, "just like shift+send in track configuration menu"): Back goes
     * back to the card you clicked on. */
    if (door && door.kind === 'mix') {
        S.slot = door.slot;
        S.bus = door.bus || null;
        S.view = VIEW_PROMPT;
        S.dirty = true;
        return;
    }
    if (door && door.kind === 'track') {
        S.slot = door.slot;
        /* ⚠ AND the bus it was on: a Move track's sends are rows of its MOVE
         * bus, and without this Back from that send landed on a chain slot's
         * menu instead of the Move bus menu it came from. */
        S.bus = door.bus || null;
        S.blockIdx = door.block | 0;
        S.view = VIEW_BLOCKS;
        refreshBlockNames();
        /* Back onto the row you left from, so the send you were setting is
         * still under the cursor. The list is rebuilt, so clamp. */
        const rows = S.pickRows || [];
        S.pickRow = Math.max(0, Math.min(rows.length - 1, door.row | 0));
        S.dirty = true;
        return;
    }
    /* ⭑ The Session effects LIST is gone (Josh, 2026-10-04: "No more session
     * effects menu since we can enter master, send a/b directly from pads -
     * we don't need back to go back to the session menu from there. just
     * have it close out at the top level of each effect chain's menu"): Back
     * at a bus's top closes out to the Session overview, whichever session
     * door it came in by. */
    soundExit();                        /* the overview: the mixer page shows on touch */
    GS.screenDirty = true;
    forceRedraw();
}

/* The picker's rows, dispatched by `kind` like every other list here.
 *
 * A TRACK context lists its blocks plus the slot's settings. A BUS context
 * lists only its four FX blocks — a bus has no slot to configure, and it is
 * reached from the session view rather than from any track. */
/* COMPONENTS is keyed by plain chain names; a bus component (`master_fx:fx2`)
 * browses the same audio-FX catalogue, so it resolves to the fx spec. */
/* moduleIdOf now lives in ui_discover.mjs — the browser list needs it too. */

function specKeyFor(comp) {
    return COMPONENTS[comp] ? comp : 'fx1';
}

/* Move the pick cursor by `delta`, stepping OVER grouping rules — they are real
 * rows so the list geometry stays a simple grid, but they are not stops. Bounded
 * by the row count so a list of nothing but rules cannot spin. */
function pickStep(delta) {
    const n = S.pickRows.length;
    if (!n) return 0;
    let i = S.pickRow;
    for (let guard = 0; guard < n; guard++) {
        i = listMove(n, i, delta);
        if (!S.pickRows[i] || S.pickRows[i].kind !== 'div') return i;
    }
    return S.pickRow;
}

/* ⭐ THE TRACK'S OWN SETTINGS, AT THE FOOT OF ITS MENU (Josh, 2026-09-19:
 * "Move track “config” submenu items to the bottom of the menu itself with a
 * divider between them and what's now the bottom of the list").
 *
 * They were behind a `Config` door. This dissolves the door: the rows land
 * inline, below everything else, behind one rule. ⭑ Note what this is NOT — a
 * SECOND home for these settings. The door is gone, so there is still exactly
 * one place each of them lives, which is the rule the 08-13 pass established
 * when they were pulled out of the global menu (see ui_menu.mjs).
 *
 * ⚠ configRows() is built PER CALL because which rows apply depends on the
 * track's pad mode and route, and both change under this screen — so this must
 * stay a call from buildPickRows, never a cached tail. */
function pushConfigRows(rows, t) {
    const cfg = configRows(t);
    if (!cfg.length) return;
    rows.push({ kind: 'div' });
    for (const c of cfg) rows.push({ kind: 'cfg', label: c.label, spec: c });
}

/* Is the screen showing a CONDUCTOR's own track? Conduct tracks emit nothing,
 * so every row backed by the chain or the mixer is inert on one.
 * ⚠ Not for a SESSION bus (Master/Send): those are not a track at all, and
 * S.track is -1 there. */
function conductorMenu() {
    return !soundIsGlobal() && S.track >= 0 && GS.trackPadMode[S.track] === PMC;
}

/* ⭑ THE TRACK SOUND MENU'S ORDER AND GROUPS (Josh, 2026-09-24, laid out with
 * the Sound menu arranger). Each track type builds the rows it HAS; this puts
 * them in one order, with a rule between groups that are present. Mute and Solo
 * left the menu — the Mute button owns them. A row this table does not name
 * keeps its place at the end, so a new row can never silently vanish. */
const TRACK_MENU_GROUPS = [
    /* MIDI FX ABOVE the instrument (Josh, 2026-10-15: "to better represent
     * signal flow") — notes reach the instrument through it. Landing stays on
     * the instrument row (pickHomeRow). */
    ['MIDI FX', 'Instmt/Dest', 'FX'],
    ['Volume', 'Pan', 'Send A', 'Send B', 'Buses'],
    ['Presets'],
    ['LFOs'],
    ['Mode', 'Layout'],
    ['Transpose', 'VelIn', 'AftTch'],
    ['Looper', 'Mute Mode'],             /* what the track's notes do: looped, muted */
    ['Grv Amt', 'Grv Timing', 'Grv Velocity', 'Grv Random'],
    ['Export to MIDI', 'Flatten track...'],   /* the one-shot actions on the clips */
    ['Parallel'],
];
const TRACK_MENU_DROPPED = { muted: true, soloed: true };
function trackMenuSlot(r) {
    if (r.kind === 'trackto') return 'Instmt/Dest';
    if (r.kind === 'block') return r.label === 'MIDI FX' ? 'MIDI FX' : 'FX';
    if (r.kind === 'modbus') return 'Buses';
    if (r.kind === 'patches') return 'Presets';
    if (r.kind === 'settings') return 'LFOs';
    return r.label;                               /* buslevel / cfg: by name */
}
/* Where a fresh landing on the menu rests: the INSTRUMENT row (Josh,
 * 2026-10-15: "any defaults that apply to landing on instrument should remain
 * unchanged" — it was row 0 until MIDI FX moved above it), else the top. */
function pickHomeRow(pr) {
    const i = (pr || []).findIndex((r) => r.kind === 'trackto');
    return i >= 0 ? i : 0;
}
function orderTrackMenu(rows) {
    const bySlot = new Map(), extra = [];
    const known = new Set([].concat(...TRACK_MENU_GROUPS));
    for (const r of rows) {
        if (r.kind === 'div') continue;
        if (r.kind === 'buslevel' && r.spec && TRACK_MENU_DROPPED[r.spec.key]) continue;
        const k = trackMenuSlot(r);
        if (!known.has(k)) { extra.push(r); continue; }
        if (!bySlot.has(k)) bySlot.set(k, []);
        bySlot.get(k).push(r);                    /* FX 1..4 keep their own order */
    }
    const out = [];
    const groups = TRACK_MENU_GROUPS.map((g) => [].concat(...g.map((k) => bySlot.get(k) || [])));
    if (extra.length) groups.push(extra);
    for (const g of groups) {
        if (!g.length) continue;
        if (out.length) out.push({ kind: 'div' });
        out.push(...g);
    }
    return out;
}

function buildPickRows() {
    const rows = [];
    if (S.bus) {
        /* A Move bus leads with its instrument: the thing you came to edit is
         * Move's own synth, and the inserts hang off it exactly as a slot's FX
         * hang off its sound generator. Jog-click hands over to Move's editor
         * (co-run) — there is no module to browse, Move owns that voice. */
        if (S.bus.kind === 'move') {
            /* A Move-routed track is still a TRACK: its destination belongs at
             * the top of its screen exactly as on a Schwung one. Without this
             * the bus flavour had no `Track to` at all, so a Move track could
             * not be re-routed from Track Control — the same gap the EXT case
             * had, in the other flavour. ⚠ Master/Send buses do NOT get it:
             * they are entered from the session FX list, not from a track. */
            rows.push({ kind: 'trackto', label: INSTR_ROW_LABEL });
        }
        /* ⭐ A CONDUCTOR HAS NO SOUND TO SHAPE — see conductorMenu(). Its bus is
         * parked exactly as its chain is, so the effects and the mixer position
         * below would all be backed by something that cannot be heard. */
        if (!conductorMenu()) {
        /* MIDI FX on a Move track: the track's own chain slot is parked (its
         * instrument is Move's), so the slot's MIDI FX block is borrowed — the
         * engine plays the track through it and sends the result on to Move
         * (syncTrackMidiFx). The row opens that block through mfxDoorEnter. */
        if (S.bus.kind === 'move') rows.push({ kind: 'block', comp: 'midi_fx1', label: 'MIDI FX' });
        for (const n of BUS_BLOCKS) {
            rows.push({ kind: 'block', comp: S.bus.prefix + 'fx' + n, label: 'FX ' + n });
        }
        /* The bus's own levels sit WITH the effects rather than behind a
         * settings screen: for a send the return is the control you reach for
         * most, and a Move bus's three are the only slot-ish settings it has.
         * Master declares none; see the note on FX_BUSES. */
        for (const lv of (S.bus.levels || [])) {
            rows.push({ kind: 'buslevel', label: lv.label, spec: lv });
        }
        }
        /* A Move TRACK's menu has the CONFIG door too (Josh, 2026-09-04): mode,
         * layout, transpose, velocity in — davebox-side settings that apply to
         * a Move track as much as a Schwung one. A Master/Send bus is not a
         * track and has none. configRows reads davebox's own state only. */
        /* LFOs on a MOVE track (Block 5, Josh 2026-09-10: "add lfos to move
         * tracks b/c they can target the move bus's effects"). The reason is
         * the whole point — a Move bus carries real effects, so there IS
         * something to modulate; the restriction was ours. Same door, same
         * editor, backed by the host's per-bus rack LFOs.
         * ⚠ Move buses only. A Master/Send bus is not a track, and although the
         * host does carry master-FX LFOs, no dAVEBOx screen has ever exposed
         * them — offering that here would be a separate feature, not this one. */
        if (S.bus.kind === 'move' && !conductorMenu()) rows.push({ kind: 'settings', label: 'LFOs' });
        if (S.bus.kind === 'move') pushConfigRows(rows, S.track);
    } else {
        rows.push({ kind: 'trackto', label: INSTR_ROW_LABEL });
        /* ⭐⭐ A CONDUCTOR'S MENU IS ITS TYPE AND ITS OWN SETTINGS, nothing else
         * (Josh, 2026-09-19: "conductor doesn't need fx slots or mixer
         * controls"). It emits no notes, so there is no signal for a chain to
         * process and no mixer position for it to occupy — the same reasoning
         * that gives a MIDI track the same short screen, and it holds whatever
         * route is PARKED behind the Conductor.
         * ⚠ The LFOs and Presets rows go with them rather than being left
         * stranded: both address the parked chain, so a preset that loads
         * effects you cannot see would be worse than not offering it. They come
         * back with the instrument. */
        if (conductorMenu()) { pushConfigRows(rows, S.track); S.pickRows = orderTrackMenu(rows); S.pickRow = pickHomeRow(S.pickRows); S.pickLandHome = false; return; }
        /* An EXT-routed track (MIDI out, or playing another track's instrument)
         * has no chain and no bus, so it has no sound to show and no mixer
         * position to set — every other row here would be backed by nothing.
         *
         * The screen is therefore just its destination. That is not a
         * placeholder: it is what an EXT track HAS, and it is the row you need
         * to route it back. Track Control stays open on these tracks precisely
         * so that is reachable (see the follow in ui_tick). */
        /* A MIDI-routed track has no chain and no bus, but it IS a track, and
         * davebox's own per-track settings — mode, layout, transpose, velocity
         * in, aftertouch — apply to a note stream leaving the port as much as
         * to one entering a chain (Josh, 2026-09-05, item 14: "anything from
         * the other track type sound menus that would also apply"). So the
         * screen is its destination plus the CONFIG door, exactly as a Move
         * track's is. configRows itself decides which rows a MIDI track gets. */
        if (GS.trackRoute[S.track] === 2) {
            /* MIDI FX on a MIDI track — the parked slot's block, borrowed as
             * on a Move track; the result leaves by the port. */
            rows.push({ kind: 'block', comp: 'midi_fx1', label: 'MIDI FX' });
            pushConfigRows(rows, S.track);
            S.pickRows = orderTrackMenu(rows); S.pickRow = pickHomeRow(S.pickRows); S.pickLandHome = false; return;
        }
        /* ⭑ No Generator row (Josh, 2026-09-04): the INSTRUMENT row is the
         * generator's door now — click enters it, Shift+click picks another —
         * exactly the block row's own grammar, on the row that names it. */
        for (const i of S.blockRows) {
            if (BLOCKS[i].comp === 'synth') continue;
            /* Audio: nothing on the track receives MIDI (Q4). */
            if (padSampled(GS.trackPadMode[S.track]) && /^midi_fx/.test(BLOCKS[i].comp)) continue;
            rows.push({ kind: 'block', comp: BLOCKS[i].comp, label: BLOCKS[i].label, blockIdx: i });
        }
        /* The slot's LEVELS, inline and immediately after the chain — the same
         * five rows a Move bus shows, in the same place, because a slot and a
         * bus are alternative occupants of one mixer position. They sat behind
         * a settings door until now, which meant the identical controls read
         * one way on a Move track and another on a Schwung one.
         *
         * Sends are capability-gated: a host without send buses would otherwise
         * offer two rows backed by nothing.
         *
         * ⭐ BUSES — only for a module that actually SPLITS, and the gate is a
         * TRI-STATE, not a boolean (ModBus.modBusDoorState):
         *
         *   'open'     the module declares voices — offer the door
         *   'absent'   it answered and declares none — never offer it
         *   'unknown'  the read did not complete — offer nothing YET
         *
         * ⚠⚠ 'unknown' MUST NOT be treated as 'absent'. probeCaps' `has()`
         * helper collapses the two, and doing that here would let ONE timed-out
         * read on entry tell the user this module has no buses, permanently and
         * with nothing on screen to contradict it. The refresh runs on the next
         * entry, so an unknown resolves itself rather than latching.
         *
         * Placed inline with the levels, right below Send B and above Mute
         * (Josh, 2026-09-15: "'Buses' row moves up to just below Send B level,
         * before Mute") — not with the other doors below. It still has kind
         * 'modbus', so the door-opening/select logic elsewhere is unaffected;
         * only its position in `rows` changed. */
        for (const lv of SLOT_LEVELS) {
            if (lv.cap === 'sends' && !S.capSends) continue;
            rows.push({ kind: 'buslevel', label: lv.label, spec: lv });
            if (lv.key === 'send_b' && ModBus.modBusDoorState(S.modBus) === 'open')
                rows.push({ kind: 'modbus', label: ModBus.MODBUS_LABEL });
        }
        /* Doors last, presets last of all (Josh). "Presets" not "patches" in
         * user-facing text — the store is still the host's patches/ dir. */
        /* 'LFOs', not 'Sound Control' (Josh, 2026-09-04): the Knobs row moved
         * to the MACROS bank, so the LFOs are all that is behind this door. */
        rows.push({ kind: 'settings', label: 'LFOs' });
        rows.push({ kind: 'patches',  label: 'Presets' });
        pushConfigRows(rows, S.track);
    }
    /* ---- grouping rules, each on a row of its own ----
     *
     * Three groups: DESTINATION | the chain | the mixer position — and then the
     * doors, which are left unseparated (Josh: no rules between the submenus).
     *
     * Inserted by ROLE, not index: which rows exist varies with flavour, the FX
     * capability probe and the sends gate, so a fixed index would put a rule in
     * the wrong place on half the hosts. Never after the last row.
     *
     * ⚠ These are REAL rows, so every index-based path has to step over them —
     * see pickStep() and the cursor restore below. */
    if (S.bus && S.bus.kind !== 'move') {
        /* A SESSION bus (Master / Send FX) keeps its own short list. */
        const _lastOf = (k) => { let i = -1; rows.forEach((r, n) => { if (r.kind === k) i = n; }); return i; };
        const _after = [_lastOf('trackto'), _lastOf('block'), _lastOf('buslevel')]
            .filter(i => i >= 0 && i < rows.length - 1)
            .sort((a, b) => b - a);                 /* descending: splice from the end */
        for (const i of _after) rows.splice(i + 1, 0, { kind: 'div' });
        S.pickRows = rows;
    } else {
        S.pickRows = orderTrackMenu(rows);
    }
    /* Keep the cursor on the component it was on — the row INDEX shifts when a
     * host lacks fx3/4, and a bus context has different rows entirely. */
    /* ⭑ The generator has no block row since 2026-09-04 — its component
     * lands on the INSTRUMENT row, which is its door (Josh: "it landed on the
     * generator item. now it needs to land on instrument"). */
    const pr = S.pickRows;
    const at = S.comp === 'synth'
        ? pr.findIndex(r => r.kind === 'trackto')
        : pr.findIndex(r => r.kind === 'block' && r.comp === S.comp);
    if (S.pickLandHome) { S.pickLandHome = false; S.pickRow = pickHomeRow(pr); }
    else if (at >= 0) S.pickRow = at;
    if (S.pickRow >= pr.length) S.pickRow = pickHomeRow(pr);
    /* Never rest on a rule. */
    if (pr[S.pickRow] && pr[S.pickRow].kind === 'div') S.pickRow = pickStep(1);
}

function probeCaps() {
    const has = (v) => v !== null && v !== undefined && v !== '';
    S.capFx34  = has(engineGet(S.slot, 'fx3', 'bypassed')) ||
                 has(engineGet(S.slot, 'fx4', 'bypassed'));
    S.capSends = has(engineGetSlotParam(S.slot, 'send_a'));
    /* ⚠⚠ NOT THROUGH `has()`. That helper is `v !== null && v !== undefined &&
     * v !== ''`, which collapses "the read did not finish" into "the module
     * declares none" — harmless for send_a, where the next entry re-probes, and
     * NOT harmless here, because this answer decides whether a DOOR exists.
     * modBusRefreshSplit keeps the three answers apart; buildPickRows offers the
     * row only on 'open'. One round trip, on entry and retarget, beside the
     * three already here. */
    ModBus.modBusRefreshSplit(S.modBus, S.slot);
    S.blockRows = [];
    for (let i = 0; i < BLOCKS.length; i++) {
        const c = BLOCKS[i].comp;
        if (!S.capFx34 && (c === 'fx3' || c === 'fx4')) continue;
        S.blockRows.push(i);
    }
    /* ⚠ Deliberately does NOT set S.slotRows. The settings screen owns its own
     * row set (openSlotCfg picks Sound Control or Config), and probeCaps runs on
     * entry and on every retarget — assigning here would swap the rows out from
     * under an open Config list on a track change. The sends gate that used to
     * live here now applies to the top-level LEVEL rows (see buildPickRows). */
    log('caps: fx34=' + (S.capFx34 ? 1 : 0) + ' sends=' + (S.capSends ? 1 : 0) +
        ' buses=' + ModBus.modBusDoorState(S.modBus));
}

/* ---- slot settings: read, edit, persist ---- */

function openSlotCfg(keepCursor, which) {
    /* One screen, two row sets. `which` is remembered so a return from a
     * sub-editor (Knobs, LFO) reopens the list it came from rather than
     * whichever was opened last. */
    /* ⚠ ONE row set since 2026-09-19. This screen used to host the track's
     * CONFIG rows as well, chosen by `S.cfgWhich`; those are inline at the foot
     * of the sound menu now (pushConfigRows), so `which` survives only as the
     * argument callers still pass and there is nothing left to switch on. */
    S.slotRows = SOUND_CONTROL;
    S.slotCfgVals = S.slotRows.map(s => {
        if (s.sub) return 0;            /* no stored param behind these rows */
        /* A row with `get` owns its own value (davebox state + the DSP); one
         * without it is backed by a host slot param. */
        if (s.get) { const g = s.get(); return isFinite(g) ? g : 0; }
        const raw = parseFloat(engineGetSlotParam(S.slot, s.key));
        return isFinite(raw) ? raw : 0;
    });
    /* Returning from a sub-editor keeps the cursor on the row that opened it. */
    if (!keepCursor) S.slotCfgIdx = 0;
    S.slotCfgEditing = false;
    S.slotCfgDirty = false;
    S.view = VIEW_SLOTCFG;
    S.dirty = true;
}

/* The sound menu's level row being edited — a Move bus's Volume/Pan, or a
 * chain slot's through queueSlotCfgWrite. Extracted from soundOnCC's jog branch
 * unchanged so a test can drive the REAL step: with it inline, reverting Volume
 * here to linear left the entire suite green, because nothing reached it. */
/* One detent on an inline config row. Same clamping as the settings screen —
 * literally the same function (cfgStepValue) — so the two cannot drift.
 *
 * ⚠ A COMMIT-ON-CLICK ROW ONLY PREVIEWS. `Mode` converts the track behind a
 * confirm, so scrolling past a value must not apply it; the click commits. That
 * rule came with the row and has to survive the move, or jogging through the
 * list would convert tracks on the way past. */
/* The row an in-flight edit belongs to, or null if it no longer exists.
 *
 * ⚠⚠ IDENTIFIED BY KEY, NOT BY CURSOR POSITION. This list is rebuilt under the
 * cursor — `names` refreshes fire from solo changes and module loads, and which
 * config rows exist depends on pad mode and route, so a rebuild can change the
 * row COUNT. An edit remembered only as "row 11 is being edited" would then
 * commit a Transpose preview into whatever row 11 had become. */
function cfgRowLive() {
    if (!S.cfgRowEditing) return null;
    const r = S.pickRows[S.pickRow];
    if (r && r.kind === 'cfg' && r.spec.key === S.cfgRowKey) return r;
    S.cfgRowEditing = false; S.cfgRowPreview = null; S.cfgRowKey = null;
    return null;
}

function cfgRowStep(delta) {
    const r = cfgRowLive();
    if (!r) return;
    const spec = r.spec;
    const cur = (S.cfgRowPreview !== null) ? S.cfgRowPreview : spec.get();
    const v = cfgStepValue(spec, cur, delta);
    if (v === cur) return;
    if (spec.commitOnClick) { S.cfgRowPreview = v; S.dirty = true; return; }
    spec.set(v);
    S.dirty = true;
}

function busLevelStep(delta) {
    const r = S.pickRows[S.pickRow];
    if (!r || r.kind !== 'buslevel') return;
    const sp = r.spec;
    /* ⭑ Volume steps on the FADER LAW, keeping its 40-step throw. */
    let v = sp.fader ? faderStep(r.val, delta > 0 ? 1 : -1, sp.max / sp.step)
                     : Math.round((r.val + (delta > 0 ? sp.step : -sp.step)) * 1000) / 1000;
    if (v < sp.min) v = sp.min;
    if (v > sp.max) v = sp.max;
    if (v !== r.val) {
        r.val = v;
        if (sp.key === 'volume') volumeMirror(v, 'row');
        S.busLevelDirty = true;
        /* Queued like every write here — this is the MIDI handler. */
        if (sp.slot) queueSlotCfgWrite(sp.key, v, !!sp.int);
        else queueWrite(sp.key, lvWire(sp.key, v), sp.comp);
    }
}

/* ⚠ Test hooks for the two SOUND-MENU level paths. They set the sound-local
 * state each step reads (this module keeps its OWN `S` — see
 * soundRequestModulePickForTest) and then call the real function. Before these
 * existed, reverting Volume to linear on BOTH paths left the suite green. */
export function soundBusLevelStepForTest(spec, val, delta) {
    S.pickRows = [{ kind: 'buslevel', spec, val }];
    S.pickRow = 0;
    busLevelStep(delta);
    return S.pickRows[0].val;
}
export function soundSlotCfgStepForTest(row, val, delta) {
    S.slotRows = [row];
    S.slotCfgIdx = 0;
    S.slotCfgEditing = true;
    S.slotCfgVals = [val];
    slotCfgStep(delta);
    return S.slotCfgVals[0];
}
/* The declarations the menus actually use, so a test steps the REAL spec
 * rather than one it wrote itself. */
export function soundVolumeSpecsForTest() {
    const mb = moveBusFor(0);
    return { slot: SLOT_LEVELS.find(l => l.key === 'volume'),
             bus: mb && mb.levels ? mb.levels.find(l => l.key === 'volume') : null };
}

/* ONE DETENT on a settings row's value. Pure: the row spec and the current
 * value in, the new value out.
 *
 * ⭑ Extracted 2026-09-19 because there are now TWO surfaces that step these
 * rows — the settings screen and the sound menu's own inline config rows — and
 * the clamping rules must not be able to differ between them. Everything here
 * was previously inline in slotCfgStep. */
export function cfgStepValue(s, cur, delta) {
    if (s.opts) {
        /* Enum: step the option list, CLAMPED at the ends. This used to wrap,
         * with a comment defending it for short closed sets — overridden by
         * Josh 2026-08-23: settings values stop at the beginning and end of
         * their lists, everywhere, so a scroll can never overshoot onto the
         * opposite extreme. (An end is one detent away from anywhere in a
         * 3-option set; nothing is stranded.) */
        const i = s.opts.indexOf(cur);
        return s.opts[Math.max(0, Math.min(s.opts.length - 1, i + (delta > 0 ? 1 : -1)))];
    }
    let v;
    /* ⭑ Volume steps on the FADER LAW, keeping its 40-step throw. */
    if (s.fader) v = faderStep(cur, delta > 0 ? 1 : -1, s.max / s.step);
    else {
        v = cur + (delta > 0 ? s.step : -s.step);
        if (s.int) v = Math.round(v);
        else v = Math.round(v * 1000) / 1000;  /* keep 0.05 steps from drifting */
    }
    if (v < s.min) v = s.min;
    if (v > s.max) v = s.max;
    return v;
}

function slotCfgStep(delta) {
    const s = S.slotRows[S.slotCfgIdx];
    if (!S.slotCfgEditing || !s || s.sub) {
        S.slotCfgIdx = listMove(S.slotRows.length, S.slotCfgIdx, delta);
        S.slotCfgEditing = false;
        return;
    }
    const v = cfgStepValue(s, S.slotCfgVals[S.slotCfgIdx], delta);
    if (v === S.slotCfgVals[S.slotCfgIdx]) return;
    S.slotCfgVals[S.slotCfgIdx] = v;
    /* A row with `set` applies immediately and is persisted by whatever that
     * setter uses (the DSP param, or the sidecar). Only slot-backed rows go
     * through the queue and the chain save.
     * ⚠ Except a commit-on-click row: scrolling it must PREVIEW, never apply —
     * passing over `Drums` would otherwise convert the track. */
    if (s.commitOnClick) { S.dirty = true; return; }
    if (s.set) { s.set(v); S.dirty = true; return; }
    S.slotCfgDirty = true;
    queueSlotCfgWrite(s.key, v, !!s.int);
}

/* Queued like every other write here: this runs in the MIDI handler.
 * Slot captured at QUEUE time, same reason queueWrite does it: sound mode
 * can retarget to another track before the drain, and a send raised against
 * one slot must not land in the one that replaced it. */
/* Chain-level twin of queueSlotCfgWrite: same queue, bare-key namespace. */
/* `slot` defaults to the CURRENT one, which is right for every knob-turn caller.
 * ⚠ Pass it explicitly when the write belongs to a slot the user may have
 * navigated away from before the drain — a deferred confirm, say. The queue is
 * drained later, so capturing S.slot at drain time would write to whatever slot
 * is showing THEN (the comment on queueSlotCfgWrite below says the same thing
 * about retargeting). */
function queueChainWrite(key, val, slot) {
    const sl = (slot === undefined) ? S.slot : slot;
    for (const w of S.pendingSlotWrites) {
        if (w.chain && w.key === key && w.slot === sl) { w.val = val; return; }
    }
    S.pendingSlotWrites.push({ slot: sl, key: key, val: val, chain: true });
}

/* No `comp` argument: the only writer that addressed a component namespace
 * from this queue was the MPE row's `synth:mpe_enabled`, which went with it.
 *
 * `isInt` rides on the queued item rather than being looked up from a row table
 * at drain time. There are THREE drains (tick, the leave-flush, and the
 * per-tick queue) and each used to re-find the row to decide int-vs-fixed — so
 * a row that moved out of that table silently started writing "1.000" where the
 * host parses with atoi, and a mute would read as a level. The producer is the
 * one place that knows. */
function queueSlotCfgWrite(key, val, isInt) {
    for (const w of S.pendingSlotWrites) {
        if (w.key === key && w.slot === S.slot && !w.chain) { w.val = val; return; }
    }
    S.pendingSlotWrites.push({ slot: S.slot, key: key, val: val, int: !!isInt });
}

/* Saving is a synchronous whole-chain file write, so it happens on LEAVING the
 * screen — one gesture boundary that can't be mistaken, unlike "no writes
 * pending this tick", which fires in the gaps between jog detents. */
function closeSlotCfg() {
    if (S.slotCfgDirty) {
        S.slotCfgDirty = false;
        S.pendingAction = { t: 'slotsave' };
    }
    S.view = VIEW_BLOCKS;
    S.dirty = true;
}

function drainSlotWrites() {
    const q = S.pendingSlotWrites;
    if (!q.length) return;
    for (let n = 0; n < WRITES_PER_TICK && q.length; n++) {
        const w = q.shift();
        /* Chain-level keys (knob_N_*, lfoN:*) go through BARE — they are not
         * in the slot: namespace (see engineSetChainParam). */
        if (w.chain) { engineSetChainParam(w.slot, w.key, String(w.val)); continue; }
        engineSetSlotParam(w.slot, w.key, w.int ? String(w.val) : lvWire(w.key, w.val));
    }
}

/* ---- MODULE BUSES: the group list ---------------------------------------
 *
 * Rows come from bus_model (via ModBus.modBusRows) so this screen and the
 * writes cannot disagree about what a slot holds or what it is called. The
 * value column carries the insert summary and both send levels.
 *
 * ⚠ AN UNRESOLVED CONFIG DRAWS "Reading...", NOT AN EMPTY LIST. An empty list
 * is a claim — "this slot has no buses" — and a read that did not complete
 * makes no claim at all. The two look the same for one frame and must never be
 * the same on screen.
 */
/* The bus VIEW_MODBUS_GROUP is on, or null. One lookup, because four call
 * sites indexing config.buses by hand is four chances to read a hole. */
function modBusCur() {
    const cfg = S.modBus && S.modBus.config;
    if (!cfg || cfg.unresolved) return null;
    const b = cfg.buses[S.modBusGroup];
    return (b && b.present) ? b : null;
}
function modBusGroupName() { const b = modBusCur(); return b ? b.name : 'Bus'; }

/* The row object the model's helpers take — the LIST row, not the raw config
 * entry, so busSendValue and busActionItems see what they expect. */
function modBusCurRow() {
    const rows = ModBus.modBusRows(S.modBus, engineModuleAbbrev);
    return rows.find((r) => r.kind === 'bus' && r.index === S.modBusGroup) || null;
}

function renderModBus() {
    const cfg = S.modBus && S.modBus.config;
    if (!cfg || cfg.unresolved) {
        renderInChain([{ label: 'Reading...', hdr: true }], 0);
        return;
    }
    const rows = ModBus.modBusRows(S.modBus, engineModuleAbbrev);
    if (!rows.length) {
        /* Resolved and genuinely empty is a real state: the module splits, but
         * nothing has been grouped yet. The New row below is the way out of it,
         * so this only shows if even that is gone (the cap), which cannot
         * happen at zero — kept as an honest fallback rather than a blank. */
        renderInChain([{ label: 'No buses', hdr: true }], 0);
        return;
    }
    renderInChain(rows.map((r) => (r.kind === 'new'
        ? { label: ModBus.modBusRowLabel(r), hdr: true }             /* creates at once: no mark */
        : { label: ModBus.modBusRowLabel(r), hdr: true,
            value: modBusRowValueNamed(r), chevron: true })),
        S.modBusIdx);
}

/* A bus row's value with its inserts named in full, fitted to the column
 * (ModBus.namedBusValue). */
function modBusRowValueNamed(r) {
    const b = (S.modBus && S.modBus.config && S.modBus.config.buses || []).find((x) => x && x.index === r.index);
    const names = ((b && b.fx) || []).filter((e) => e && e.module).map((e) => engineModuleDisplayName(e.module));
    return ModBus.namedBusValue(names, r.sends);
}

/* ---- one bus's actions --------------------------------------------------
 *
 * The items come from bus_model, so this screen cannot offer an action the
 * writes do not implement. Sends are int rows edited in place (the same
 * two-stage click davebox uses everywhere: click to take the jog, click to
 * release it); the rest are doors.
 */
function renderModBusGroup() {
    const row = modBusCurRow();
    if (!row) { renderInChain([{ label: 'Reading...', hdr: true }], 0); return; }
    if (S.modBusConfirm) {
        renderInChain([
            { label: 'Delete ' + row.name + '?', hdr: true },
            { label: 'Cancel', hdr: true },
            { label: 'Delete', hdr: true },
        ], S.modBusConfirmIdx + 1);
        return;
    }
    const items = ModBus.modBusActionItems(row);
    renderInChain(items.map((it, i) => (it.type === 'int'
        ? { label: it.label, hdr: true,
            value: String(ModBus.modBusSendValueForRow(row, it.id)),
            editing: i === S.modBusActIdx && S.modBusEditing }
        /* the row marks (Josh, 2026-12-03): Rename and Delete ask first
         * (the keyboard, the Cancel / Delete rows), the rest open a list */
        : (it.id === 'rename' || it.id === 'delete')
        ? { label: it.label + '...', hdr: true }
        : { label: it.label, hdr: true, chevron: true })),
        S.modBusActIdx);
}

/* ---- a bus's voices -----------------------------------------------------
 *
 * Every voice the module declares, then every id this bus holds that no longer
 * resolves. The value column says WHOSE a voice is — "*" for this one, another
 * bus's NAME when it belongs to one — so assigning is an informed choice
 * rather than a surprise: a voice renders into exactly one buffer, so taking it
 * MOVES it.
 *
 * ⚠ An orphan is a ROW, not a hidden count. Its id is all that is left of it
 * and clearing it is the only thing that clears the count, so it has to be
 * reachable.
 */
/* ---- a bus's INSERTS -----------------------------------------------------
 *
 * davebox's block-row grammar, scoped to the bus: Click enters the loaded
 * module's editor, Shift+Click changes it, and a `+` adds. That is deliberately
 * the SAME grammar the track's own FX rows use — stock draws this as a
 * horizontal chain diagram, and the davebox equivalent of a chain is its rows.
 *
 * ⚠ POSITIONAL, so the list is the occupied positions plus ONE `+` — not eight
 * rows of "--". A hole left by a removed insert keeps its row and reads "--",
 * because the config is never compacted and neither may the picture of it.
 */
/* The insert row's right-hand value must say what the effect IS, the same as
 * the Sound menu's own block rows (`refreshBlockNames`: r.name =
 * moduleIdOf(...)) — not a 2-letter abbreviation, which is what
 * engineModuleAbbrev was doing here.
 *
 * ⚠⚠ THE ACTUAL BUG behind the device screenshot ("FX 1  >" with NO name at
 * all) was never the abbreviation, though — it is that `drawKitList`'s
 * `chevron` and `value` are MUTUALLY EXCLUSIVE (its own docstring: "rows:
 * { label, value?, qual?, chevron? ('>') }"; the row loop does
 * `row.chevron ? '>' : (row.value ...)`). The old row set BOTH
 * `value: (name || abbrev || c.module)` AND `chevron: !!c.module` — for any
 * loaded insert `chevron` was true, so drawKitList drew '>' and threw the
 * value away UNCONDITIONALLY. The abbreviation would never have been visible
 * either, regardless of what it resolved to. Fixed the same way the
 * `trackto` row already does it (`r.gen + ' >'`): fold the door marker INTO
 * the value string and never set `chevron` alongside a value.
 *
 * Capped to MOD_BUS_INSERT_VALUE_MAX_W so a long module name is cut short on
 * the right rather than crushing the "FX N" label down to nothing —
 * drawKitList shrinks the LABEL to make room for whatever width the VALUE
 * claims, so the value has to self-limit.
 *
 * Pure (no S, no engine reads) so it is unit-testable without the render
 * harness — insertName/moduleRaw are exactly what the caller below already
 * has in hand. */
const MOD_BUS_INSERT_VALUE_MAX_W = 80;
const MOD_BUS_INSERT_DOOR_MARK = ' >';
export function modBusInsertDisplayValue(insertName, moduleRaw) {
    if (!moduleRaw) return '--';
    const markW = mvWidth(MOD_BUS_INSERT_DOOR_MARK);
    let t = String(insertName || engineModuleDisplayName(moduleIdOf(moduleRaw)) || moduleRaw).toUpperCase();
    while (t.length > 1 && mvWidth(t) + markW > MOD_BUS_INSERT_VALUE_MAX_W) t = t.slice(0, -1);
    return t + MOD_BUS_INSERT_DOOR_MARK;
}

function renderModBusChain() {
    const rows = ModBus.modBusChainRows(S.modBus, S.modBusGroup);
    if (!rows.length) { renderInChain([{ label: 'Reading...', hdr: true }], 0); return; }
    /* a loaded insert: the click edits it, Shift + click changes the module */
    const _c = rows[S.modBusChainIdx];
    const bh = _c && _c.kind !== 'add' && _c.module ? followShift([['CLK', 'EDIT'], ['SHFT', 'CHANGE']]) : null;
    renderInChain(rows.map((c) => (c.kind === 'add'
        ? { label: '+ Add effect...', hdr: true }                /* asks which (the browser) */
        : { label: c.label, hdr: true,
            /* The insert's OWN name first — several effects can ship in one
             * binary, and then the abbreviation is the same on every box.
             * Falls back to the module's full name (normalised the same way
             * the Sound menu normalises a bus's DSP-path report) when the
             * instance has no display_name of its own. NO `chevron` field —
             * see modBusInsertDisplayValue's banner: chevron would eat the
             * value whole. An empty position (c.module falsy) gets '--' with
             * no door mark, matching its old un-enterable affordance. */
            value: modBusInsertDisplayValue(
                ModBus.modBusInsertName(S.modBus, S.modBusGroup, c.index), c.module) })),
        S.modBusChainIdx, undefined, chainHintOpts(bh));
}

function renderModBusVoices() {
    const rows = ModBus.modBusVoiceRows(S.modBus, S.modBusGroup);
    if (!rows.length) { renderInChain([{ label: 'Reading...', hdr: true }], 0); return; }
    renderInChain(rows.map((r) => ({
        label: r.label, hdr: true,
        value: ModBus.modBusVoiceRowValue(r, S.modBus),
    })), S.modBusVoiceIdx);
}

function renderSlotCfg() {
    /* hdr: these are the track's OWN structure, so they take the header font
     * the top level uses. Without it the same component rendered them in the
     * thin label font and the submenu read as a different screen. */
    renderInChain(S.slotRows.map((s, idx) => (s.sub
        ? { label: s.label, hdr: true, chevron: true }
        : { label: s.label, hdr: true, value: s.fmt(S.slotCfgVals[idx]),
            editing: idx === S.slotCfgIdx && S.slotCfgEditing })),
        S.slotCfgIdx);
}

/* ---- knob editor (P7 absorb) --------------------------------------------
 * Same param model as the host's editor: read knob_{N}_target/_param, write
 * knob_{N}_set ("target:param") / knob_{N}_clear. All engine reads run from
 * tick via pendingAction; edits go through the slot-write queue. */

/* ── ONE title formula for every screen scoped to a track ──
 *
 * The (n) marker the approved top level uses, then the screen's own name.
 * ⚠⚠ NOT "TRACK n - NAME": that measured 160px against drawKitHeader's real
 * 124px limit, so "TRACK 5 - SOUND CONTROL" clipped to "TRACK 5 - SOUND C" on
 * the device with nothing on screen to say so. "(5) SOUND CONTROL" is 112px.
 * ⚠ ROUND brackets — the header font has no square ones; they advance the
 * cursor and draw nothing. */
function trackTitle(name) { return '(' + (S.track + 1) + ') ' + name; }

function readKnobAsn(i) {
    return {
        target: engineGetChainParam(S.slot, 'knob_' + (i + 1) + '_target') || '',
        param:  engineGetChainParam(S.slot, 'knob_' + (i + 1) + '_param') || '',
    };
}

/* Every assignment belongs to ONE slot, so a retarget must drop the lot. A
 * stale entry here is the silent kind of wrong: the HUD would name the previous
 * track's mapping over the new track's knob. */
function resetKnobAsn() {
    S.knobAsn = [null, null, null, null, null, null, null, null];
    S.knobMeta = {};
    S.macSeededFor = '';
    for (let i = 0; i < 8; i++) { S.macVals[i] = null; S.macCells[i] = null; S.macLegCells[i] = null; S.macLegVals[i] = null; S.knobAccum[i] = 0; S.macLastDir[i] = 0; S.macRange[i] = null; S.macApplyRange[i] = null; }
    S.macMigrateFor = -1; S.macMigrateTmp = null;
}

/* The assign list's row shape, from a macro target. `level` is a pseudo-target
 * id on these screens only — never a component the engine knows. */
const LEVEL_TARGET = 'level';
/* SnapMorph is a pseudo-target too: its "params" are the track's snapshot
 * slots, and the assignment row shows the list (`1+3`, 1-based). */
const MORPH_TARGET = 'morph';
function morphSnapsLabel(m) { return (m && Array.isArray(m.snaps) ? m.snaps : []).map(n => n + 1).join('+'); }
function asnFromMacro(m) {
    if (!m) return { target: '', param: '' };
    if (m.kind === MORPH_KIND) return { target: MORPH_TARGET, param: morphSnapsLabel(m) };
    if (m.kind === 'level') return { target: LEVEL_TARGET, param: m.key };
    if (m.kind === 'bank') return { target: 'bank:' + m.bank, param: 'k' + m.k + (m.alt ? ':' + m.alt : '') };
    if (m.kind === 'midi') return { target: midiTargetCC(m.target) >= 0 ? 'midicc' : 'midi', param: m.target };
    if (m.kind === AU_KIND) { const st = SEQ_AUTO_TARGETS[m.key]; return { target: AU_TARGET + (st ? st.bank : ''), param: m.key }; }
    return { target: m.comp, param: m.key };
}

/* AN AUDIO CLIP'S SOUND as a target (Josh, 2026-10-31): `{kind:'au', key}`,
 * key one of the `seq:` keys of SEQ_AUTO_TARGETS' Audio banks — the SAMPLE
 * editor's (Smp) or ALL SLICES' (Slcs). It drives the clip the track is on,
 * as the editor's own knob does, and records to the same lane. The picker's
 * rows are `au:<bank>`, on an Audio track only. */
const AU_KIND = 'au';
const AU_TARGET = 'au:';
function auMacroFromAsn(target, param) {
    const st = SEQ_AUTO_TARGETS[param];
    return (st && auAutoBank(st.bank) && target === AU_TARGET + st.bank) ? { kind: AU_KIND, key: param } : null;
}
/* The knob's descriptor, as bankMacroMeta's — or null off an Audio track. */
function auMacroMeta(m, track) {
    const t = (track == null) ? S.track : track;
    const st = SEQ_AUTO_TARGETS[m.key];
    if (t < 0 || !st || !auAutoBank(st.bank) || !padSampled(GS.trackPadMode[t])) return null;
    const sl = st.bank === AU_SLICES_BANK;
    if (sl && GS.trackPadMode[t] !== PMS) return null;           /* chops: a Slicer's */
    return { abbrev: st.label, full: (sl ? 'All Slices ' : 'Sample ') + st.label, min: st.min, max: st.max,
             fmt: v => auMacroText(st.field, v), sens: st.stepped ? 16 : 0 };
}
function auMacroText(f, v) {
    if (f === 'rev') return v ? 'On' : 'Off';
    if (f === 'dir') return ['Fwd', 'Bwd', 'PPf', 'PPb'][v] || '--';
    if (f === 'play') return ['One', 'Gate', 'Loop'][v] || '--';
    if (f === 'bpm10') return (v / 10).toFixed(1);
    if (f === 'dec') return v >= 5001 ? 'Full' : v + 'ms';
    if (f === 'atk') return v + 'ms';
    if (f === 'gain') return (v > 0 ? '+' : '') + v + 'dB';
    return (v > 0 ? '+' : '') + v;
}

/* The assign screens' row form back to a bank target; null unless allow-listed. */
function bankMacroFromAsn(target, param) {
    const bank = parseInt(String(target).slice(5), 10);
    const mm = /^k(\d+)(?::(\w+))?$/.exec(String(param || ''));
    if (!isFinite(bank) || !mm) return null;
    const k = parseInt(mm[1], 10), alt = mm[2] || null;
    if (!bankMacroAllowed(bank, k, alt)) return null;
    const m = { kind: 'bank', bank, k };
    if (alt) m.alt = alt;
    return m;
}

/* ── THE LEG LIST (VIEW_KNOBLEGS, design §5) ───────────────────────────────
 * "No new screen: the list gets deeper, not wider." One knob's mapping, as
 * rows — each leg followed by its two range rows, then `+ Add target`:
 *
 *     Cutoff        Syn>Cutoff        <- click re-points it, Shift+click removes
 *       Lo                  20%       <- click to edit, jog to move
 *       Hi                  80%
 *     Room Size     FX2>Room Size
 *       Lo                   0%
 *       Hi                 100%
 *     + Add target
 *
 * ⭑ Editing Lo/Hi MOVES the target as you turn (Josh, 2026-09-10, reversing
 * his own §6.2 ruling of 09-05). The write is not issued from here though —
 * macroTick's range pass owns it, because only the tick knows the mapping is
 * seeded. The numbers are still the feedback; the sound is now feedback too. */
function knobLegRows() {
    const mp = macroMapping(S.knobIdx);
    const legs = macroLegs(mp);
    const rows = [];
    for (let j = 0; j < legs.length; j++) {
        const leg = legs[j];
        const a = asnFromMacro(leg);
        /* the global page says which track or bus each leg lives on */
        rows.push({ kind: 'leg', leg: j, label: (S.gmac ? gmacScope(leg).split(' ')[0] + ' ' : '') + legShortName(leg), hdr: true, value: knobAsnLabel(a, leg) });
        rows.push({ kind: 'lo', leg: j, label: ' Lo', value: legBoundText(leg, leg.lo) });
        rows.push({ kind: 'hi', leg: j, label: ' Hi', value: legBoundText(leg, leg.hi) });
        /* TRAVEL, under the two bounds it qualifies (Josh, 2026-09-10). Two
         * states, so the click IS the edit — the slot-settings idiom for a
         * toggle; the jog also flips it while the row is being edited.
         * A SnapMorph leg has no travel row: it is a position along the
         * snapshot list and is always driven by `v` (full). */
        if (leg.kind !== MORPH_KIND)
            rows.push({ kind: 'travel', leg: j, label: ' Travel',
                        value: legFullTravel(leg) ? 'Full' : 'Bounded' });
    }
    if (legs.length < MACRO_LEGS_MAX) rows.push({ kind: 'add', label: '+ Add target...', value: '' });   /* asks which (a picker) */
    return rows;
}
export function soundKnobLegRowsForTest() { return knobLegRows(); }
export function soundKnobRowLabelForTest(i) { return knobRowLabel(i, S.knobAsn[i]); }
/* The leg-list cursor, so a rig can put it on a row without counting jogs
 * through a list whose length it is also asserting. */
export function soundSetLegRowForTest(n) { S.knobLegRow = n | 0; S.knobLegEditing = false; }
function openKnobLegs() {
    S.knobLegRow = 0; S.knobLegEditing = false;
    S.view = VIEW_KNOBLEGS;
}
/* Move a leg's Lo or Hi by `delta` hundredths, clamped to 0..1. ⭑ lo > hi is
 * allowed and is the INVERTED leg (Josh §6.4), so the two bounds never push
 * each other around — they are independent. */
/* Flip one leg between Full and Bounded. The caches hang off the mapping's
 * SHAPE, and travel changes which law reads them, so they go — and `v` is
 * dropped with them: a bounded leg never had one, and a full leg must seed it
 * from where the target actually IS or the first turn would jump. */
function knobLegTravelToggle(row) {
    const mp = macroMapping(S.knobIdx);
    const leg = macroLegs(mp)[row.leg];
    if (!leg) return;
    if (legFullTravel(leg)) delete leg.travel; else leg.travel = 'full';
    if (mp) mp.v = null;
    macroUndoRetire(S.gmac ? 'g' : S.track);
    S.macCells[S.knobIdx] = null; S.macVals[S.knobIdx] = null;
    S.macLegCells[S.knobIdx] = null; S.macLegVals[S.knobIdx] = null;
    S.macAnchorVal[S.knobIdx] = null;
    S.knobAccum[S.knobIdx] = 0; S.macLastDir[S.knobIdx] = 0;
    writeSidecar();
    S.dirty = true;
}
const LEG_RANGE_STEP = 0.01;
/* A dAVEBOx bank knob's or an Audio setting's leg sets Lo / Hi IN ITS OWN
 * UNITS (Josh, 2026-10-31: bounding Tempo at 120 and 140 BPM — 1 % of
 * 0.1..999.9 BPM is 10 BPM). Its descriptor, else null: a module parameter's
 * range stays a percentage. */
function legUnitMeta(leg) {
    if (leg.kind === AU_KIND) return auMacroMeta(leg, legT(leg));
    if (leg.kind === 'bank') return bankMacroMeta(leg, legT(leg));
    return null;
}
/* A bound's raw value, and the raw step a detent moves it: about a
 * thousandth of the range (Tempo 1 BPM, Decay 5 ms), Shift a single unit. */
/* A NEW leg's starting range, where the whole one is no use to a hand: an
 * Audio clip's Tempo runs to 999.9 BPM, so its leg starts at Hi 400.0 (Josh,
 * 2026-10-31: "bound it by default to say 400 … override-able in the menu"). */
const AU_BPM10_LEG_HI = 4000;
function legDefaultRange(m) {
    if (m.kind !== AU_KIND || m.key !== 'au_bpm') return null;
    const st = SEQ_AUTO_TARGETS.au_bpm;
    return { hi: (AU_BPM10_LEG_HI - st.min) / (st.max - st.min) };
}
function legBoundRaw(meta, f) { return Math.round(meta.min + f * (meta.max - meta.min)); }
function legBoundStep(meta) { return S.shiftHeld ? 1 : Math.max(1, Math.round((meta.max - meta.min) / 1000)); }
function legBoundText(leg, f) {
    const meta = legUnitMeta(leg);
    if (!meta) return Math.round(f * 100) + '%';
    const v = legBoundRaw(meta, f);
    return String(meta.fmt ? meta.fmt(v) : v);
}
function knobLegRangeTurn(row, delta) {
    const mp = macroMapping(S.knobIdx);
    const leg = macroLegs(mp)[row.leg];
    if (!leg) return;
    const was = leg[row.kind];
    const um = legUnitMeta(leg);
    let nv;
    if (um && um.max > um.min) {
        const st = legBoundStep(um);
        /* onto the step's grid from wherever it was, then one step a detent */
        const r = legBoundRaw(um, was), g = delta > 0 ? Math.floor(r / st) * st : Math.ceil(r / st) * st;
        const raw = Math.max(um.min, Math.min(um.max, g + delta * st));
        nv = (raw - um.min) / (um.max - um.min);
    } else nv = Math.max(0, Math.min(1, Math.round((was + delta * LEG_RANGE_STEP) * 100) / 100));
    if (nv === was) return;
    leg[row.kind] = nv;
    macroUndoRetire(S.gmac ? 'g' : S.track);
    /* ⭑ The caches are NOT dropped: a cell is the target's metadata and a val
     * its last known value, and a range edit changes neither — only what `v`
     * means. Dropping them here (and folding lo/hi into the shape signature,
     * which did the same thing a tick later) re-seeded the whole knob on every
     * detent of this turn: a chain round trip per leg, per detent.
     * `v` is kept, so the knob itself does not move.
     * The APPLY is the tick's (macroTick's range pass): it notices the new
     * ranges and writes the legs once the mapping is seeded — which is the
     * only place that can promise a leg's previous value has been read. */
    writeSidecar();
    S.dirty = true;
}
/* UNDO puts back a cleared set of eight WHOLE, so once its knobs have been
 * assigned or shaped again it would throw that work away: the first such edit
 * retires it. `owner` is the store edited - a track, or 'g' - and only that
 * store's clear goes. */
function macroUndoRetire(owner) {
    if (GS.undoJs && GS.undoJs.kind === 'macros' && GS.undoJs.owner === owner) { GS.undoJs = null; GS.undoAvailable = false; }
    if (GS.redoJs && GS.redoJs.kind === 'macros' && GS.redoJs.owner === owner) { GS.redoJs = null; GS.redoAvailable = false; }
}
/* Drop one leg. An empty mapping is null — the knob reads UNASSIGNED again. */
function knobLegRemove(j) {
    const t = S.track, mp = macroMapping(S.knobIdx);
    const legs = macroLegs(mp).slice();
    if (j < 0 || j >= legs.length) return;
    legs.splice(j, 1);
    const store = S.gmac ? GS.globalMacros : GS.trackMacros[t];
    store[S.knobIdx] = legs.length ? { v: mp.v, legs } : null;
    macroUndoRetire(S.gmac ? 'g' : t);
    S.knobAsn[S.knobIdx] = asnFromMacro(macroLeg0(store[S.knobIdx]));
    if (!S.gmac) macroMirrorToChain(S.knobIdx, store[S.knobIdx]);
    S.macCells[S.knobIdx] = null; S.macVals[S.knobIdx] = null;
    S.macLegCells[S.knobIdx] = null; S.macLegVals[S.knobIdx] = null;
    S.knobAccum[S.knobIdx] = 0; S.macLastDir[S.knobIdx] = 0;
    writeSidecar();
    if (S.knobLegRow >= knobLegRows().length) S.knobLegRow = knobLegRows().length - 1;
    S.dirty = true;
}
function renderKnobLegs() {
    const rows = knobLegRows(), cur = rows[S.knobLegRow];
    /* a leg: the click re-points it, Shift + click REMOVES it (no confirm) */
    const h = cur && cur.kind === 'leg' && !S.knobLegEditing ? followShift([['CLK', 'CHANGE'], ['SHFT', 'REMOVE']]) : null;
    renderInChain(rows.map((r, i) => ({
        label: r.label, hdr: !!r.hdr,
        /* The row being turned says so, the way slot settings do. */
        value: (S.knobLegEditing && i === S.knobLegRow) ? '[' + r.value + ']' : r.value,
    })), S.knobLegRow, undefined, chainHintOpts(h));
}

function openKnobEditor() {
    const store = macroStore();
    for (let i = 0; i < NUM_KNOBS; i++) S.knobAsn[i] = asnFromMacro(macroLeg0(store[i]));
    S.knobIdx = 0;
    S.view = VIEW_KNOBS;
}

/* ── THE GLOBAL PICKER'S FIRST LIST (2026-11-22) ───────────────────────────
 * Which track (or, from slice 3, which session bus) the leg lives on; the
 * target and param lists that follow are the track macros' own, run against
 * that scope through withPick. Built on the tick: an instrument's name is a
 * read per track. */
function gmacScopeRows() {
    const rows = [];
    for (let t = 0; t < NUM_TRACKS; t++) {
        const route = GS.trackRoute[t] | 0;
        /* A Move-routed track's sound is its Move bus (the soundEnterMove
         * context); every other route addresses its chain slot. */
        const bus = route === 1 ? moveBusFor(t) : null;
        rows.push({ label: 'T' + (t + 1) + ' ' + trackInstrName(t), track: t, slot: bus ? 0 : slotIndex(t), bus });
    }
    /* ...then the session buses (slice 3): no track (-1), slot 0, the bus as
     * the context, so knobTargetList probes its four inserts. `code` is the
     * header's abbreviation (gmacScope), which seeds the cursor on re-point. */
    const NAMES = { master: ['Master FX', 'MST'], sendA: ['Send FX A', 'SNA'], sendB: ['Send FX B', 'SNB'] };
    for (const b of FX_BUSES) {
        const nm = NAMES[b.id];
        if (nm) rows.push({ label: nm[0], code: nm[1], track: -1, slot: 0, bus: b });
    }
    /* ...and the whole device: a morph between DEVICE snapshots. It has no
     * targets of its own, so a click goes straight to the snapshot list. */
    rows.push({ label: 'Device ' + MORPH_LABEL, code: 'DEV', track: -1, slot: 0, bus: null, morph: true });
    return rows;
}
/* A session bus's own levels (a Send's Return) are no module's params, so no
 * chain_params lists them: the macro path is handed their metadata here, from
 * the bus table — or macroCellFor would report the target VANISHED. */
function busLevelFor(comp) {
    for (const b of FX_BUSES) for (const l of (b.levels || [])) if (l.comp === comp) return b.levels;
    return null;
}
function macroMetaRead(leg) {
    const lv = busLevelFor(leg.comp);
    if (lv) return lv.map(l => ({ key: l.key, name: l.label, type: 'float', min: l.min, max: l.max, step: l.step }));
    let list = [];
    try { list = JSON.parse(engineGet(legSlot(leg), leg.comp, 'chain_params') || '[]') || []; }
    catch (e) { list = []; }
    return Array.isArray(list) ? list : [];
}
function openGmacScope() {
    S.gmScopeRows = gmacScopeRows();
    /* The cursor starts on the leg being re-pointed, else where the last pick was. */
    const legs = macroLegs(macroMapping(S.knobIdx));
    const leg = (S.knobLegIdx >= 0 && S.knobLegIdx < legs.length) ? legs[S.knobLegIdx] : null;
    const at = leg ? S.gmScopeRows.findIndex(r => r.track === leg.track && (r.track >= 0 || gmacScope(leg).indexOf(r.code || '') === 0))
                   : (S.gmPick ? S.gmScopeRows.findIndex(r => r.track === S.gmPick.track && r.bus === S.gmPick.bus) : -1);
    S.gmScopeIdx = at >= 0 ? at : 0;
    S.view = VIEW_GMAC_SCOPE;
}
/* Ask for the scope list (tick only), remembering where Back lands. */
function queueGmacScope(from) {
    S.gmScopeFrom = from;
    S.pendingAction = { t: 'gmacscope' };
}
function renderGmacScope() {
    renderInChain(S.gmScopeRows.map(r => ({ label: r.label, chevron: true })), S.gmScopeIdx);
}
/* The target list's crumb: the scope's short name (`T3`, `MST`, `SNA`). */
function gmacPickCrumb() {
    const r = S.gmScopeRows[S.gmScopeIdx];
    return r ? r.label.split(' ')[0] : 'Target';
}
function gmacScopeClick() {
    const r = S.gmScopeRows[S.gmScopeIdx];
    if (!r) return;
    S.gmPick = { track: r.track, slot: r.slot, bus: r.bus };
    /* probes components (the morph's: the snapshot files) — tick only */
    S.pendingAction = r.morph ? { t: 'knobparam', target: MORPH_TARGET } : { t: 'knobtarget' };
}
/* Run the track picker's machinery against the global scope: knobTargetList,
 * knobParamList and the commit read S.track / S.slot / S.bus, and for the
 * length of the call those ARE the picked scope. S.gmac stays set, so the
 * store they reach is still the global one. Off the global page: a plain call. */
function withPick(fn) {
    if (!S.gmac || !S.gmPick) return fn();
    const sv = { track: S.track, slot: S.slot, bus: S.bus };
    S.track = S.gmPick.track; S.slot = S.gmPick.slot; S.bus = S.gmPick.bus;
    try { return fn(); }
    finally { S.track = sv.track; S.slot = sv.slot; S.bus = sv.bus; }
}
/* The global target list is the track's own, less SnapMorph (a global morph is
 * over device snapshots, a row of the scope list) and, on a session bus, the Levels: those
 * are a track's strip. Run inside withPick, so S.track is the picked scope. */
function gmacTargetAllowed(t) {
    return t.id !== MORPH_TARGET && !(t.id === LEVEL_TARGET && S.track < 0);
}

/* Components with a module loaded — the assignable targets. Ported from the
 * host's getKnobTargets, but probed the davebox way: engineLoadedModule
 * (the P6 symmetric `<comp>:module` readback), NOT the host-side
 * `<comp>_module` slot-param shape, which this engine seam doesn't serve. */
function knobTargetList() {
    const targets = [{ id: '', name: '(None)' }];
    const probe = (id, label) => {
        const mod = engineLoadedModule(S.slot, id);
        if (!mod) return;
        const name = engineGet(S.slot, id, 'name') || mod;
        targets.push({ id, name: String(name), slot: label });
    };
    const midiTrack = S.track >= 0 && GS.trackRoute[S.track] === 2;
    if (S.bus) {
        /* A Move bus: its insert FX are the components (`move_fx:N:fxK`). */
        for (const n of BUS_BLOCKS) probe(S.bus.prefix + 'fx' + n, 'FX' + n);
    } else if (!midiTrack) {
        probe('midi_fx1', 'MIDI FX');
        probe('synth', 'Synth');
        for (let i = 1; i <= 4; i++) probe('fx' + i, 'FX' + i);
    }
    const rows = qualifyDuplicates(targets);
    /* THE MIDI TARGETS (spec §2b): CC on a MIDI track; aftertouch and pitch
     * bend on every track. */
    if (midiTrack) rows.push({ id: 'midicc', name: 'MIDI CC' });
    /* A session bus (the global picker's Master / Send scope, track -1) has no
     * MIDI to send — only its inserts and, on a Send, its Return. */
    if (S.track >= 0) rows.push({ id: 'midi', name: 'MIDI' });
    if (S.track < 0 && S.bus && S.bus.kind === 'global')
        for (const l of (S.bus.levels || [])) rows.push({ id: l.comp, name: l.label });
    /* davebox's own BANKS (the allow-listed knobs), for this pad mode, then
     * the mixer levels: target KINDS of their own (spec §2; Josh 2026-09-03). */
    if (S.track >= 0) {
        const seen = {};
        for (const e of BANK_MACRO_ALLOW) {
            if (seen[e.bank] || !bankMacroOnMode(e.bank, GS.trackPadMode[S.track])) continue;
            seen[e.bank] = true;
            rows.push({ id: 'bank:' + e.bank, name: BANKS[e.bank].name });
        }
    }
    /* An Audio track's clip sound: the SAMPLE editor's, and ALL SLICES'. */
    if (S.track >= 0 && padSampled(GS.trackPadMode[S.track])) {
        rows.push({ id: AU_TARGET + AU_AUTO_BANK, name: 'Sample' });
        if (GS.trackPadMode[S.track] === PMS) rows.push({ id: AU_TARGET + AU_SLICES_BANK, name: 'All Slices' });   /* chops: a Slicer's */
    }
    if (!midiTrack) rows.push({ id: LEVEL_TARGET, name: 'Levels' });   /* a MIDI track has no chain */
    /* SNAPMORPH (18b): a track's macro can morph its sound between its TRACK
     * snapshots — a chain track's chain, or a Move track's bus FX and levels
     * (Josh, 2026-09-13; one track owns a Move instrument, so the bus is its
     * own). Not a session bus — that is not a track (S.track < 0 there). */
    if (S.track >= 0 && ((GS.trackRoute[S.track] | 0) === 0 || (GS.trackRoute[S.track] | 0) === 1)) rows.push({ id: MORPH_TARGET, name: MORPH_LABEL });
    return rows;
}

/* ⭑ The rows name the MODULE, not "<slot>: <module>" (Josh, 2026-08-27): the
 * combined form is what made this screen read as something other than "pick the
 * module", which is all it does.
 *
 * ⚠⚠ But the slot prefix was accidentally carrying DISAMBIGUATION. Nothing stops
 * the same module being loaded in two FX slots — the probes above are
 * independent — and two rows both saying "RRVerb-10" cannot be told apart.
 * So the slot comes back ONLY where a name repeats, as a `qual` (movy small)
 * rather than in the name itself: the qualifier appears exactly when it carries
 * information, and the common case stays clean.
 *
 * Only fx1..fx4 can ever collide — synth and midi_fx1 are one each — but this
 * counts names rather than assuming that, so adding a second MIDI FX slot later
 * cannot silently reintroduce the ambiguity. */
function qualifyDuplicates(rows) {
    const seen = Object.create(null);
    for (const r of rows) {
        if (!r.slot) continue;
        seen[r.name] = (seen[r.name] || 0) + 1;
    }
    for (const r of rows) {
        if (r.slot && seen[r.name] > 1) r.qual = r.slot;
    }
    return rows;
}

function openKnobTargets() { return withPick(openKnobTargetsHere); }
function openKnobTargetsHere() {
    S.knobTargets = knobTargetList();
    if (S.gmac) S.knobTargets = S.knobTargets.filter(gmacTargetAllowed);
    /* Choosing a LANE: no (None) to clear, no SnapMorph (its lane is a knob's
     * position, not a parameter), and only banks with something automatable. */
    if (S.knobPickFor) S.knobTargets = S.knobTargets.filter(t => t.id && t.id !== MORPH_TARGET &&
        (t.id.indexOf('bank:') !== 0 || knobParamList(t.id).length) &&
        /* ALL SLICES is a Slicer's only (its chops are the track's, so the
         * sequencer clip's own info says nothing) */
        (t.id !== AU_TARGET + AU_SLICES_BANK || GS.trackPadMode[S.knobPickFor.track] === PMS));
    /* Seed the cursor on the current assignment's target. ⚠ On the LEG list
     * that is the leg BEING RE-POINTED, not leg 0 — seeding from S.knobAsn
     * (which is always leg 0) opened leg 3's picker on leg 1's component, and
     * the wrong row is not an error, just a wrong answer. `+ Add target`
     * (knobLegIdx -1) has no current target and starts at the top. */
    const legs = macroLegs(macroMapping(S.knobIdx));
    const leg = (S.knobLegIdx >= 0 && S.knobLegIdx < legs.length) ? legs[S.knobLegIdx] : null;
    const cur = leg ? asnFromMacro(leg) : (S.knobLegIdx === -1 ? null : S.knobAsn[S.knobIdx]);
    const at = cur ? S.knobTargets.findIndex(t => t.id === cur.target) : -1;
    S.knobTargetIdx = at >= 0 ? at : 0;
    S.view = VIEW_KNOB_TARGET;
}
/* The target picker's cursor — a rig walking it needs to know where it
 * STARTED, since the seed above depends on the leg. */
export function soundKnobTargetIdxForTest() { return S.knobTargetIdx; }
/* The global scope list a rig walks: its rows, to find one without counting jogs. */
export function soundGmacScopeForTest() { return { rows: S.gmScopeRows.map(r => r.label), idx: S.gmScopeIdx, view: S.view === VIEW_GMAC_SCOPE }; }
export function soundKnobParamIdxForTest() { return S.knobParamIdx; }

/* Knob-mappable params for a target — the host's getKnobParamsForTarget:
 * every knobs[]/params[] entry across the ui_hierarchy levels, then
 * chain_params, then the legacy hardcoded fallback. */
function knobParamList(target) {
    const params = [];
    /* A session bus's own level (a Send's Return): the bus table's rows. */
    const busLv = busLevelFor(target);
    if (busLv) return busLv.map(l => ({ key: l.key, label: l.label }));
    if (target === LEVEL_TARGET) {
        for (let i = 0; i < LEVEL_KNOB_SPECS.length; i++)
            if (levelKnobSpec(i)) params.push({ key: LEVEL_KNOB_SPECS[i].key, label: LEVEL_KNOB_SPECS[i].name });
        return params;
    }
    if (target === 'midicc') {
        for (let n = 0; n < 128; n++) params.push({ key: 'cc:' + n, label: midiTargetName('cc:' + n) });
        return params;
    }
    if (target === 'midi') {
        params.push({ key: 'at', label: 'Aftertouch' });
        params.push({ key: 'pb', label: 'Pitch Bend' });
        return params;
    }
    if (target === MORPH_TARGET) {
        /* The track's FILLED snapshot slots. A click TOGGLES a slot in or out
         * of the leg being built (commitKnobAssignment), so the list stays
         * open and marks what is chosen; the leg exists from the first pick
         * and morphs once two are in. Pick ORDER is the morph's path. */
        const leg = morphLegBeingEdited();
        const chosen = leg ? leg.snaps : [];
        /* The pick order rides as the row's `mark`, in the list's gutter —
         * not as a "[1] " prefix with space-padded siblings, which never lines
         * up in a proportional font. No slots = an EMPTY list, so the list's
         * own centred empty state says so (renderKnobParam), as every other
         * empty list does; a click on nothing commits nothing. */
        for (const n of morphSnapshotSlots(S.track)) {
            const at = chosen.indexOf(n);
            params.push({ key: 'snap:' + n, label: 'Snapshot ' + (n + 1),
                          mark: at >= 0 ? '[' + (at + 1) + ']' : '' });
        }
        return params;
    }
    if (target.indexOf(AU_TARGET) === 0) {
        for (const key in SEQ_AUTO_TARGETS)
            if (AU_TARGET + SEQ_AUTO_TARGETS[key].bank === target) params.push({ key, label: SEQ_AUTO_TARGETS[key].label });
        return params;
    }
    if (target.indexOf('bank:') === 0) {
        const bank = parseInt(target.slice(5), 10);
        for (const e of BANK_MACRO_ALLOW) {
            if (e.bank !== bank) continue;
            if (S.knobPickFor) {
                const sat = SEQ_AUTO_TARGETS[seqAutoKeyFor(e.bank, e.k, e.alt)];
                if (!sat || !sat.automatable) continue;          /* a lane could not play it */
            }
            const meta = bankMacroMeta({ kind: 'bank', bank: e.bank, k: e.k, alt: e.alt });
            if (meta) params.push({ key: 'k' + e.k + (e.alt ? ':' + e.alt : ''), label: meta.full });
        }
        return params;
    }
    const push = (key, label) => {
        if (key && !params.find(p => p.key === key)) params.push({ key, label: label || key });
    };
    const hier = engineGet(S.slot, target, 'ui_hierarchy');
    /* A hierarchy row may carry only its key and leave the name to
     * chain_params (DR32's pad rows do): the list shows that name, not the
     * key (device, 2026-11-22: "P1 hold_knob"). */
    const cpName = {};
    if (hier) {
        try { for (const q of (JSON.parse(engineGet(S.slot, target, 'chain_params') || '[]') || []))
                  if (q && q.key && (q.name || q.label)) cpName[q.key] = q.name || q.label; }
        catch (e) { /* names stay keys */ }
    }
    if (hier) {
        try {
            const h = JSON.parse(hier);
            if (h && h.levels) {
                for (const ln in h.levels) {
                    const level = h.levels[ln];
                    /* A REPEATED element (`child_prefix`, e.g. a drum rack's
                     * pads): its params only exist per element — the module
                     * answers `pad5_cutoff`, never a bare `cutoff`. A macro
                     * drives the element FOCUSED when it is assigned, fixed
                     * from then on (2026-11-22): the key carries its index. */
                    const cpfx = (typeof level.child_prefix === 'string' && level.child_prefix) ? level.child_prefix : '';
                    let cn = '';
                    if (cpfx) {
                        const base = Number.isFinite(level.child_index_base) ? level.child_index_base : 0;
                        const raw = level.child_index_param ? parseInt(engineGet(S.slot, target, level.child_index_param), 10) : NaN;
                        cn = String(Number.isFinite(raw) ? raw : base);
                    }
                    const keyOf = (k) => cpfx ? cpfx + cn + '_' + k : k;
                    const labelOf = (k, l) => (cpfx ? childTag(cpfx, cn) + ' ' : '') + (l || cpName[k] || k);
                    for (const k of (Array.isArray(level.knobs) ? level.knobs : [])) {
                        if (typeof k === 'string') push(keyOf(k), labelOf(k));
                        else if (k && k.key) push(keyOf(k.key), labelOf(k.key, k.label || k.name));
                    }
                    for (const p of (Array.isArray(level.params) ? level.params : [])) {
                        if (typeof p === 'string') { push(keyOf(p), labelOf(p)); continue; }
                        if (!p || !p.key) continue;
                        if (cpfx && p.key === level.child_index_param) continue;   /* the selector itself */
                        push(keyOf(p.key), labelOf(p.key, p.label || p.name));
                    }
                }
            }
        } catch (e) { /* fall through to chain_params */ }
    }
    if (!params.length) {
        const cp = engineGet(S.slot, target, 'chain_params');
        if (cp) {
            try {
                for (const p of (JSON.parse(cp) || [])) {
                    if (p && p.key) push(p.key, p.name || p.label);
                }
            } catch (e) { /* fall through */ }
        }
    }
    if (!params.length) {
        if (target === 'synth') { push('preset', 'Preset'); push('volume', 'Volume'); }
        else { push('wet', 'Wet'); push('dry', 'Dry'); push('room_size', 'Room Size'); push('damping', 'Damping'); }
    }
    return params;
}

function openKnobParams(target) { return withPick(() => openKnobParamsHere(target)); }
function openKnobParamsHere(target) {
    S.knobTarget = target;
    S.knobParams = knobParamList(target);
    const legs = macroLegs(macroMapping(S.knobIdx));
    /* the leg being re-pointed, as the target list's cursor; none for a new one */
    const cur = (S.knobPickFor || !(S.knobLegIdx >= 0 && S.knobLegIdx < legs.length)) ? null : asnFromMacro(legs[S.knobLegIdx]);
    const at = (cur && cur.target === target)
        ? S.knobParams.findIndex(p => p.key === cur.param) : -1;
    S.knobParamIdx = at >= 0 ? at : 0;
    S.view = VIEW_KNOB_PARAM;
}

/* ⭑ A component's SHORT form, for anywhere a target and a param are shown
 * together (Josh, 2026-08-27). `synth: cutoff` is 82px in the movy font against
 * a value column that has ~54px on the KNOBS screen — so the row's own LABEL was
 * being eaten to make room, and at the long end it truncated on the full screen
 * as well as in a box. `Syn>cutoff` is 69px, and the `>` reads as "inside".
 *
 * ⚠⚠ DISPLAY ONLY. The wire format is unchanged and must stay `target:param`
 * with the raw component id — `knob_<n>_set` is parsed by the chain DSP, and
 * `lfo<n>:target` is a param value. Shortening either would write a component
 * id that does not exist. This function is called from render paths only. */
/* ⭑⭑ ONE table owns what a component is CALLED, in both forms it is shown in.
 * They differ because the space does: the knob HUD gives a component a centred
 * line of its own across a 116px card, while an inline value shares its row with
 * a param name and a label. Two tables keyed on the same ids is a second source
 * of truth — add `fx5` to one and the other keeps saying `FX5` by fallthrough,
 * which is the shape of bug a table catches and only a SCAN would have found.
 *   `wide`  — the HUD's own line, and anywhere a component is named alone.
 *   `short` — inline, beside a param.
 * ⚠ Unknown ids pass through rather than being mangled: a component this table
 * has not heard of is better shown by its real id than by a guess. */
const COMPONENT_NAMES = {
    synth:    { wide: 'SYNTH',   short: 'Syn' },
    fx1:      { wide: 'FX 1',    short: 'FX1' },
    fx2:      { wide: 'FX 2',    short: 'FX2' },
    fx3:      { wide: 'FX 3',    short: 'FX3' },
    fx4:      { wide: 'FX 4',    short: 'FX4' },
    midi_fx1: { wide: 'MIDI FX', short: 'MFX1' },
    midi_fx2: { wide: 'MIDI FX 2', short: 'MFX2' },
    lfo1:     { wide: 'LFO 1',   short: 'LFO1' },
    lfo2:     { wide: 'LFO 2',   short: 'LFO2' },
};
/* A Move bus's insert FX carry the bus prefix (`move_fx:2:fx1`); the table is
 * keyed on the bare component, and the bus is already the screen's context. */
/* ...and so do the session buses' (`master_fx:fx1`, `send_fx:a:fx2`): the
 * global picker shows them beside a param, the bus being its crumb. */
function compBare(id) { return String(id || '').replace(/^(move_fx:\d+:|master_fx:|send_fx:[ab]:)/, ''); }
/* ⭑ WHERE A GLOBAL LEG LIVES, abbreviated for the touched header (2026-11-22:
 * always the track or bus): `T3` (the instrument), `T3 FX1`, `T3 MFX`,
 * `MST` / `MST FX1`, `SNA` / `SNB FX2`, `DEV` (a SnapMorph). 2-7 characters, so the 124 px header
 * truncates only the param name. A Move bus insert is its OWNER track's. */
function gmacScope(leg) {
    if (leg && leg.kind === MORPH_KIND) return 'DEV';
    const c = String((leg && leg.comp) || '');
    let mm;
    if ((mm = /^master_fx(?::fx(\d))?$/.exec(c))) return 'MST' + (mm[1] ? ' FX' + mm[1] : '');
    if ((mm = /^send_fx:([ab])(?::fx(\d))?$/.exec(c))) return 'SN' + mm[1].toUpperCase() + (mm[2] ? ' FX' + mm[2] : '');
    const tn = 'T' + ((leg && typeof leg.track === 'number' ? leg.track : -1) + 1);
    if (!leg || leg.kind !== 'chain') return tn;
    const bare = compBare(c);
    if (bare === 'synth') return tn;
    if ((mm = /^fx(\d)$/.exec(bare))) return tn + ' FX' + mm[1];
    if (/^midi_fx/.test(bare)) return tn + ' MFX';
    return tn + ' ' + bare.toUpperCase();
}
function compShort(id) {
    const sm = /^send_fx:([ab])$/.exec(String(id || ''));
    if (sm) return 'SN' + sm[1].toUpperCase();      /* a Send's own level (its Return) */
    const e = COMPONENT_NAMES[compBare(id)];
    return e ? e.short : compBare(id);
}
function compWide(id) {
    const e = COMPONENT_NAMES[compBare(id)];
    return e ? e.wide : compBare(id).toUpperCase();
}
/* The param list's crumb: a component's short name, else the row it was
 * picked from (`Sample`, `CLIP`, `Levels`) — never the raw id (`au:au`). */
function knobTargetCrumb() {
    if (S.knobTarget === MORPH_TARGET) return MORPH_LABEL;
    if (COMPONENT_NAMES[compBare(S.knobTarget)]) return compShort(S.knobTarget);
    const row = (S.knobTargets || []).find(t => t.id === S.knobTarget);
    return row ? row.name : compShort(S.knobTarget);
}
/* `leg`: whose track a bank knob is named on, where the label is a macro's. */
function compParamLabel(target, param, leg) {
    if (!target || !param) return '';
    if (target === LEVEL_TARGET) {
        const m = LEVEL_KNOB_SPECS.find(x => x.key === param);
        return 'Lvl>' + (m ? m.name : param);
    }
    if (target.indexOf('bank:') === 0) {
        const m = bankMacroFromAsn(target, param);
        const meta = m ? bankMacroMeta(m, leg ? legT(leg) : S.track) : null;
        return (BANK_SHORT[m ? m.bank : -1] || 'Bank') + '>' + (meta ? meta.full : param);
    }
    if (target === 'midicc' || target === 'midi') return 'MIDI>' + midiTargetName(param);
    if (target === MORPH_TARGET) return 'Snap>' + param;        /* SnapMorph over snapshots 1+3 */
    if (target.indexOf(AU_TARGET) === 0) {
        const st = SEQ_AUTO_TARGETS[param];
        return (st ? BANK_SHORT[st.bank] : 'Smp') + '>' + (st ? st.label : param);
    }
    return compShort(target) + '>' + param;
}

function knobAsnLabel(a, leg) {
    return (a && a.target && a.param) ? compParamLabel(a.target, a.param, leg) : '(None)';
}
/* What K<n> reads on the assign list. One whole-range leg is its target's own
 * name, exactly as before; anything else says the shape instead — the first
 * leg's short name, `+n` for the others, `~` when a range is set. */
function knobRowLabel(i, a) {
    const mp = macroMapping(i);
    const legs = macroLegs(mp);
    const ranged = legs.some(legRanged) ? '~' : '';
    /* One target at whole range is exactly what it always was. */
    if (legs.length <= 1 && !ranged) return knobAsnLabel(a, legs[0]);
    /* One RANGED target still names its target — it IS that parameter, just
     * with less travel — and only adds the `~`. */
    if (legs.length <= 1) return knobAsnLabel(a, legs[0]) + ranged;
    /* A multi knob: its identifier, then what it drives. This row is the one
     * you scan to find a knob, and it is wide enough for both. */
    return macroMultiLabel(S.track, i) + ' ' + legShortName(legs[0]) + '+' + (legs.length - 1) + ranged;
}

/* Commit the picked target into the leg the picker was opened FOR
 * (`S.knobLegIdx`; -1 = a NEW leg, appended at whole range). `(None)` on an
 * existing leg removes it, and on a knob with no legs is simply a clear.
 *
 * ⭑ Re-pointing a leg KEEPS its lo/hi. A range is part of the KNOB's shape —
 * how far this knob pushes whatever is on the other end — not a property of
 * the parameter, so swapping the parameter must not silently reset it. */
/* The SnapMorph leg the picker is editing: the leg it was opened FOR when
 * that is a morph leg, else the knob's existing morph leg (a knob morphs one
 * way; a second morph leg on one knob would fight the first), else null. */
function morphLegBeingEdited() {
    const legs = macroLegs(macroMapping(S.knobIdx));
    const j = S.knobLegIdx;
    if (j >= 0 && j < legs.length && legs[j].kind === MORPH_KIND) return legs[j];
    return legs.find(l => l.kind === MORPH_KIND) || null;
}
/* A snapshot slot picked on the SnapMorph list: toggle it in or out of the
 * knob's morph leg, creating the leg on the first pick and dropping it on the
 * last removal. The list stays open (the caller re-reads it) — Back leaves.
 * `v` is kept: adding a snapshot moves nothing, as adding a leg never does. */
function commitMorphPick(param) {
    const i = S.knobIdx, t = S.track;
    const mm = /^snap:(\d+)$/.exec(String(param || ''));
    if ((t < 0 && !S.gmac) || !mm) return;
    const n = parseInt(mm[1], 10);
    const store = S.gmac ? GS.globalMacros : (GS.trackMacros[t] || (GS.trackMacros[t] = new Array(8).fill(null)));
    const legs = macroLegs(store[i]).slice();
    let j = legs.findIndex(l => l.kind === MORPH_KIND);
    if (j < 0) {
        if (legs.length >= MACRO_LEGS_MAX) return;
        legs.push(Object.assign({ kind: MORPH_KIND, snaps: [n], lo: 0, hi: 1 }, S.gmac ? { track: -1 } : {}));
        j = legs.length - 1;
    }
    else {
        const snaps = legs[j].snaps.slice();
        const at = snaps.indexOf(n);
        if (at >= 0) snaps.splice(at, 1); else snaps.push(n);
        if (snaps.length) legs[j] = Object.assign({}, legs[j], { snaps });
        else { legs.splice(j, 1); j = -1; }
    }
    store[i] = legs.length ? { v: store[i] ? store[i].v : null, legs } : null;
    macroUndoRetire(S.gmac ? 'g' : t);
    S.knobAsn[i] = asnFromMacro(macroLeg0(store[i]));
    S.knobLegIdx = j;
    /* The shape changed: the caches belong to the old leg list (macroShapeSync
     * would catch it a tick later; clearing here is the commit's own habit). */
    S.macCells[i] = null; S.macVals[i] = null; S.macLegCells[i] = null; S.macLegVals[i] = null; S.knobAccum[i] = 0; S.macLastDir[i] = 0;
    writeSidecar();
    S.knobParams = knobParamList(MORPH_TARGET);
    S.knobParamIdx = Math.min(S.knobParamIdx, Math.max(0, S.knobParams.length - 1));
    S.dirty = true;
}
/* Where Back lands from the SnapMorph list — the same door a commit takes. */
function leaveMorphPicker() {
    const i = S.knobIdx;
    S.knobLegIdx = -1;
    const mp = macroMapping(i);
    if (macroMulti(mp) || macroLegs(mp).some(legRanged) || macroLegs(mp).some(l => l.kind === MORPH_KIND)) {
        S.knobLegRow = Math.min(S.knobLegRow, knobLegRows().length - 1);
        S.view = VIEW_KNOBLEGS;
    } else S.view = VIEW_MACROS;
}
function commitKnobAssignment(target, param) { return withPick(() => commitKnobAssignmentHere(target, param)); }
function commitKnobAssignmentHere(target, param) {
    /* On the GLOBAL page S.track is the picked scope (withPick): -1 is a
     * session bus, a legitimate scope there. */
    const i = S.knobIdx, t = S.track;
    if (t < 0 && !S.gmac) return;
    if (target === MORPH_TARGET) return commitMorphPick(param);
    const store = S.gmac ? GS.globalMacros : (GS.trackMacros[t] || (GS.trackMacros[t] = new Array(8).fill(null)));
    let m = null;
    if (target === LEVEL_TARGET && param) m = { kind: 'level', key: param };
    else if ((target === 'midicc' || target === 'midi') && midiTargetIsMidi(param)) m = { kind: 'midi', target: param };
    else if (target && target.indexOf('bank:') === 0) m = bankMacroFromAsn(target, param);
    else if (target && target.indexOf(AU_TARGET) === 0) m = auMacroFromAsn(target, param);
    else if (target && param) m = { kind: 'chain', comp: target, key: param };
    /* A global leg names the track it drives (2026-11-22). */
    if (m && S.gmac) m.track = t;

    const legs = macroLegs(store[i]).slice();
    const j = S.knobLegIdx;
    if (!m && target) return;                                  /* not a target this knob can take */
    if (!m && !(j >= 0 && j < legs.length)) {
        /* (None) for a NEW target: none is added, and the ones the knob has
         * stay. Back to its list, or to the page when it has none. */
        S.knobLegIdx = -1;
        S.view = legs.length ? VIEW_KNOBLEGS : VIEW_MACROS;
        S.dirty = true;
        return;
    }
    if (!m) legs.splice(j, 1);                                 /* (None) on a leg: remove it */
    else if (j >= 0 && j < legs.length) {
        legs[j] = Object.assign({}, m, legShapeOf(legs[j]));
    } else {
        legs.push(Object.assign({ lo: 0, hi: 1 }, m, legDefaultRange(m)));
    }
    store[i] = legs.length ? { v: store[i] ? store[i].v : null, legs } : null;
    macroUndoRetire(S.gmac ? 'g' : t);
    S.knobAsn[i] = asnFromMacro(macroLeg0(store[i]));
    if (!S.gmac) macroMirrorToChain(i, store[i]);    /* the global store is mirrored nowhere */
    /* The cell and the value belonged to the OLD target — a number from a
     * different control, and a step law derived from a different range. The
     * tick re-seeds both. */
    S.macCells[i] = null; S.macVals[i] = null; S.macLegCells[i] = null; S.macLegVals[i] = null; S.knobAccum[i] = 0; S.macLastDir[i] = 0;
    writeSidecar();
    /* A commit lands back where it came from: the LEG list when the knob has
     * legs to show, otherwise the MACROS card, whose cell now shows the result
     * (the K-list it used to return to has no door since 2026-10-04). */
    S.knobLegIdx = -1;
    if (macroMulti(store[i]) || macroLegs(store[i]).some(legRanged)) {
        S.knobLegRow = Math.min(S.knobLegRow, knobLegRows().length - 1);
        S.view = VIEW_KNOBLEGS;
    } else S.view = VIEW_MACROS;
}

/* ⭐ "+ Add lane" on the AUTOMATION list (Josh, 2026-10-21: "we should also
 * allow empty lanes to be created from the automation lane list … that way a
 * user could choose which mode they start in before inputting automation" —
 * through the MACROS picker, "it's how you choose macros and lfo destination
 * already"). The picker opens on the track's sound with the lane intent
 * (S.knobPickFor); picking a parameter adds an EMPTY lane for it and lands back
 * on the list with that lane's settings open. Back from the picker's top lands
 * back on the list, cursor where it was (`sel`). */
export function soundAutoAddLane(track, clip, sel) {
    GS.genReturn = { track, wasActive: false, view: -1, bank: GS.activeBank | 0, latched: true, autoSel: sel };
    if (GS.trackRoute[track] === 1) soundEnterMove(track); else soundEnter(track, slotIndex(track));
    if (!S.active) { GS.genReturn = null; return false; }
    S.knobPickFor = { track, clip };
    S.pendingAction = { t: 'knobtarget' };        /* probes components — tick only */
    S.dirty = true;
    return true;
}
/* The lane's target string is the one a macro on that parameter records to
 * (macroAutoTarget), so a lane added here and a knob turned later are one lane. */
function commitAutoLane(target, param) {
    const pf = S.knobPickFor;
    if (!pf) return;
    let m = null;
    if (target === LEVEL_TARGET && param) m = { kind: 'level', key: param };
    else if ((target === 'midicc' || target === 'midi') && midiTargetIsMidi(param)) m = { kind: 'midi', target: param };
    else if (target && target.indexOf('bank:') === 0) m = bankMacroFromAsn(target, param);
    else if (target && target.indexOf(AU_TARGET) === 0) m = auMacroFromAsn(target, param);
    else if (target && param) m = { kind: 'chain', comp: target, key: param };
    const tgt = m ? macroAutoTarget(m, pf.track) : null;
    if (!tgt) return;
    automationAddLane(pf.track, pf.clip, tgt);    /* false: already a lane — open that one */
    S.knobPickFor = null;
    if (soundGestureReturn()) autoBankOpenLane(tgt);
}

/* ── where a screen SITS in the tree ───────────────────────────────────────
 *
 * The Back handler already knew every one of these edges — as twenty branches
 * each naming its own parent. That is fine while Back is the only thing that
 * needs to know, and stops being fine the moment anything ELSE does: a
 * breadcrumb has to name the path you took, and an overlay stack has to know
 * how deep it is. Both would have to re-derive what the handler already
 * encodes, and a second copy of a tree agrees with the first only until one
 * of them is edited.
 *
 * So the PURE step-up edges are data, and Back reads this table for them.
 *
 * ⚠ Only the pure ones. Several Back branches do more than step up — they
 * revert an audition, retrace an entry gesture, close an edit before leaving,
 * or hand off through `pendingAction` — and those stay written out, because
 * what they do is not "go to my parent". A table that pretended otherwise
 * would be a tidier-looking lie.
 *
 * ⭑ `crumb` is what this screen is called in a breadcrumb, which is NOT its
 * header: a header can spend the full width, a crumb shares 116px with the rest
 * of the path. A function where the name depends on state. */
const VIEW_TREE = {
    /* `float`   — this screen renders as an overlay box over its chain's root.
     *             FALSE for a screen whose content is not a list: the spec's own
     *             exception, and LFO is the case — its live waveform strip lives
     *             at y49-62, which an overlay box would simply cover.
     * `backPure` — Back may step to `parent` straight from this table. Only for
     *             screens whose Back does NOTHING else; the rest keep their own
     *             branch, because reverting an audition or re-opening a parent
     *             with its state is not "go to my parent".
     * `crumb`   — what this screen is called in a breadcrumb, which is not its
     *             header: a header can spend the full width, a crumb shares
     *             116px with the rest of the path. */
    [VIEW_SLOTCFG]:     { parent: null,            float: true,
                          /* ⚠ 'Snd', not 'Sound' — measured, not taste. At the
                           * full word the knob-param path is 122px against a
                           * 116px bar and the LFO-target path is 117px, i.e.
                           * over by ONE pixel; both then drop a crumb. 'Snd'
                           * saves 10px and both fit. 'Config' needs no such
                           * help: its own paths are 78px at the deepest. */
                          crumb: () => 'LFOs' },
    /* The MACROS page is a root: its assign screens float over it. */
    [VIEW_MACROS]:      { parent: null,            float: false, crumb: () => 'Macros' },
    [VIEW_KNOBS]:       { parent: VIEW_MACROS,     float: true,  crumb: () => 'Knobs' },
    /* MODULE BUSES. A pure step-up: Back does nothing but leave — every edit
     * on the list has already landed, so there is no audition to revert and no
     * parent to re-open with state. The crumb is the label, so renaming the
     * feature renames the breadcrumb with it. */
    [VIEW_MODBUS]:      { parent: VIEW_BLOCKS,     float: true,  backPure: true,
                          crumb: () => ModBus.MODBUS_LABEL },
    /* ⚠ NOT backPure: both close an edit or a modal FIRST, so Back is not a
     * pure step-up and they keep their own branches. */
    [VIEW_MODBUS_GROUP]:  { parent: VIEW_MODBUS, float: true,
                            crumb: () => modBusGroupName() },
    [VIEW_MODBUS_VOICES]: { parent: VIEW_MODBUS_GROUP, float: true,
                            crumb: () => 'Voices' },
    [VIEW_MODBUS_CHAIN]:  { parent: VIEW_MODBUS_GROUP, float: true, backPure: true,
                            crumb: () => 'Inserts' },
    [VIEW_LFO]:         { parent: VIEW_SLOTCFG,    float: true,
                          crumb: () => 'LFO ' + (S.lfoNum + 1) },
    [VIEW_KNOBLEGS]:    { parent: VIEW_MACROS,     float: true,
                          crumb: () => 'K' + (S.knobIdx + 1) },
    [VIEW_NOEDITOR]:    { parent: VIEW_BLOCKS,     float: false,
                          crumb: () => 'NO EDITOR' },
    /* On the GLOBAL page the target list sits under the scope list, and is
     * named by the scope it addresses. */
    [VIEW_KNOB_TARGET]: { parent: () => S.gmac ? VIEW_GMAC_SCOPE : VIEW_MACROS, float: true, backPure: true,
                          crumb: () => S.knobPickFor ? 'Add lane' : S.gmac ? gmacPickCrumb() : 'K' + (S.knobIdx + 1) },
    [VIEW_GMAC_SCOPE]:  { parent: VIEW_MACROS,     float: true,
                          crumb: () => 'K' + (S.knobIdx + 1) },
    [VIEW_KNOB_PARAM]:  { parent: () => S.gmac && S.knobTarget === MORPH_TARGET ? VIEW_GMAC_SCOPE : VIEW_KNOB_TARGET, float: true, backPure: true,
                          /* ⚠ Falls back: the target is empty until one is
                           * chosen, and now that the current screen IS the last
                           * crumb, an empty one would silently drop the tail of
                           * the path rather than merely look odd. */
                          crumb: () => knobTargetCrumb() || 'Param' },
    [VIEW_LFO_TARGET]:  { parent: VIEW_LFO,        float: true, backPure: true,
                          crumb: () => 'Target' },
    [VIEW_LFO_PARAM]:   { parent: VIEW_LFO_TARGET, float: true, backPure: true,
                          crumb: () => 'Comp' },
    /* ⚠ VIEW_EDIT is tabled so the preset screens can NAME it in a crumb, but it
     * does NOT float and is never drawn as a backdrop: `renderEdit` hands the
     * whole frame to a hosted module canvas, and compositing over a surface that
     * paints everything itself is where this would flicker (the spec's rule).
     * renderInChain falls back to the blocks picker for it. */
    [VIEW_EDIT]:        { parent: null,            float: false,
                          crumb: () => modLabel() },
    [VIEW_BROWSE]:      { parent: null,            float: true,
                          crumb: () => 'Modules' },
    [VIEW_PRESET_SRC]:  { parent: VIEW_EDIT,       float: true,
                          crumb: () => 'Presets' },
    [VIEW_PRESET_BAKED]:{ parent: VIEW_PRESET_SRC, float: true,
                          crumb: () => 'Module' },
    [VIEW_PATCHES]:     { parent: null,            float: true,
                          crumb: () => 'Slot Presets' },
    [VIEW_BUSES]:       { parent: null,
                          /* full screen since 2026-09-01 — the S+C menu's dress */
                          crumb: () => 'Session FX' },
    [VIEW_ENUM]:        { parent: () => (S.enumPick ? S.enumPick.from : null),
                          float: true, backPure: true,
                          crumb: () => (S.enumPick ? (S.enumPick.title || S.enumPick.label) : 'Value') },   /* a confirm names its question */
    /* ⚠ NOT `backPure`: Back from the waveform also closes the editor, clears
     * the errand and hands the grid back its suppression flags, so it keeps its
     * own branch — the table's own rule for a screen whose Back does more than
     * step up. It is tabled for the other three things the table is: the
     * breadcrumb path, the stack depth, and which screen is drawn underneath.
     * ⚠ `float: false` for the LFO's reason — the content is not a list. An
     * overlay box would cover the plot, which is the whole screen. */
    [VIEW_WAV]:         { parent: VIEW_EDIT,       float: false,
                          crumb: () => wavEditCrumb() || 'Wave' },
    /* ⚠ NOT `backPure`: Back on a canvas is the MODULE'S first -- it climbs its
     * own levels and only then do we leave -- so it keeps its own branch. It is
     * tabled for the other three things the table is: the breadcrumb, the stack
     * depth, and which screen draws underneath.
     * ⚠ `float: false`: the module owns all 64 rows. An overlay box would cover
     * the thing it drew. */
    [VIEW_CANVAS]:      { parent: VIEW_EDIT,       float: false,
                          crumb: () => canvasEditCrumb() || 'Canvas' },
    /* ⚠ Back is the module's first, like the canvas; and it owns all 64 rows. */
    [VIEW_CHAIN]:       { parent: VIEW_BLOCKS,     float: false,
                          crumb: () => engineModuleDisplayName(S.moduleId) || 'Module' },
};

/* Applying an Instrument choice. Extracted so the PICKER and the old
 * step-through path commit through one implementation — two copies of a write
 * that can retarget the screen is exactly the drift this tree keeps paying for.
 * Reads `S.instrSel`, which both paths set. */
/* ⭑ THE INSTRUMENT PICKER (Josh, 2026-09-04): ONE list — Move 1-4, every
 * Schwung generator by name, MIDI Ch 1-16, the tracks you may follow — with a
 * divider between the groups. Choosing a generator IS choosing Schwung: the
 * track becomes a Schwung track if it was not one, and the module loads. The
 * cursor opens on what the track has now. */
let genScanForTest = null;      /* tests: the module scan is an empty filesystem off-device */
export function soundSetGeneratorScanForTest(fn) { genScanForTest = fn; }
export function soundEnumPickForTest() { return (S.view === VIEW_ENUM && S.enumPick) ? { label: S.enumPick.label, options: S.enumPick.options.slice(), sel: S.enumPick.sel } : null; }
function openInstrPicker() {
    const allGens = genScanForTest ? genScanForTest() : engineListModules(specKeyFor('synth'));
    /*
     * The GENERATOR group is what a list filters -- Move 1-4, MIDI channels and
     * the track-follow rows are not modules and are never touched.
     *
     * ⚠ This is the picker a user actually chooses a synth in. The FX-block
     * browser (openBrowse) has the same filter for the same reason, but THIS
     * one is the surface that matters: it is the list you open to answer
     * "which instrument", and with 35 generators installed it is the long jog.
     */
    if (mlFilter && mlEligible(allGens).indexOf(mlFilter) < 0) mlFilter = null;
    let gens = allGens;
    if (mlFilter) {
        mlEnsure();
        const kept = ModuleLists.filterIds(mlState, mlRealIds(allGens), mlFilter);
        if (kept === null) { mlFilter = null; }
        else {
            const keep = Object.create(null);
            for (const id of kept) keep[id] = true;
            gens = allGens.filter(g => keep[moduleIdOf(g.path || g.id)]);
        }
    }
    let rows = instrPickerRows(GS.trackRoute, S.track, gens, GS.trackChannel, GS.nativeMode);
    /*
     * Under a LIST, the picker shows that list and nothing else.
     *
     * Upstream never filters its synthetic rows, and that is right for a picker
     * whose non-module rows are None / Move Left / Move Right -- controls you
     * always need. Here they are Move 1-4, sixteen MIDI channels and the
     * track-follow rows: twenty-odd entries that are exactly the jog a filter
     * exists to remove (Josh, 2026-09-09: "the non-schwung instruments
     * shouldn't show up on the list"). `All` is one click away and brings them
     * straight back, so nothing becomes unreachable.
     */
    if (mlFilter) rows = rows.filter(r => !!r.gen);
    /* The filter row leads, above None and its divider: it is the control that
     * says what the rest of the screen is showing, so it reads first. */
    rows.unshift({ listRow: true, label: 'List: ' + (mlFilter || 'All') });
    const curV = instrValueFor(S.track);
    const curGen = GS.trackRoute[S.track] === 0 ? moduleIdOf(engineLoadedModule(S.slot, 'synth')) : '';
    let cur = rows.findIndex(r => !r.divider && !r.listRow && r.taken == null && (r.gen ? r.gen.id === curGen : r.v === curV));
    /* A Schwung track with nothing loaded has no current entry: open on the
     * first generator, which is the choice it is waiting for. */
    if (cur < 0 && GS.trackRoute[S.track] === 0) cur = rows.findIndex(r => !!r.gen);
    /* Never the filter row: opening with the cursor on a control means the
     * first click changes the filter instead of choosing an instrument. Nor a
     * taken Move row: it is a note, not a choice. */
    if (cur < 0) cur = rows.findIndex(r => !r.divider && !r.listRow && r.taken == null);
    /*
     * ⚠ The screen this picker FLOATS OVER, captured before openEnumPicker
     * overwrites it.
     *
     * openEnumPicker records `from: S.view`, and every reopen here happens
     * while S.view is ALREADY VIEW_ENUM (a Lists-menu row acting, a toggle
     * rebuilding). Left alone, the picker becomes its own parent: soundStackDepth
     * walks enum -> enum -> enum and draws one more nested box on every trip
     * through the menu, and Back has a chain that never terminates. Reported
     * from the device as "the pop-up shows as multiple layers".
     */
    const floatOver = (S.view === VIEW_ENUM && S.enumPick) ? S.enumPick.from : S.view;
    /* A Move instrument another track owns is a NOTE row \u2014 centred, with the
     * owner, stepped over by the cursor (1-bit has no grey; UI_LANGUAGE \u00a76):
     * one dAVEBOx track per Move instrument (Josh, 2026-09-13). */
    openEnumPicker(INSTR_ROW_LABEL,
                   rows.map(r => r.divider ? { divider: true }
                       : r.taken != null ? { note: r.label + ' - T' + (r.taken + 1), hdr: false }
                       : (r.gen && mlIsFavorite(r.gen) ? FAV_MARK : '')
                         + loadedMark(!!(r.gen && curGen && r.gen.id === curGen), r.label)),
                   cur < 0 ? 0 : cur, (i) => commitInstrPick(rows[i]));
    /* The picker keeps the ROWS, not just their labels: the shift-click toggle
     * needs the `gen` behind the cursor, and the labels alone have lost it. */
    if (S.enumPick) { S.enumPick.rows = rows; S.enumPick.from = floatOver; }
}
function commitInstrPick(r) {
    if (!r || r.divider) return;
    /* Unreachable by the jog (a note row), kept as the guard it is. */
    if (r.taken != null) { showActionPopup(String(r.label).toUpperCase(), 'Track ' + (r.taken + 1) + ' has it'); return; }
    /* The filter row is a CONTROL. Cycling reopens the picker so the rows, the
     * cursor rule and the group dividers all come from openInstrPicker rather
     * than being patched in place. */
    if (r.listRow) { instrPickerCycleList(); return; }
    /* ⭐ LEAVING AUDIO clears every clip's steps and lets its samples go (Josh,
     * 2026-10-27, Q3: "clear them") — asked first, while there is anything to
     * lose; Yes comes back here through instrPickResume. Refused while
     * playing, as the Conductor is. */
    if (padSampled(GS.trackPadMode[S.track]) && r.v !== (GS.trackPadMode[S.track] === PMS ? INSTR_SLICER : INSTR_AUDIO)) {
        if (GS.playing) { showMenuInfo('Stop playback', 'to change the', 'track type.'); return; }
        if (!S.audioLeaveOk) {
            let any = false;
            for (let c = 0; c < NUM_CLIPS; c++) if (GS.clipNonEmpty[S.track][c]) { any = true; break; }
            if (any) {
                GS.confirmConvertToDrum = true; GS.confirmConvertToDrumSel = 1;
                GS.confirmConvertTrack = S.track; GS.confirmConvertAudio = 'leave';
                GS.confirmConvertTarget = r;
                S.dirty = true;
                return;
            }
        }
    }
    /* ⚠ A CONDUCTOR CHANGING TYPE NEEDS THE TRANSPORT STOPPED, and it has to be
     * said BEFORE anything is written — requestTrackModeChange refuses while
     * playing, so without this a Conductor would get its new ROUTE and keep its
     * Conduct mode: half a change, silently. */
    if (GS.trackPadMode[S.track] === PMC && r.v !== INSTR_CONDUCT && GS.playing) {
        showMenuInfo('Stop playback', 'to change the', 'track type.');
        return;
    }
    if (r.gen) {
        /* ⚠ `&& !wasConduct`: a Conductor with a parked Schwung route would take
         * this fast path and load a generator while STAYING a Conductor. It has
         * to go the long way round so applyInstrChangeNow converts it to Keys. */
        if (GS.trackRoute[S.track] === 0 && GS.trackPadMode[S.track] !== PMC && !padSampled(GS.trackPadMode[S.track])) {
            /* Already a Schwung track: the one you have re-selected just opens
             * (a reload would throw its state away); another one loads. */
            if (moduleIdOf(engineLoadedModule(S.slot, 'synth')) === r.gen.id) {
                /* From TRACK CONFIG the picker just closes onto the menu. */
                if (!S.pickFromMenu) S.pendingAction = { t: 'open', comp: 'synth' };
            }
            else { S.comp = 'synth'; requestModulePick(r.gen); }
        } else {
            /* A Move/MIDI track first becomes Schwung (reflavour rebuilds the
             * screen around the slot), THEN the generator loads into it. */
            S.genAfterReflavour = r.gen;
            S.instrSel = INSTR_SCHWUNG;
            commitInstrChoice();
        }
        S.dirty = true;
        return;
    }
    if (r.v === INSTR_NONE) {
        /* ⭐ NONE IS A SCHWUNG TRACK WITH NOTHING LOADED (Josh, 2026-10-21:
         * "should present as if the track were a schwung track with no
         * instrument loaded … to facilitate schwung chain preset loading
         * without having to select a dummy schwung instrument first") — the
         * state tracks 5-8 of a new project start in. Its chain, levels and
         * Presets row stay. On a Schwung track it is Remove on the generator
         * (gated as Remove is: REMOVE MODULE? when its macros or lanes would
         * go); from anywhere else the track becomes Schwung first and the
         * slot's generator is then cleared, the generator path's long way. */
        const none = { id: '', name: '[ none ]' };
        if (GS.trackRoute[S.track] === 0 && GS.trackPadMode[S.track] !== PMC && !padSampled(GS.trackPadMode[S.track])) {
            if (engineLoadedModule(S.slot, 'synth')) { S.comp = 'synth'; requestModulePick(none); }
        } else {
            S.genAfterReflavour = none;
            S.instrSel = INSTR_SCHWUNG;
            commitInstrChoice();
        }
        S.dirty = true;
        return;
    }
    S.instrSel = r.v;
    commitInstrChoice();
}
/* A track whose type just changed under an open sound menu (-> Audio): the
 * menu rebuilds around what the track now is. */
export function soundTrackTypeChanged(track) {
    if (S.active && S.track === track) S.pendingAction = { t: 'reflavour' };
}
/* The leave-Audio confirm's Yes: the pick it held, now made. */
export function instrPickResume(r) {
    if (!r) return;
    S.audioLeaveOk = true;
    try { commitInstrPick(r); } finally { S.audioLeaveOk = false; }
}

/*
 * File the generator under the cursor into the list being filtered to (or
 * Favorites on All). Answers false when the row is not a generator, so the
 * caller can fall through to the ordinary commit.
 */
/*
 * Cycle the list filter when the cursor is on the filter row. Answers false
 * for every other row (and every other picker) so the caller falls through to
 * the ordinary commit.
 */
function instrPickerCycleList() {
    const p = S.enumPick;
    if (!p || p.label !== INSTR_ROW_LABEL || !Array.isArray(p.rows)) return false;
    const r = p.rows[p.sel];
    if (!r || !r.listRow) return false;
    /*
     * The row opens a MENU rather than cycling blind.
     *
     * A click that silently advances a filter tells you nothing about what
     * else exists: Josh had the row on screen and still had "no way to add
     * modules to lists or create them", because both were hidden behind a
     * Shift+Click nobody announces. Everything the feature can do is now a
     * VISIBLE row.
     *
     * The generator under the cursor when the menu opened is remembered, so
     * the first row can act on it by name.
     */
    /* No generator: clicking the List row is about the LISTS, not about a
     * module. The module-scoped rows appear only when the menu is opened from
     * a generator (Shift+click), where which module is meant is unambiguous. */
    openListMenu(null);
    return true;
}

/*
 * The Lists menu: everything module lists can do, as rows.
 *
 * Built as its own enum picker whose `from` is the Instrument picker's own
 * `from`, NOT VIEW_ENUM: nesting one picker inside another leaves Back
 * stepping into a screen that has already been torn down.
 */
/* WHERE THE LISTS MENU CAME FROM, and therefore where its every exit returns.
 *
 * ⚠⚠ The menu is reachable from TWO pickers now (Josh, 2026-09-12: *"shift+click
 * on a module in the fx picker doesn't open the list menu for it, either on
 * regular or bus inserts"*), and every one of its eleven exits used to call
 * openInstrPicker() by name — so opening it from the FX browser and choosing a
 * filter would have dumped the user in the INSTRUMENT picker. One owner instead
 * of eleven literals. [[schwung-give-recurring-state-an-owner]] */
let mlMenuFrom = 'instr';                       /* 'instr' | 'browse' */
function mlReopen() {
    if (mlMenuFrom === 'browse') openBrowse(S.comp, S.browsePrompt);
    else openInstrPicker();
}

function openListMenu(gen, from) {
    mlMenuFrom = from || 'instr';
    mlEnsure();
    const lists = (mlState && mlState.lists) || [];
    const rows = [];
    const active = mlFilter || ModuleLists.FAVORITES;
    if (gen) {
        const id = moduleIdOf(gen.path || gen.id);
        const isIn = ModuleLists.isMember(mlState, active, id);
        /* The one-click path for the list you are already on... */
        rows.push({ act: 'toggle', gen,
                    label: (isIn ? 'Remove ' : 'Add ') + String(gen.name || gen.id) });
        /* ...and the overlay for filing into SEVERAL at once, which the row
         * above cannot do without switching filter per list. */
        rows.push({ act: 'member', gen,
                    label: 'Lists for ' + String(gen.name || gen.id) + '...' });
    }
    /* Only when something precedes it: a divider as row 0 is a rule under
     * nothing. */
    if (rows.length) rows.push({ divider: true });
    rows.push({ act: 'filter', name: null, label: (mlFilter ? '  ' : '\u00b7') + 'All' });
    for (const l of lists) {
        rows.push({ act: 'filter', name: l.name,
                    label: (mlFilter === l.name ? '\u00b7' : '  ') + l.name +
                           '  (' + l.modules.length + ')' });
    }
    rows.push({ divider: true });
    rows.push({ act: 'new', label: 'New List...' });
    /* Favorites cannot be renamed or deleted -- the rows are ABSENT rather
     * than present and refusing, the same way a position with nowhere to go is
     * not offered Move Left. Clear is allowed on it. */
    if (mlFilter && !ModuleLists.isProtected(mlFilter)) {
        rows.push({ act: 'rename', label: 'Rename ' + mlFilter + '...' });   /* both ask first */
        rows.push({ act: 'delete', label: 'Delete ' + mlFilter + '...' });
    }
    rows.push({ act: 'clear', label: 'Clear ' + active + '...' });   /* asks too */

    const prevFrom = S.enumPick ? S.enumPick.from : S.view;
    openEnumPicker('Lists', rows.map(r => r.divider ? { divider: true } : r.label),
                   rows.findIndex(r => !r.divider), (i) => commitListMenu(rows[i]));
    if (S.enumPick) { S.enumPick.rows = rows; S.enumPick.from = prevFrom; S.enumPick.gen = gen; }
    S.dirty = true;
}

/* Track the generator under the cursor, so the Lists menu can name it. Set on
 * every move through the Instrument picker rather than derived afterwards --
 * once the menu is open, the picker's rows are gone. */
let mlMenuGen = null;

/* The room a list row has, in pixels: the overlay's own width less what the
 * list spends around the text (box inset, row pad, scrollbar gutter). */
const ML_NAME_MAX_PX = 104;

/* A name the keyboard REJECTED, re-offered from the tick.
 *
 * It cannot be re-offered inside onConfirm: text_entry.mjs calls
 * onConfirm(buffer) and then runs closeTextEntry() UNCONDITIONALLY, so a
 * keyboard opened in the callback is torn down microseconds later -- the
 * screen vanishes and the user sees a click that did nothing. Same ordering
 * trap as the enum picker's commit-then-null. */
let mlNamePending = null;   /* { renaming, text, why } */

/* A module page's answer from the keyboard (canvasPageHook's openTextEntry),
 * delivered from the tick once the keyboard is down — and only if the editor
 * is still on the module that asked. */
let canvasTextAnswer = null;   /* { slot, comp, mod, done, text, cancelled } */

function soundTickCanvasTextAnswer() {
    if (!canvasTextAnswer || isTextEntryActive()) return;
    const q = canvasTextAnswer;
    canvasTextAnswer = null;
    if (S.slot !== q.slot || S.comp !== q.comp || S.moduleId !== q.mod) return;
    q.done(q.text, q.cancelled);
    S.dirty = true;
}

function soundTickListNamePending() {
    if (!mlNamePending || isTextEntryActive()) return;
    const q = mlNamePending;
    mlNamePending = null;
    showActionPopup(String(q.why || 'REJECTED'));
    openListNameEntry(q.renaming, q.text);
}

/*
 * Apply a Lists-menu row.
 *
 * Every write BRANCHES on mlSave(): a save that failed must never be reported
 * as done, or the list comes back on the next open having said it worked.
 */
/*
 * One module, EVERY list, as checkboxes -- upstream's membership screen, as an
 * overlay rather than a full screen (Josh, 2026-09-09: "i don't mind screen
 * sprawl when we're going to popup overlays. it's going into and out of lots
 * of full screen menus that concerns me").
 *
 * This is what the Lists menu's Add/Remove row cannot do: file one module into
 * THREE lists without switching the filter three times.
 */
function openListMembership(gen) {
    if (!gen) return;
    mlEnsure();
    const id = moduleIdOf(gen.path || gen.id);
    const lists = (mlState && mlState.lists) || [];
    const rows = lists.map((l) => ({
        act: 'member', name: l.name, gen,
        label: (ModuleLists.isMember(mlState, l.name, id) ? '[x] ' : '[ ] ') + l.name,
    }));
    rows.push({ divider: true });
    rows.push({ act: 'back', label: 'Done' });
    const prevFrom = S.enumPick ? S.enumPick.from : S.view;
    openEnumPicker('Member', rows.map(r => r.divider ? { divider: true } : r.label),
                   0, () => {});
    if (S.enumPick) { S.enumPick.rows = rows; S.enumPick.from = prevFrom; S.enumPick.gen = gen; }
    S.dirty = true;
}

/* Toggle one checkbox and STAY on the overlay -- a screen you must reopen per
 * tick is the thing this exists to avoid. */
function listMembershipClick() {
    const p = S.enumPick;
    if (!p || p.label !== 'Member' || !Array.isArray(p.rows)) return false;
    const r = p.rows[p.sel];
    if (!r || r.divider) return true;
    if (r.act === 'back') { openListMenu(p.gen); return true; }
    mlEnsure();
    const id = moduleIdOf(r.gen.path || r.gen.id);
    const now = ModuleLists.toggleMembership(mlState, r.name, id);
    if (now !== null && !mlSave()) {
        /* Put it back: a tick the file disagrees with undoes itself silently
         * on the next open, having looked like it worked. */
        ModuleLists.toggleMembership(mlState, r.name, id);
        showActionPopup('NOT SAVED');
    }
    const keep = p.sel;
    openListMembership(r.gen);
    if (S.enumPick) S.enumPick.sel = Math.min(keep, S.enumPick.rows.length - 1);
    return true;
}

/*
 * A confirm, as an overlay. Two rows, defaulting to No -- a destructive default
 * one click from the gesture that opened it is how a list disappears by
 * accident.
 */
function openConfirmOverlay(title, onYes) {
    const rows = [{ act: 'no', label: 'No' }, { act: 'yes', label: 'Yes' }];
    const prevFrom = S.enumPick ? S.enumPick.from : S.view;
    openEnumPicker('Confirm', rows.map(r => r.label), 0, () => {});
    if (S.enumPick) {
        S.enumPick.rows = rows;
        S.enumPick.from = prevFrom;
        S.enumPick.onYes = onYes;
        S.enumPick.title = title;
    }
    S.dirty = true;
}

function confirmOverlayClick() {
    const p = S.enumPick;
    if (!p || p.label !== 'Confirm' || !Array.isArray(p.rows)) return false;
    const yes = p.rows[p.sel] && p.rows[p.sel].act === 'yes';
    const fn = p.onYes;
    if (yes && typeof fn === 'function') fn();
    else mlReopen();
    return true;
}

/* Apply the Lists-menu row under the cursor, ahead of closeEnumPicker. Answers
 * false when the picker on screen is not the Lists menu. */
function listMenuClick() {
    const p = S.enumPick;
    if (!p || p.label !== 'Lists' || !Array.isArray(p.rows)) return false;
    commitListMenu(p.rows[p.sel]);
    return true;
}

function commitListMenu(r) {
    if (!r || r.divider) { mlReopen(); return; }
    mlEnsure();
    const active = mlFilter || ModuleLists.FAVORITES;

    if (r.act === 'filter') { mlFilter = r.name; mlReopen(); return; }

    if (r.act === 'toggle') {
        const id = moduleIdOf(r.gen.path || r.gen.id);
        const now = ModuleLists.toggleMembership(mlState, active, id);
        /* null = the toggle touched NOTHING; saying "removed" for that would
         * report a result that did not happen. */
        if (now === null) { showActionPopup('NO LIST'); mlReopen(); return; }
        if (!mlSave()) {
            /* Put the model back: a membership the FILE disagrees with undoes
             * itself on the next open, having said it worked. */
            ModuleLists.toggleMembership(mlState, active, id);
            showActionPopup('NOT SAVED');
        } else {
            showActionPopup(now ? 'ADDED' : 'REMOVED', active);
        }
        /* mlReopen REBUILDS the picker, which is what drops the row when you
         * remove the module you are looking at while filtered to that list —
         * otherwise the list disagrees with its own filter until the next open. */
        mlReopen();
        return;
    }

    if (r.act === 'clear') {
        /* Asked, like Delete (Josh, 2026-12-04): a clear empties a curated
         * list in one click as surely as a delete removes it. */
        openConfirmOverlay('Clear ' + active + '?', () => {
            const res = ModuleLists.clearList(mlState, active);
            if (res.ok) mlSave();
            mlReopen();
        });
        return;
    }

    if (r.act === 'delete') {
        const gone = mlFilter;
        /* Asked, not assumed. Deleting a curated list is the one action here
         * that destroys work, and it was doing it on a single click. */
        openConfirmOverlay('Delete ' + gone + '?', () => {
            const res = ModuleLists.deleteList(mlState, gone);
            if (res.ok && !mlSave()) {
                ModuleLists.createList(mlState, gone);
                showActionPopup('NOT SAVED');
            } else if (res.ok) {
                mlFilter = null;            /* the filter it named is gone */
                showActionPopup('DELETED', gone);
            }
            mlReopen();
        });
        return;
    }

    if (r.act === 'new' || r.act === 'rename') {
        openListNameEntry((r.act === 'rename') ? mlFilter : '', '');
        return;
    }
    if (r.act === 'member') { openListMembership(r.gen); return; }
    mlReopen();
}

/*
 * The keyboard for a new or renamed list. `renaming` is the list being
 * renamed, or '' to create; `prefill` seeds the field (a rejected name comes
 * back through here with its text intact).
 */
function openListNameEntry(renaming, prefill) {
    {
        /* Named, and recorded on S, so a test can drive the REAL callback
         * (soundListsConfirmNameForTest) instead of reimplementing its rules. */
        const onConfirmName = (text) => {
                const name = String(text || '').trim();
                /* Empty cancels. Backing out by clearing the field is a normal
                 * way to change your mind, not an error to scold. */
                if (!name) { mlReopen(); return; }
                /* Capped by PIXEL WIDTH, not characters: the font is
                 * proportional, so a character count both truncates names that
                 * fit and admits names that do not. Measured against the room a
                 * list row actually has. */
                if (typeof text_width === 'function' && text_width('[x] ' + name) > ML_NAME_MAX_PX) {
                    mlNamePending = { renaming, text: name, why: 'TOO LONG' };
                    return;
                }
                const res = renaming
                    ? ModuleLists.renameList(mlState, renaming, name)
                    : ModuleLists.createList(mlState, name);
                /* A rejection REOPENS the keyboard with the text intact and
                 * says why -- returning silently to the picker looks exactly
                 * like a click that did nothing. Deferred, because
                 * text_entry.mjs runs closeTextEntry() unconditionally after
                 * onConfirm and would tear down a keyboard opened here. */
                if (!res.ok) { mlNamePending = { renaming, text: name, why: res.err }; return; }
                if (!mlSave()) {
                    /* Undo: a list that reappears on the next open, having been
                     * announced as created, is worse than one that never did. */
                    if (renaming) ModuleLists.renameList(mlState, name, renaming);
                    else ModuleLists.deleteList(mlState, name);
                    mlReopen();
                    return;
                }
                /* Land ON what you just made -- creating a list to file into
                 * and then having to find it is the same jog twice. */
                mlFilter = name;
                mlReopen();
        };
        S.__lastListNameConfirm = onConfirmName;
        openTextEntry({
            title: renaming ? 'Rename List' : 'New List',
            initialText: (prefill !== undefined && prefill !== '') ? prefill : (renaming || ''),
            onConfirm: onConfirmName,
            onCancel: () => { S.__lastListNameConfirm = null; mlReopen(); },
        });
    }
}

/* ---- test hooks (mirroring soundSetGeneratorScanForTest above) ---------- */
export function soundListsResetForTest() { mlState = null; mlFilter = null; mlMenuGen = null; mlNamePending = null; }
export function soundListsSetFilterForTest(n) { mlEnsure(); mlFilter = n; }
export function soundListsFilterForTest() { return mlFilter; }
/* Drives the live keyboard's confirm and then the unconditional close, which
 * is exactly what text_entry.mjs does -- the ordering is the thing under
 * test, so a hook that skipped it would prove nothing. */
export function soundListsConfirmNameForTest(text) {
    const cb = S.__lastListNameConfirm;
    if (!cb) throw new Error('no list-name keyboard is open');
    cb(text);
    closeTextEntry();
}

/*
 * Shift+click on a generator opens the Lists menu FOR THAT GENERATOR.
 *
 * ⚠ It used to toggle immediately, against whichever generator a jog had last
 * passed over. That is unknowable from the screen: reaching the List row means
 * jogging UP THROUGH the other generators, so the menu reliably named the
 * wrong one -- caught by the membership test filing `nusaw` when `obxd` was
 * chosen. The module is now whatever you shift-clicked, and the menu SHOWS
 * which, so there is nothing to infer.
 */
function instrPickerToggleList() {
    const p = S.enumPick;
    if (!p || p.label !== INSTR_ROW_LABEL || !Array.isArray(p.rows)) return false;
    const r = p.rows[p.sel];
    if (!r || !r.gen) return false;
    mlMenuGen = r.gen;
    openListMenu(r.gen);
    return true;
}

function commitInstrChoice() {
    if (S.instrSel !== instrValueFor(S.track)) requestInstrChange(S.track, S.instrSel);
    S.dirty = true;
}

/* ── ITEM 16 (Josh, 2026-09-05): a change of instrument TYPE is destructive ──
 * "When instrument is changed from a schwung generator to a move track or midi
 * track, incompatible macros and automations need to be cleared. Give users a
 * warning and ask for confirmation before switching instrument TYPE."
 *
 * The TYPE is the route: Schwung chain / Move bus / MIDI out / none. A change
 * WITHIN a type (generator A → B, bus 1 → 2, channel 1 → 2) is not one and
 * asks nothing. What the new type cannot play is decided by ONE function,
 * targetCompatible, from the DESTINATION's capability — so the same rule
 * serves macro legs and automation lanes, and every direction of change:
 *   · chain params (synth / fxN)       → Schwung only
 *   · chain MIDI FX params (midi_fxN)  → every type but none: a Move or MIDI
 *                                        track plays through its parked slot's
 *                                        MIDI FX (syncTrackMidiFx)
 *   · Move bus FX params (move_fx:N:fxM) → Move only
 *   · the levels (slot:/move_fx:N: volume pan send_a send_b) → Schwung and
 *                                        Move (both have a strip)
 *   · seq: (davebox's own bank params)  → every type
 *   · MIDI targets: at / pb            → every type but none; cc:N → MIDI only
 */
const ROUTE_TYPE_NAMES = { 0: 'SCHWUNG', 1: 'MOVE TRACK', 2: 'MIDI TRACK' };
export function routeForInstr(v) {
    v = v | 0;
    if (v === INSTR_SCHWUNG || v === INSTR_NONE) return 0;   /* None: a Schwung track, nothing loaded */
    if (v >= INSTR_MIDI_CH) return 2;      /* a channel or a followed track */
    return 1;
}
/* a strip's levels, on both routes alike — the channel strip's too */
const LEVEL_KEYS = { volume: 1, pan: 1, send_a: 1, send_b: 1, eq_low: 1, eq_mid: 1, eq_mid_freq: 1, eq_high: 1, comp: 1 };
/* `target` in the automation store's grammar: "<slot>:<comp>:<key>",
 * "seq:<track>:<key>", or a bare MIDI target (at / pb / cc:N). */
export function targetCompatible(target, newRoute) {
    const t = String(target || '');
    if (t.indexOf('seq:') === 0) return true;
    if (t.indexOf('mac:') === 0) return newRoute === 0 || newRoute === 1;   /* a SnapMorph lane drives a chain or a bus */
    if (midiTargetIsMidi(t)) return midiTargetCC(t) >= 0 ? newRoute === 2 : true;
    const parts = t.split(':');
    if (parts.length < 3) return true;                 /* not a shape this rule knows: leave it */
    const comp = parts.slice(1, -1).join(':'), key = parts[parts.length - 1];
    return compCompatible(comp, key, newRoute);
}
function compCompatible(comp, key, newRoute) {
    if (comp === 'slot' || /^move_fx:\d+$/.test(comp))
        return LEVEL_KEYS[key] ? (newRoute === 0 || newRoute === 1) : (comp === 'slot' ? newRoute === 0 : newRoute === 1);
    if (/^move_fx:\d+:fx\d+$/.test(comp)) return newRoute === 1;
    if (/^midi_fx\d+$/.test(comp)) return true;   /* a track's MIDI FX play on every route */
    if (comp === 'synth' || /^fx\d+$/.test(comp)) return newRoute === 0;
    return true;
}
/* A macro LEG: chain / level / bank / midi (see the mapping model). */
export function legCompatible(leg, newRoute) {
    if (!leg) return true;
    if (leg.kind === 'bank' || leg.kind === AU_KIND) return true;
    if (leg.kind === MORPH_KIND) return newRoute === 0 || newRoute === 1;   /* a chain, or a Move track's bus */
    if (leg.kind === 'midi') return targetCompatible(leg.target, newRoute);
    if (leg.kind === 'level') return newRoute === 0 || newRoute === 1;
    if (leg.kind === 'chain') return compCompatible(leg.comp, leg.key, newRoute);
    return true;
}
/* ── BOTH MACRO STORES, ONE WALK (2026-11-22) ──────────────────────────────
 * A track's sound is driven from its own MACROS and from the GLOBAL macros
 * (a leg whose `track` names it). Every prune and follow — a type change, a
 * module swap, an FX reorder — walks both through here, so neither store can
 * be forgotten by one of them. `fn(leg, at)`, at = { owner, i, l }, owner the
 * track index for a track store or 'g' for the global one; a global leg's
 * track is `leg.track`. */
function forEachMacroLeg(fn) {
    const tm = GS.trackMacros || [];
    for (let t = 0; t < tm.length; t++) {
        const st = tm[t]; if (!st) continue;
        for (let i = 0; i < st.length; i++) {
            const mp = st[i]; if (!mp || !mp.legs) continue;
            for (let l = 0; l < mp.legs.length; l++) fn(mp.legs[l], { owner: t, i, l });
        }
    }
    const g = GS.globalMacros || [];
    for (let i = 0; i < g.length; i++) {
        const mp = g[i]; if (!mp || !mp.legs) continue;
        for (let l = 0; l < mp.legs.length; l++) fn(mp.legs[l], { owner: 'g', i, l });
    }
}
/* The track a leg drives, whichever store holds it. */
function legOwnerTrack(leg, at) { return at.owner === 'g' ? (leg && typeof leg.track === 'number' ? leg.track : -1) : at.owner; }
function macroStoreOf(owner) { return owner === 'g' ? GS.globalMacros : (GS.trackMacros && GS.trackMacros[owner]); }
/* Drop the legs `entries` names ([knobIdx, legIdx, owner]); an empty mapping
 * becomes null. A track store on screen re-mirrors to its chain (a leg pruned
 * only in JS would leave the ENGINE driving the old target); the global store
 * is mirrored nowhere and only its screen caches go. `noMirror`: the chain's
 * own mapping is about to be a preset's, and must stay it. True if any. */
function dropMacroLegs(entries, noMirror) {
    if (!entries || !entries.length) return false;
    const by = new Map();
    for (const [i, l, owner] of entries) {
        const ow = owner === undefined ? null : owner;
        if (!by.has(ow)) by.set(ow, new Map());
        const m = by.get(ow);
        if (!m.has(i)) m.set(i, new Set());
        m.get(i).add(l);
    }
    for (const [owner, drop] of by) {
        const store = macroStoreOf(owner);
        if (!store) continue;
        const slot = owner !== 'g' && GS.trackRoute[owner] === 0 ? slotIndex(owner) : -1;
        for (const [i, set] of drop) {
            const mp = store[i]; if (!mp) continue;
            const legs = mp.legs.filter((_, l) => !set.has(l));
            store[i] = legs.length ? { v: mp.v, legs } : null;
            if (owner === 'g') continue;
            if (!S.gmac && S.track === owner) S.knobAsn[i] = asnFromMacro(macroLeg0(store[i]));
            if (noMirror || slot < 0) continue;
            if (S.active) { macroMirrorToChainFor(i, store[i], slot); continue; }
            /* sound mode closed (a change asked for from the browser): its
             * write queue drains only while it is open */
            const ci = macroChainLegIdx(store[i]), leg = ci >= 0 ? store[i].legs[ci] : null;
            if (leg) engineSetChainParam(slot, 'knob_' + (i + 1) + '_set', leg.comp + ':' + leg.key);
            else engineSetChainParam(slot, 'knob_' + (i + 1) + '_clear', '1');
        }
        macroUndoRetire(owner);
        if (owner === 'g') globalMacroDropCaches();
    }
    return true;
}
/* What a change of `track` to `newRoute` would clear — from JS state only.
 * Both stores: the track's own macros and the global legs on that track. */
/* ...and, when a Move track takes ANOTHER Move instrument, what it leaves on
 * the old one's bus (`oldBus`, "move_fx:N:"): the effects are that
 * instrument's and stay with it, so a leg or a lane on them would go on
 * driving a sound that is no longer this track's - another track's, once one
 * takes that instrument. A Levels leg names no bus and follows the track. */
export function typeChangeImpact(track, newRoute, oldBus) {
    const legs = [];                                    /* [knobIdx, legIdx, owner] */
    const left = (comp) => !!oldBus && (String(comp || '') + ':').indexOf(oldBus) === 0;
    /* Within the type, only the old bus counts: everything else keeps whatever
     * standing it had. */
    const sameType = !!oldBus;
    forEachMacroLeg((leg, at) => {
        if (legOwnerTrack(leg, at) === track && (sameType ? leg.kind === 'chain' && left(leg.comp) : !legCompatible(leg, newRoute))) legs.push([at.i, at.l, at.owner]);
    });
    const lanes = [];                                   /* [clip, target] */
    for (let c = 0; c < NUM_CLIPS; c++)
        for (const e of automationEntriesFor(track, c))
            if (sameType ? left(String(e.target).replace(/^\d+:/, '')) : !targetCompatible(e.target, newRoute)) lanes.push([c, e.target]);
    return { legs, lanes, macros: legs.length, lanesN: lanes.length };
}
/* The picker's commit: a same-type change or a cost-free one applies at once;
 * a destructive one asks first (S.confirmTypeChange, drawn by ui_dialogs,
 * answered in ui_input_cc — the confirm-exit modal's shape). */
export function requestInstrChange(track, v) {
    /* ⭐⭐ CONDUCTOR IS A CONVERSION, NOT A DESTINATION — and this must come
     * FIRST. routeForInstr() below tests `v >= INSTR_MIDI_CH`, and 50 satisfies
     * it, so falling through would quietly route the track to MIDI.
     * requestTrackModeChange owns everything that follows: the confirm, the
     * refusal while playing, and the "conductor exists on T<n>" case. */
    if ((v | 0) === INSTR_CONDUCT) { requestTrackModeChange(track, PMC); return false; }
    /* AUDIO likewise: a conversion (it confirms, refuses while playing, and
     * offers to resample a track's clips first). */
    if ((v | 0) === INSTR_AUDIO) { requestTrackModeChange(track, PMA); return false; }
    if ((v | 0) === INSTR_SLICER) { requestTrackModeChange(track, PMS); return false; }
    const newRoute = routeForInstr(v);
    /* ONE TRACK PER MOVE INSTRUMENT: refuse BEFORE the type-change confirm —
     * otherwise Yes would clear the incompatible macros and lanes and THEN the
     * write would be refused, a destructive no-op. The picker never offers a
     * taken Move; this covers every other way a choice arrives. */
    if (newRoute === 1) {
        if (GS.nativeMode) return false;      /* never offered: there is no Move to play it */
        const owner = moveInstrOwner(GS.trackRoute, GS.trackChannel, v | 0, track);
        if (owner >= 0) { showActionPopup('MOVE ' + ((v | 0) + 1), 'Track ' + (owner + 1) + ' has it'); return false; }
    }
    const wasRoute = GS.trackRoute[track] | 0;
    const wasBus = moveBusForChannel(GS.trackChannel[track]);
    const newMove = wasRoute === 1 && newRoute === 1 && moveBusForChannel((v | 0) + 1) !== wasBus;
    if (newRoute !== wasRoute || newMove) {
        const oldBus = newMove ? moveBusPrefix(wasBus) : '';
        const im = typeChangeImpact(track, newRoute, oldBus);
        if (im.macros || im.lanesN) {
            GS.confirmTypeChange = { track, v, route: newRoute, oldBus, macros: im.macros, lanes: im.lanesN,
                                     typeName: newMove ? 'MOVE ' + ((v | 0) + 1) : ROUTE_TYPE_NAMES[newRoute] || '?' };
            GS.confirmTypeChangeSel = 1;                /* opens on No */
            S.dirty = true;
            return false;
        }
    }
    applyInstrChangeNow(track, v);
    return true;
}
function applyInstrChangeNow(track, v) {
    /* ⭐ Choosing a real instrument on a CONDUCTOR converts it back to KEYS —
     * never Drums, because a Conductor's note data is melodic. Silent (the
     * Keys direction asks nothing) and deferred to the tick, while the route
     * write below goes out from this callback.
     * ⚠ Placed here rather than in requestInstrChange so it runs on BOTH paths:
     * the immediate one and the type-change confirm's Yes. A No therefore leaves
     * the Conductor intact, which is what No has to mean. */
    if (GS.trackPadMode[track] === PMC || padSampled(GS.trackPadMode[track])) requestTrackModeChange(track, 0);
    applyInstrChoice(track, v);
    /* The screen must FOLLOW the new destination immediately — a track just
     * switched to MIDI has no chain to show, and a switch between Schwung
     * and Move changes flavour entirely. tick's follow only fires when the
     * TRACK changes, and it did not; without this you had to leave and
     * re-enter to see the change. Deferred because re-entry reads params. */
    if (S.active && S.track === track) S.pendingAction = { t: 'reflavour' };
    S.dirty = true;
}
/* Yes: the change, then the clearing — legs out of their mappings (an empty
 * mapping becomes null), lanes through automationClearKey in EVERY clip (the
 * store is per clip). One sidecar write. */
export function performTypeChange(c) {
    if (!c) return;
    const im = typeChangeImpact(c.track, c.route, c.oldBus);     /* recomputed: state may have moved */
    applyInstrChangeNow(c.track, c.v);
    if (dropMacroLegs(im.legs)) writeSidecar();
    for (const [clip, target] of im.lanes) automationClearKey(c.track, clip, target);
    S.dirty = true;
}
/* A project leaving Move (ui_project_convert): what of `track` cannot follow it
 * to `route` goes, as a type change's Yes clears it. */
export function dropForRoute(track, route) {
    const im = typeChangeImpact(track, route);
    if (dropMacroLegs(im.legs)) writeSidecar();
    for (const [clip, target] of im.lanes) automationClearKey(track, clip, target);
    S.dirty = true;
}
/* No: nothing changed; the picker comes back where it was. */
export function cancelTypeChange(c) {
    S.genAfterReflavour = null;
    if (c && S.active && S.track === c.track) S.pendingAction = { t: 'instrpick', menu: S.pickFromMenu };
    S.dirty = true;
}

/* ── the enum picker ───────────────────────────────────────────────────────
 *
 * The spec's law: a menu item adjusting an ENUM opens a picker; a CONTINUOUS
 * param is adjusted in place, because you do not need the list to know what a
 * filter cutoff is doing. This is the one picker that serves all of them —
 * slot config, the LFO, the instrument row — so a row only has to say what its
 * options ARE, not how to present them.
 *
 * ⚠ TWO options stay in place. A picker to choose between On and Off is a
 * screen to save one click, and §6 already says a two-state row toggles. The
 * threshold matches drawKitEnumOverlay's existing `options.length <= 2`, which
 * the canvas pickers have used since before any of this.
 *
 * `commit(i)` is the row's own setter, so the picker never needs to know what
 * it is editing — which is what lets one picker serve three screens. */
export function soundEnumPickable(options) { return !!options && options.length > 2; }
function openEnumPicker(label, options, sel, commit) {
    S.enumPick = { label, options, sel: Math.max(0, sel | 0), commit, from: S.view };
    S.view = VIEW_ENUM;
    S.dirty = true;
}
function closeEnumPicker(commitIt) {
    const p = S.enumPick;
    if (!p) return;
    if (commitIt && p.commit) p.commit(p.sel);
    /* Back to the screen underneath — unless the commit itself moved on (a
     * generator picked from the bank map enters its editor). */
    if (S.view === VIEW_ENUM) S.view = p.from;
    S.enumPick = null;
    S.dirty = true;
}
/*
 * The Instrument picker's Shift+click door, ANNOUNCED.
 *
 * Josh, 2026-09-10: "shift+click hint on module picker to get to favorites,
 * etc." Shift+click on a generator opens that module's Lists menu
 * (instrPickerToggleList) and nothing on screen said so -- the same complaint
 * openListMenu's own comment already records once: "both were hidden behind a
 * Shift+Click nobody announces". That pass made the LISTS reachable from a
 * visible row; the module-scoped half stayed a secret gesture.
 *
 * A HINT PILL, decided per CURSOR ROW, and only when that row is a MODULE
 * (`r.gen`). Shift does nothing on Move 1-4, the MIDI channels, the
 * track-follow rows or the List row, so the band is ABSENT there rather than
 * promising a gesture that is not offered -- the same rule Josh set for the
 * sound menu on 2026-09-04 ("pop up over the menu at the bottom on items where
 * it's relevant").
 *
 * TWO EARLIER CUTS, BOTH WRONG, BOTH WORTH NOT REPEATING:
 *   1. A `SHFT` value string on the row -- invents a second vocabulary for
 *      "this opens", and eats ~20px of the CURSOR row's label, which is the
 *      one row whose full name you want to read.
 *   2. CORNER BRACKETS around the row (`opens: true`). Right in the language
 *      (UI_LANGUAGE 3.6) and INVISIBLE in practice: `drawBrackets` inks colour
 *      1 unconditionally and a SELECTED row is filled white, so it drew white
 *      on white. It was built, tested, committed and DEPLOYED before the
 *      device showed nothing -- the test asserted the decorated row OBJECT
 *      rather than the pixels, so it passed over a dead feature.
 *      -> [[test-the-path-not-the-function]], [[led-and-render-observables-lie]]
 *
 * Decided AT RENDER TIME. `options` is built once in openInstrPicker and the
 * cursor moves afterwards, so a decision baked in at build time would describe
 * whichever row happened to be selected when the picker opened.
 */
/* ── the Instrument picker's box, in numbers ───────────────────────────────
 *
 * Josh, 2026-09-10, from the device: "overlay overlaps with the pill. make the
 * picker 4 lines instead of 5 and pull up the bottom to avoid the overlap."
 *
 * ⚠⚠ `visible` IS PINNED, AND THAT IS THE HALF THAT WAS ACTUALLY BROKEN.
 * drawKitList DERIVES the row count from the box height when a caller does not
 * say — `floor((h - 1) / rowH)` — and the hint band's height comes off that
 * height. So the list was FIVE rows on a row with no hint and FOUR on a row
 * with one: it reflowed under the cursor as you jogged between a MIDI channel
 * and a generator. Pinning the count makes the geometry fixed, so the band
 * appears and disappears in space that was already reserved for it.
 *
 * The arithmetic, so the next person changing one number can see the others:
 *   top        = 2                      (the crumb bar is gone; §noCrumbs)
 *   listTop    = top + 6        = 8     (drawKitStackedList's own inset)
 *   4 rows     @ rowH 10        = 8..47
 *   band       = MV_FOOTER_H 7  = 48..54
 *   box bottom = bottomY - 1    = 55
 * A row and the band cannot meet: 47 then 48, with the outline clear at 55. */
const INSTR_TOP_Y = 2, INSTR_BOTTOM_Y = 56, INSTR_ROWS = 4;
/* Exported so a test measures the band WHERE IT IS rather than re-deriving it
 * from a number copied out of here — the copy is how the last version of this
 * test ended up looking at the wrong six rows. */
export const INSTR_PICKER_GEOM = { topY: INSTR_TOP_Y, bottomY: INSTR_BOTTOM_Y, rows: INSTR_ROWS };

export function soundEnumPickHintsForTest() { return enumPickHints(); }

function enumPickHints() {
    const p = S.enumPick;
    if (!p || p.label !== INSTR_ROW_LABEL || !Array.isArray(p.rows)) return null;
    const r = p.rows[p.sel];
    if (!r || !r.gen) return null;
    /* Shift held: the click is what opens the lists now */
    return S.shiftHeld ? [['CLK', 'LISTS'], ['BACK', 'OUT']] : [['SHFT', 'LISTS'], ['BACK', 'OUT']];
}

function renderEnumPick() {
    const p = S.enumPick;
    /* The Instrument picker DROPS THE CRUMB BAR and spends the band on its own
     * box (Josh, 2026-09-10: "we can get rid of the track name and instrument
     * box above the picker to make more space up top"). It is the long jog
     * through 35 generators, and the crumb read "T<n> > INSTRUMENT", which is
     * the one thing the screen already makes obvious. The 11px it frees pays
     * for the hint band, so the visible row count does not drop. */
    const instr = !!(p && p.label === INSTR_ROW_LABEL);
    renderInChain(p ? p.options : [], p ? p.sel : 0, undefined,
                  instr ? { noCrumbs: true, topY: INSTR_TOP_Y, bottomY: INSTR_BOTTOM_Y,
                            visible: INSTR_ROWS, hints: enumPickHints() }
                        : undefined);
}

/* The path, INCLUDING the screen you are on, outermost first.
 *
 * ⚠⚠ It used to stop at the ancestors, on the reasoning that the current screen
 * is in front of you. That was wrong once the converted screens dropped their
 * headers: nothing then named where you WERE. Knobs and LFO 1 both read
 * "T3 > SOUND", and LFO 1 was indistinguishable from LFO 2 — Josh spotted it as
 * "why don't the lfo crumbs follow the knobs?", and they did: the RULE was the
 * problem, not the LFO's edges. Naming the current screen also makes the chains
 * symmetric, since each then names its own subject at the same depth.
 *
 * ⚠ Guarded against a cycle rather than trusting the table — a self-parent
 * would hang the render loop, which on this device means a dead UI and no
 * error anywhere. */
/* ⚠ `parent` may be a FUNCTION. Most screens sit at one place in the tree, but
 * the enum picker's parent is wherever it was opened from — it serves every
 * enum row in sound mode, so a static edge would be a lie. */
function treeParent(v) {
    const e = VIEW_TREE[v];
    if (!e) return null;
    return typeof e.parent === 'function' ? e.parent() : e.parent;
}

export function soundViewPath() {
    const self = VIEW_TREE[S.view];
    const out = self ? [self.crumb()] : [];
    let v = treeParent(S.view);
    for (let guard = 0; v != null && guard < 8; guard++) {
        const e = VIEW_TREE[v];
        /* ⚠ An UNTABLED ancestor contributes NOTHING — it does not get its view
         * NUMBER printed as a crumb. The blocks picker is the case: it is the
         * root everything falls back to, and it has no name of its own worth
         * showing, so the Instrument picker read "T3 > 0" on screen until this
         * stopped stringifying the enum. */
        if (e) out.unshift(e.crumb());
        v = treeParent(v);
    }
    return out;
}

/* How many boxes the stack draws: this screen plus every FLOATING ancestor up
 * to (not including) the first one that does not float. That non-floating
 * ancestor is the chain's ROOT — the screen drawn underneath and dimmed.
 * ⚠ A screen whose nearest ancestors all float has no root in the table at all;
 * the caller supplies the fallback (the blocks picker), which is the only screen
 * in sound mode that is always there. */
export function soundStackDepth() {
    if (!VIEW_TREE[S.view] || !VIEW_TREE[S.view].float) return 0;
    let d = 1, v = treeParent(S.view);
    for (let guard = 0; v != null && guard < 8; guard++) {
        const e = VIEW_TREE[v];
        if (!e || !e.float) break;
        d++; v = treeParent(v);
    }
    return d;
}

/* The screen drawn UNDER the stack: the nearest ancestor that does not float. */
function chainRootView() {
    let v = treeParent(S.view);
    for (let guard = 0; v != null && guard < 8; guard++) {
        const e = VIEW_TREE[v];
        if (!e || !e.float) return v;
        v = treeParent(v);
    }
    return null;
}

/* ⚠ RETIRED SCREEN (2026-10-04): the K-list (VIEW_KNOBS) has no door — each
 * macro's editor opens from its own knob on the MACROS card, touch + click
 * (soundMacroKnobClick), and its screens' Back lands on the card. Only
 * openKnobEditor's one-tick transient still sets VIEW_KNOBS. This renderer,
 * knobRowLabel and the VIEW_KNOBS jog/click/Back branches are left for a
 * deliberate removal. */
function renderKnobs() {
    /* Floats now: a submenu, and a plain list. The crumb says which track and
     * that you are in Knobs, so the header it used to draw is redundant. */
    renderInChain(S.knobAsn.map((a, i) =>
        /* `K1`..`K8`, not `Knob 1`: 13px against 34px, and the row's VALUE is the
         * part carrying information. With the long label the assignment was
         * eating into it — see compParamLabel.
         * ⭑ A MAPPED knob cannot say what it is in one target's name, so it
         * says what it DRIVES: `Cutoff +2`. Click enters and shows the legs. */
        ({ label: 'K' + (i + 1), hdr: true, value: knobRowLabel(i, a) })),
        S.knobIdx);
}

/* A screen that sits IN a chain: the root screen behind it, knocked back, with
 * this screen's own box on top and the path named over the header.
 *
 * ⚠ `drawRoot` is the CHAIN'S ROOT, not the immediate parent — the layers
 * between are drawn as empty slivers, so nothing needs to render them. Passing
 * the parent instead would put its content on screen behind a box that already
 * covers it, for nothing.
 *
 * ⚠⚠ The root must be one of OUR draws, never a hosted module canvas:
 * `renderEdit` hands the whole frame to the module, and compositing over a
 * surface that paints everything itself is where this would flicker. Every
 * caller below is one of our own list screens. */
function renderInChain(rows, sel, emptyMsg, opts) {
    /* ⭐ A SCREEN THE MODULE EDITOR OPENED DRAWS AS A FULL SCREEN, like stock's.
     *
     * davebox floats a selection-only list over the screen you came from — Josh's
     * 2026-08-27 ruling, and right for the TRACK VIEW, where the thing behind it
     * is the bank you are choosing for. It is wrong here: stock's swap list and
     * preset browser are full screens, and the editor is supposed to be no
     * different from stock. Floating one over the BLOCK PICKER also shows a
     * backdrop you did not come through, since the editor cannot be the backdrop
     * (it hands the frame to the grid).
     *
     * ⚠ The track-view path is untouched — same function, different arrival.
     *
     * ⭑ EXCEPT THE BUSES: from the Module page they float exactly as they do
     * from the Sound menu (Josh, 2026-09-26: "can we just use theh sound menu
     * overlay on the module page?"). Only Back differs — it returns to the
     * editor (ppErrandView). */
    if (ppErrandView !== null && ppErrandView !== VIEW_MODBUS && S.view === ppErrandView) {
        /* ⚠⚠ CLEAR FIRST. Nothing else does on this path: every render function
         * in soundRender owns its own clear, and the overlay path below got one
         * for free from renderBlocks() drawing the backdrop. Returning early
         * without one leaves the module editor's pixels underneath and the list
         * prints straight over them — reported from the device as "swap module
         * menu is printing directly overtop of the editor page". */
        clear_screen();
        const _h = opts && opts.hints && opts.hints.length ? opts.hints : null;
        drawKitList(rows, sel, Object.assign({ emptyMsg }, _h ? { visible: 4 } : (opts || {})));
        if (_h) { fill_rect(0, MV_FOOTER_Y - 3, 128, 64 - (MV_FOOTER_Y - 3), 0); drawKitHintRow(MV_FOOTER_Y, _h); }
        return;
    }
    /* The ROOT is the nearest ancestor that does not float — the blocks picker
     * for most chains, but the LFO screen for its own pickers, because the LFO
     * keeps its waveform strip and so stays a full screen (the spec's
     * not-a-list exception). Falling back to the blocks picker: it is the one
     * screen in sound mode that is always available. */
    const root = chainRootView();
    /* ⚠⚠ VIEW_EDIT is deliberately NOT drawn here even though it is the root of
     * the preset chain: it hands the frame to a hosted module canvas. The blocks
     * picker stands in — the crumb still names the module you are editing. */
    if (root === VIEW_LFO) renderLfo();
    else if (root === VIEW_MACROS) renderMacros();
    else renderBlocks();
    drawKitBackdropDim();
    drawKitStackedList(Math.max(1, soundStackDepth()), rows, sel,
                       Object.assign({ emptyMsg }, opts || {}));
    /* The track is the pinned head — you never lose which track you are in. */
    /* ⭑ `noCrumbs` buys that band back for a screen that would rather spend the
     * 11px on its own list -- opt-in, so every other chain screen keeps its
     * pinned head. */
    if (!(opts && opts.noCrumbs)) drawKitCrumbs([soundCrumbHead(), ...soundViewPath()]);
    /* ⭑ HINTS GO ON MV_FOOTER_Y, THE BOTTOM ROW, like every other hint pill in
     * the app (Josh, 2026-09-10: "the pill should sit on the bottom row where
     * they always do"). They were briefly drawn inside the box foot, which rose
     * and fell with the box and put the same pills at a different height here
     * than everywhere else. The box stops above this line by its own bottomY,
     * so the two never meet. */
    if (opts && opts.hints && opts.hints.length) {
        /* ⚠ CLEAR THE BAND FIRST. The picker floats over a STIPPLED backdrop
         * (drawKitBackdropDim), so pills drawn straight onto it sit on a field
         * of half-lit pixels instead of black.
         *
         * ⚠⚠ CLEAR FROM THE BOX'S BOTTOM, NOT `MV_FOOTER_Y - 3`. The sound
         * menu's own footer uses -3 because its pills POP OVER a full-height
         * list that owns every row down to the bottom. Here there is a BOX, and
         * -3 lands at y=54 while the box's bottom outline is at y=55 — so the
         * clear erased the border a line after drawing it. Josh, from the
         * device: "there's no bottom border but plenty of space for one."
         * Starting at `bottomY` keeps the outline and still clears everything
         * below it. */
        const clearY = (opts.bottomY != null) ? (opts.bottomY | 0) : (MV_FOOTER_Y - 3);
        fill_rect(0, clearY, 128, 64 - clearY, 0);
        drawKitHintRow(MV_FOOTER_Y, opts.hints);
    }
}

function renderKnobTarget() {
    /* A module row OPENS the param picker and shows no value of its own, so it
     * takes the chevron (§5.0: a chevron is a door). `(None)` is terminal — it
     * clears the assignment — so it does not.
     * ⭑ The header is gone: the crumb bar says which knob you are assigning,
     * which is all the header ever said. */
    renderInChain(S.knobTargets.map(t => ({ label: t.name, qual: t.qual,
                                            chevron: !!t.id })),
                  S.knobTargetIdx);
}

function renderKnobParam() {
    /* One step deeper in the same chain — so the root is still the KNOBS screen
     * and the TARGET picker beneath is a sliver, not a redraw. */
    renderInChain(S.knobParams.map(p => (p.mark != null ? { label: p.label, mark: p.mark } : p.label)),
                  S.knobParamIdx, S.knobTarget === MORPH_TARGET ? 'NO SNAPSHOTS' : 'NO PARAMS');
}

/* ---- MACROS: the bank of eight assignable parameters (spec §2) ----------
 *
 * ⭑RULED (Josh, 2026-09-02): eight assignable parameters from anywhere on the
 * track's sound — a chain component's param (a Move bus's insert FX likewise)
 * or a mixer level — each an ORDINARY automatable parameter, so a macro IS its
 * target: editing and automating a macro is editing and automating the
 * underlying parameter, no macro lane, and the module editor reflects it
 * because it is the same parameter. Jog-click opens the assign list (the
 * chain's knob-assign menu, moved here from Sound Control → Knobs, which is
 * gone) and is the ONE route to a target — Shift+touch quick-assign was
 * retired 2026-09-05; Mute/Delete + touch are the automation gestures every
 * knob has.
 *
 * THE STORE is davebox's (GS.trackMacros, sidecar `mac`) — see ui_state for
 * why not the chain DSP's own knob_N mappings: a target need not live in a
 * chain at all. The chain store is read ONCE, as a migration, for a track that
 * has never been seeded — and MIRRORED back on every commit, so a whole-chain
 * patch carries the assignments and a patch load merges them back.
 *
 * TARGET KINDS — one switch, in macroFullKey / macroCellFor / macroTurn:
 *   chain  { comp, key }   a chain param; comp is `synth`/`fx1`.. on a chain
 *                          slot, `move_fx:N:fxK` on a Move bus
 *   level  { key }         a mixer level (LEVEL_KNOB_SPECS): shares the levels'
 *                          own value cache and write path
 *   (a davebox BANK KNOB is a kind this switch can grow — Josh floated it
 *    2026-09-02; it would be a live control but not automatable until the
 *    automation store learns that target)
 *
 * READS happen in tick only, spread: one chain_params per component (cached
 * per slot in S.knobMeta), one value per macro at seed, then ONE round-robin
 * re-read per tick (every 8th while stopped) so a value moving under
 * automation or a module's own UI is seen — the touched knob is skipped, it
 * owns its value optimistically. A SWEEP costs zero reads: the value is owned
 * here and written absolutely (the turn law below). */

const MACRO_VIEWS = [VIEW_MACROS, VIEW_KNOBS, VIEW_KNOBLEGS, VIEW_KNOB_TARGET, VIEW_KNOB_PARAM, VIEW_GMAC_SCOPE];
/* Where the eight knobs ARE the macros: the page, and the assign screens that
 * float over it (so you hear what you are assigning). Never a global bus. */
function macrosActive() {
    /* The global page has no track, and is not a session BUS either. */
    return !!(S.active && (S.gmac || (!soundIsGlobal() && S.track >= 0)) && MACRO_VIEWS.indexOf(S.view) >= 0);
}
const EMPTY_MACROS = Object.freeze([null, null, null, null, null, null, null, null]);
/* ── A GLOBAL LEG CARRIES ITS OWN ADDRESS (2026-11-22) ─────────────────────
 * On the global page there is no S.track / S.slot to lean on: each leg names
 * its track (`track`, -1 = a session bus) and the slot follows from it. Every
 * read, write and metadata cache on the macro path asks these, never S.*
 * directly; off the global page they answer exactly what S.* says, so the
 * track macros are untouched. */
function legT(leg) {
    if (!S.gmac) return S.track;
    return (leg && typeof leg.track === 'number') ? leg.track : -1;
}
function legSlot(leg) {
    if (!S.gmac) return S.slot;
    /* a bus component (Master / Send FX, a Move bus insert) ignores the slot */
    if (leg && /^(move_fx:|master_fx|send_fx:)/.test(leg.comp || '')) return 0;
    if (leg && leg.kind === 'level') { const c = legLevelCtx(leg); return c ? c.slot : 0; }
    const t = legT(leg);
    return t >= 0 ? slotIndex(t) : 0;
}
/* S.knobMeta's key for a leg: the component alone on a track's page (one
 * slot), slot + component on the global page (eight slots and the buses). */
function kmKey(leg) { return S.gmac ? legSlot(leg) + '/' + leg.comp : leg.comp; }
/* Every automation edit on the macro path. A leg is its track's parameter,
 * whichever page turned it, so a GLOBAL macro records, overrides and moves the
 * resting value in ITS track's clip exactly as that track's own macro does
 * (Josh, 2026-12-12: "make sure global macros behave consistent with track
 * macros"). No track: a Master / Send FX, whose automation is the song's. */
function macAutoEdit(t, slot, fullKey, wire, prevWire) {
    automationParamEdit(t, t >= 0 ? effectiveClip(t) : -1, slot, fullKey, wire, prevWire);
}
/* Knob i's live legs that a track's clip can automate, each with its lane:
 * { leg, t, c, slot, fullKey, target }. A bus leg has none. */
function macroLanes(i, mp) {
    const out = [];
    for (const leg of macroLegs(mp)) {
        const t = legT(leg);
        if (t < 0 || !macroLive(leg)) continue;
        const ref = macroAutoRef(leg, t, i);
        if (!ref) continue;
        out.push({ leg, t, c: effectiveClip(t), slot: ref.slot, fullKey: ref.fullKey,
                   target: ref.slot === 'midi' ? ref.fullKey : ref.slot + ':' + ref.fullKey });
    }
    return out;
}
/* The knob's automation in the clips its legs play, every leg counted: 'auto'
 * when any lane is active, 'auto-off' when all that exist are off, else ''. */
function macroAutoMark(i, mp) {
    let any = false;
    for (const l of macroLanes(i, mp)) {
        const st = automationStateFor(l.t, l.c, l.target);
        if (st && st.active) return 'auto';
        if (st) any = true;
    }
    return any ? 'auto-off' : '';
}
/* Run `fn` as ONE undo unit for a knob that writes more than one lane. */
function macroGrouped(i, mp, fn) {
    const lanes = macroLanes(i, mp);
    if (lanes.length < 2) return fn();
    const clips = [];
    for (const l of lanes) if (!clips.some(c => c[0] === l.t && c[1] === l.c)) clips.push([l.t, l.c]);
    return automationGrouped('mac ' + (S.gmac ? 'g' : S.track) + ' ' + i, clips, fn);
}

/* ── A LEVEL LEG'S MIXER ───────────────────────────────────────────────────
 * On a track's page the levels are the screen's own cache (S.levelVals). A
 * GLOBAL leg names its track, so its level is addressed here and kept in
 * S.gLevels, by address: two knobs on one level agree. A MIDI track has none,
 * and Module Level is a Schwung chain's only. */
function legLevelCtx(leg) {
    const li = macroLevelIdx(leg), spec = LEVEL_KNOB_SPECS[li];
    if (!spec) return null;
    if (!S.gmac) return levelKnobSpec(li) ? { li, spec, slot: S.slot, comp: levelComp() } : null;
    const t = legT(leg), route = t < 0 ? -1 : GS.trackRoute[t] | 0;
    if (route === 0) return { li, spec, slot: slotIndex(t), comp: 'slot' };
    if (route === 1 && !spec.slotOnly) return { li, spec, slot: 0, comp: moveBusComp(moveBusForChannel(GS.trackChannel[t])) };
    return null;
}
const levelAddr = (c) => c.slot + '|' + c.comp + ':' + c.spec.key;
/* Its last known value, or null while it has not been read. */
function legLevelVal(c) {
    if (S.gmac) { const v = S.gLevels.get(levelAddr(c)); return v === undefined ? null : v; }
    return S.levelSeededFor === levelSeedKey() ? S.levelVals[c.li] : null;
}
/* Tick only: one read. */
function legLevelRead(c) {
    const raw = parseFloat(c.comp === 'slot' ? engineGetSlotParam(c.slot, c.spec.key) : engineGet(c.slot, c.comp, c.spec.key));
    if (!isFinite(raw) || raw < levelMin(c.spec)) return null;
    return c.spec.fader ? raw : Math.round(raw * 1000) / 1000;
}
function legLevelWrite(t, c, nv, was) {
    if (S.gmac) { S.gLevels.set(levelAddr(c), nv); S.gLevelPending.set(levelAddr(c), { t, c }); S.gLevelDirty = true; }
    else {
        S.levelVals[c.li] = nv;
        if (c.spec.key === 'volume') volumeMirror(nv, 'level');
        S.levelPending |= (1 << c.li);
        S.levelDirtySave = true;
    }
    const fk = c.comp + ':' + c.spec.key;
    macAutoEdit(t, c.slot, fk, lvWire(fk, nv), lvWire(fk, was));
}
/* Tick: the global legs' levels to their engines. Session's mixer keeps its
 * own copy of the strip it shows, so that one re-reads. */
function drainGlobalLevels() {
    for (const [addr, p] of S.gLevelPending) {
        const c = p.c, v = lvWire(c.spec.key, S.gLevels.get(addr));
        if (c.comp === 'slot') engineSetSlotParam(c.slot, c.spec.key, v);
        else engineSet(c.slot, c.comp, c.spec.key, v);
        if (p.t >= 0) GS.sessVolLevel[p.t] = -1;
        S.dirty = true;
    }
    S.gLevelPending.clear();
}

/* ── A PARAMETER THAT DOES NOT ANSWER ──────────────────────────────────────
 * A module may never answer a key it declares. Read every tick, it spent the
 * page's whole read budget (no knob after it ever seeded) and held up every
 * other leg on its own knob, whose detents piled up and landed at once when
 * the reading finally came. So: after a few empty reads the leg is SILENT -
 * it is asked again once a second, the turns meant for it are dropped, and
 * the knob's other legs go on without it. */
const LEG_SILENT_READS = 3;
const LEG_RETRY_MS = 1000;
function legReadKey(leg) {
    if (leg.kind === AU_KIND) return AU_KIND + ':' + legT(leg) + ':' + leg.key;
    if (leg.kind !== 'level') return kmKey(leg) + ':' + leg.key;
    const c = legLevelCtx(leg);
    return c ? levelAddr(c) : 'level:' + leg.key;
}
function legSilent(leg) {
    if (leg.kind !== 'chain' && leg.kind !== 'level' && leg.kind !== AU_KIND) return false;
    const r = S.macSilent[legReadKey(leg)];
    return !!r && r.n >= LEG_SILENT_READS;
}
function legReadDue(leg) {
    const r = S.macSilent[legReadKey(leg)];
    return !r || r.n < LEG_SILENT_READS || GS.clockMs >= r.at;
}
/* Note what a seeding read answered; returns it. */
function legHeard(leg, v) {
    const k = legReadKey(leg);
    if (v != null) { delete S.macSilent[k]; return v; }
    const r = S.macSilent[k] || (S.macSilent[k] = { n: 0, at: 0 });
    r.n++; r.at = GS.clockMs + LEG_RETRY_MS;
    return null;
}
/* The track's eight targets; an unseeded track reads as empty (tick migrates). */
function macroStore(track) {
    /* The GLOBAL page's store: asked for "the screen's" store (no track, or
     * its own -1). An explicit track still answers that track's. */
    if (S.gmac && (track == null || track < 0)) return GS.globalMacros;
    const t = (track == null) ? S.track : track;
    return (t >= 0 && GS.trackMacros[t]) || EMPTY_MACROS;
}
/* ── A MACRO IS A MAPPING, NOT A POINTER (2026-09-05) ──────────────────────
 * A slot is `{ v, legs: [ leg, … ] }`. A LEG is exactly the typed target
 * record this file has always used — chain / level / bank / midi — plus
 * `lo`/`hi`, fractions of the TARGET's own range, so a leg is portable across
 * targets with different units and `lo > hi` is an INVERTED leg for free.
 * `v` is the KNOB's own 0..1 position and means nothing yet: a ONE-leg
 * lo=0/hi=1 mapping takes the path it always took (the target's own value in
 * `S.macVals`, the travel law, the poll), which is what makes the reshape
 * invisible — nothing in this commit creates a second leg or a range.
 *
 * ⭑ `macroTarget(i)` still answers THE TARGET (leg 0), which is why every
 * consumer of a macro's IDENTITY — the automation owner, the cells, the card
 * hints, the ring paint, the touch gestures — is untouched by the reshape.
 * `macroMapping(i)` is the whole record, and only the store's own owners
 * (the commit, the mirror, the chain merge, the sidecar) reach for it. */
const EMPTY_LEGS = Object.freeze([]);
function macroMapping(i, track) { return macroStore(track)[i] || null; }
function macroLeg0(mp) { return (mp && mp.legs && mp.legs[0]) || null; }
function macroLegs(mp) { return (mp && mp.legs) || EMPTY_LEGS; }
/* Wrap a bare typed target as a whole-range one-leg mapping. */
/* What a leg keeps when its target changes: how far the knob pushes it, and
 * how it travels. */
function legShapeOf(leg) {
    const k = { lo: leg.lo, hi: leg.hi };
    if (legFullTravel(leg)) k.travel = 'full';
    return k;
}
function makeMapping(leg) {
    return leg ? { v: null, legs: [Object.assign({ lo: 0, hi: 1 }, leg)] } : null;
}
/* Where a mapping's chain form lives: the FIRST chain-kind leg, or -1. It is
 * the leg the chain store mirrors and the leg a patch load re-points. */
function macroChainLegIdx(mp) { return macroLegs(mp).findIndex(l => l && l.kind === 'chain'); }
function macroTarget(i, track) { return macroLeg0(macroMapping(i, track)); }

/* ── A MAPPED KNOB (design §3, built 2026-09-05) ───────────────────────────
 * A mapping is MAPPED once it has a second leg or a leg with a range. Then
 * the knob stops BEING a parameter: `v` is the knob's own position and the
 * authority, and each leg's output is the fraction `lo + v·(hi − lo)` of that
 * leg's own range, written by the target's own write path.
 *
 * ⭑ Automation is Josh's ruling A (2026-09-05): every leg records its OWN
 * lane, exactly as a plain macro does. There is no macro lane and no new
 * target kind — which is why a mapped turn below calls the same
 * automationParamEdit the plain turn always called, once per leg.
 *
 * ⚠ TWO consequences, written here because both look like bugs when met cold:
 *   1. The poll SKIPS a mapped knob. `v` cannot be inferred back from targets
 *      that may disagree, so automation moving the legs leaves `v` where the
 *      hand left it — and the first turn after playback JUMPS. That is the
 *      cost of A; no soft-takeover is built (it would need its own ruling).
 *   2. A range is BAKED into a recorded lane. Re-ranging a leg does not
 *      re-shape data already RECORDED — but it DOES move the target now
 *      (Josh, 2026-09-10, reversing §6.2), applied by macroTick's range pass
 *      at `lo + v·(hi − lo)` with `v` held still. */
function macroMulti(mp) { return macroLegs(mp).length > 1; }
/* ── TRAVEL (Josh, 2026-09-10) ─────────────────────────────────────────────
 * "any way to add a Travel title to the macro setup alongside hi/lo that goes
 * from full to bounded" — so the trade is per LEG instead of one law for the
 * whole fork.
 *
 *   BOUNDED (the default, and what every existing knob keeps): the knob steps
 *     the target the target's OWN way — two detents a voice, four an enum step
 *     — and the range is a wall it stops at. Small range, small travel.
 *   FULL: the knob's whole physical sweep crosses lo..hi, which is the `v`
 *     machinery a multi-leg knob already uses.
 *
 * ⚠⚠ FULL IS THE SLOW-KNOB TRAP MADE OPTIONAL, and that is the point. Driving
 * an 8-value enum through 255 knob positions means ~32 detents per step and
 * every small turn does nothing — right for a filter, wrong for Voices. It is
 * now the user's call per leg rather than mine for everyone.
 * → [[schwung-canvaskit-continuous-cell-default-is-the-slow-law]] */
function legFullTravel(leg) { return !!leg && leg.travel === 'full'; }
/* Does this mapping run on `v` — the knob's own position — rather than on the
 * target's steps? TWO reasons it can: more than one leg (they must agree on
 * something, and `v` is it), or a leg the user set to FULL travel.
 * ⚠ Deliberately NOT the same question as macroMulti, which stays "does this
 * knob drive more than one thing" — that is a DISPLAY identity (the MAC slug,
 * the percentage read-out) and a one-leg knob keeps its parameter's name and
 * value however it travels. */
function macroVDriven(mp) { return macroMulti(mp) || macroLegs(mp).some(l => legFullTravel(l) || l.kind === MORPH_KIND); }
/* A leg that does not use its target's whole range. ⭑ On a ONE-leg mapping
 * this is NOT the `v` machinery — see the turn law: a single ranged leg is the
 * PLAIN path plus a clamp, so it keeps the plain path's FEEL (two detents a
 * voice on an int, four a step on an enum). Deriving a knob position from the
 * value and stepping THAT would put 255 positions across an 8-value target and
 * every detent would be eaten by rounding — the slow-knob law, predictable by
 * arithmetic ([[schwung-canvaskit-continuous-cell-default-is-the-slow-law]]). */
function legRanged(leg) { return !!leg && (leg.lo !== 0 || leg.hi !== 1); }
/* A leg's range as ABSOLUTE bounds on its target, quantised to the target's
 * own grid so an int or enum bound lands on a real value. Ordered, because
 * `lo > hi` is the inverted leg and the BOUNDS do not invert — the direction
 * does (the turn flips the step's sign). */
function legBounds(leg, min, max, cell) {
    const span = max - min;
    let a = min + Math.min(leg.lo, leg.hi) * span;
    let b = min + Math.max(leg.lo, leg.hi) * span;
    if (cell) { a = clampValue(cell, a); b = clampValue(cell, b); }
    return [a, b];
}
/* Apply a leg's range to a value the plain path just stepped. */
function legClamp(v, leg, min, max, cell) {
    if (!legRanged(leg) || v == null) return v;
    const [a, b] = legBounds(leg, min, max, cell);
    return Math.max(a, Math.min(b, v));
}
/* An inverted leg turns the other way. */
function legSteps(leg, steps) { return (leg.lo > leg.hi) ? -steps : steps; }
/* Any leg addressable here — the mapped equivalent of macroLive. */
function macroMappingLive(mp) { return macroLegs(mp).some(l => macroLive(l)); }
/* True while any addressable leg that is READ (a chain param, a level) has no
 * previous value yet — the mapped turn must not run before then (its prev goes
 * to the automation owner as the lane's rest point). A silent leg is not
 * waited for: the turn goes on without it. */
function macroLegsUnseeded(i, mp) {
    const legs = macroLegs(mp), cells = S.macLegCells[i], vals = S.macLegVals[i];
    if (!cells || !vals) return true;
    for (let j = 0; j < legs.length; j++) {
        /* A SnapMorph leg is seeded once its snapshots and their modules'
         * metadata are in (ui_snapmorph's own cache, filled by the tick). */
        if (legs[j].kind === MORPH_KIND) { if (!morphReady(S.track, i, legs[j])) return true; continue; }
        if (legUnread(legs[j], cells[j], vals[j])) return true;
    }
    return false;
}
/* This leg's value is on its way: it is one that is read, it can be turned,
 * and it has neither answered nor gone silent. */
function legUnread(leg, cell, val) {
    if (leg.kind === 'level') { const c = legLevelCtx(leg); return !!c && legLevelVal(c) == null && !legSilent(leg); }
    if (leg.kind === AU_KIND) {                        /* All Slices: the others are the clip's, always in */
        const t = legT(leg), st = SEQ_AUTO_TARGETS[leg.key];
        return !!st && st.bank === AU_SLICES_BANK && !!auMacroMeta(leg, t) && auInfo(t, AU_SLC).state === 2
            && auMacroValue(t, leg.key, false) == null && !legSilent(leg);
    }
    if (leg.kind !== 'chain') return false;
    if (!cell) return true;                            /* metadata not in yet */
    if (cell.vanished || MACRO_UNTURNABLE[cell.kind]) return false;   /* never written anyway */
    return val == null && !legSilent(leg);
}
/* A leg's chain cell, or null: only chain legs have one. Kept per LEG (not
 * per knob) because two legs on one knob can be different components. */
function legCell(leg) { return leg && leg.kind === 'chain' ? macroCellFor(leg) : null; }

/* WRITE one leg at fraction `f` of its own range, and record it on its own
 * lane. `prev` is the leg's last known value (chain legs only — the other
 * kinds keep their own cache). Returns the new value, or null when nothing
 * moved or the leg is not addressable here (module swapped, off-route,
 * off-mode) — an unaddressable leg is simply skipped, exactly as an
 * unassigned macro is. */
function legWriteNorm(t, leg, f, cell, prev, knob) {
    f = Math.max(0, Math.min(1, f));
    if (leg.kind === MORPH_KIND) {
        /* SNAPMORPH: `f` is the position along the snapshot list; the engine
         * writes every shared parameter in one bulk SET (transient, made an
         * edit by morphTick once the hand is off). The LANE is the knob's own
         * position (Josh, 2026-09-13: the morph knob is what shows up in the
         * automation page, not the params it drives) — so it records `v`,
         * the inverse of the leg's window, and returns it as the leg's value
         * so the next turn's prev is the last knob position. A GLOBAL morph
         * drives the whole device, so no track's clip holds a lane for it. */
        if (knob == null || !macroLive(leg)) return null;
        const n = morphApply(t, knob, leg, f, 'turn');
        if (n == null) return null;
        const v = legNormToV(leg, f);
        const wire = String(Math.round(v * 10000) / 10000);
        const prevWire = prev == null ? wire : String(Math.round(prev * 10000) / 10000);
        if (t >= 0) macAutoEdit(t, 'mac', t + ':' + knob, wire, prevWire);
        return v;
    }
    if (leg.kind === 'level') {
        const c = legLevelCtx(leg), was = c ? legLevelVal(c) : null;
        if (was == null) return null;
        const min = levelMin(c.spec);
        const nv = Math.round((min + f * (c.spec.max - min)) * 1000) / 1000;
        if (nv !== was) legLevelWrite(t, c, nv, was);
        return nv;
    }
    if (leg.kind === 'bank') {
        const meta = bankMacroMeta(leg, t);
        if (!meta) return null;
        const was = bankMacroValue(leg, t);
        const nv = Math.max(meta.min, Math.min(meta.max, Math.round(meta.min + f * (meta.max - meta.min))));
        if (nv === was) return nv;
        bankMacroWriteFor(t, leg, nv);
        const ref = macroAutoRef(leg, t);
        if (ref) macAutoEdit(t, ref.slot, ref.fullKey, String(nv), String(was));
        return nv;
    }
    if (leg.kind === AU_KIND) {
        const meta = auMacroMeta(leg, t), was = meta ? auMacroValue(t, leg.key, false) : null;
        if (was == null) return null;
        const nv = Math.round(meta.min + f * (meta.max - meta.min));
        auMacroWrite(t, leg.key, nv);
        return nv;
    }
    if (leg.kind === 'midi') {
        if (!midiTargetOnRoute(leg.target, t)) return null;
        const was = midiVal(t, leg.target);
        const nv = Math.round(f * midiTargetMax(leg.target));
        if (leg.target === 'pb') GS.pbSpring[t] = null;      /* the hand owns it again */
        if (nv !== was) midiSendValue(t, leg.target, nv, was, true);
        return nv;
    }
    /* A chain leg. ⭑ clampValue quantises to the cell's own grid, which is
     * what gives §6.5 (an ENUM leg takes a SUB-RANGE of the option list) for
     * free: the options ARE the grid, so a fraction lands on one of them. */
    if (!cell || cell.vanished || MACRO_UNTURNABLE[cell.kind]) return null;
    const nv = clampValue(cell, cell.min + f * (cell.max - cell.min));
    if (prev == null) return null;                     /* never read (silent): nothing to rest on */
    if (nv == null || nv === prev) return nv;
    queueWrite(leg.key, commitString(cell, nv), leg.comp, legSlot(leg));
    macAutoEdit(t, legSlot(leg), macroFullKey(leg), commitString(cell, nv), commitString(cell, prev));
    return nv;
}
/* READ a leg's current value back as a 0..1 fraction of its own range — how
 * `v` is seeded, so nothing jumps the moment a range or a second leg is
 * added. The chain kind is the only one that costs a round trip. */
function legReadRaw(t, leg, cell) {
    /* A SnapMorph leg has nothing to read back: its value IS the knob's
     * position, and a fresh leg starts at the first snapshot. It never
     * anchors (macroAnchorIdx), so this only ever seeds a morph-only knob. */
    if (leg.kind === MORPH_KIND) return 0;
    if (leg.kind === 'level') { const c = legLevelCtx(leg); return c ? legLevelVal(c) : null; }
    if (leg.kind === 'bank') return bankMacroMeta(leg, t) ? bankMacroValue(leg, t) : null;
    if (leg.kind === AU_KIND) return auMacroMeta(leg, t) ? auMacroValue(t, leg.key, false) : null;
    if (leg.kind === 'midi') return midiTargetOnRoute(leg.target, t) ? midiVal(t, leg.target) : null;
    if (!cell || cell.vanished) return null;
    return parseValue(cell, engineGet(legSlot(leg), leg.comp, leg.key));   /* ⚠ a round trip */
}
/* That raw value as a 0..1 fraction of the leg's target's own range. */
function legRawToNorm(t, leg, cell, raw) {
    if (raw == null) return null;
    let min = 0, max = 1;
    if (leg.kind === MORPH_KIND) { /* already a 0..1 position */ }
    else if (leg.kind === 'level') { const c = legLevelCtx(leg); if (!c) return null; min = levelMin(c.spec); max = c.spec.max; }
    else if (leg.kind === 'bank') { const m2 = bankMacroMeta(leg, t); if (!m2) return null; min = m2.min; max = m2.max; }
    else if (leg.kind === AU_KIND) { const m2 = auMacroMeta(leg, t); if (!m2) return null; min = m2.min; max = m2.max; }
    else if (leg.kind === 'midi') { max = midiTargetMax(leg.target); }
    else { if (!cell || cell.vanished) return null; min = cell.min; max = cell.max; }
    if (max === min) return null;
    return Math.max(0, Math.min(1, (raw - min) / (max - min)));
}
/* A MULTI knob's ANCHOR: the first leg it can actually address. `v` follows
 * this leg, and a turn then imposes `v` on all of them. */
/* ⚠ Never a SnapMorph leg: it has no value to read back, so it cannot tell the
 * poll whether anything moved — anchoring on it would re-seed `v` to 0 on
 * every poll and drag the whole knob to the first snapshot. */
/* ⚠ Nor a chain leg whose parameter is gone or has no range (`cells`): it is
 * never written, so it would never move and the knob would stop following. */
function macroAnchorIdx(mp, cells) {
    return macroLegs(mp).findIndex((l, j) => l.kind !== MORPH_KIND && macroLive(l) && !legSilent(l)
        && !(l.kind === 'chain' && cells && cells[j] && cells[j].vanished));
}
/* Invert a leg's own fraction back through its range to the KNOB's position —
 * the seed of `v` from leg 0. A whole-range leg is the identity; an inverted
 * leg (lo > hi) inverts here too, which is what keeps "adding a range does not
 * move anything" true in both directions. */
function legNormToV(leg, n) {
    if (n == null) return null;
    const span = leg.hi - leg.lo;
    if (!span) return 0;
    return Math.max(0, Math.min(1, (n - leg.lo) / span));
}
/* ── WHAT A MULTI-TARGET KNOB IS CALLED (Josh, 2026-09-05) ─────────────────
 * *"just do Mac[n]"*, numbered *"sequentially increasing … on the bank"* — so
 * a multi knob's slug is `MAC1`, `MAC2`, … **by its position among the multi
 * knobs of this bank**, not by how many parameters it drives. That is what
 * makes it an IDENTIFIER: the first form, `MLT<param count>`, left four
 * three-leg knobs on one page all reading the same thing.
 *
 * Four characters is the slug's budget (`shortLabel`'s default cap, and the
 * reason the very first form `CUTF+2` was being trimmed on the device).
 * `MAC8` fits — a bank has eight knobs, so the ordinal never reaches two
 * digits.
 *
 * ⚠ The ordinal is POSITIONAL, so it renumbers: if K1 and K4 are multi and
 * K1's second leg is removed, K4 becomes MAC1. That is inherent to counting
 * them and it is Josh's call — numbering by KNOB index instead (K4 → MAC4)
 * would be stable but loses "how many macros do I have".
 *
 * The TOUCHED HEADER is wide, so it complements the slug rather than repeating
 * it: the slug says WHICH knob, the header says what it DRIVES (`CUTF +2`). */
function macroMultiOrdinal(track, i) {
    const st = macroStore(track);
    let n = 0;
    for (let j = 0; j <= i && j < 8; j++) if (macroMulti(st[j])) n++;
    return n;
}
function macroMultiLabel(track, i) { return 'MAC' + macroMultiOrdinal(track, i); }
function macroMultiName(mp) {
    const L = macroLegs(mp);
    const first = L[0] ? legShortName(L[0]) : '';
    return L.length > 1 ? (first + ' +' + (L.length - 1)) : first;
}
function legShortName(leg) {
    if (leg.kind === MORPH_KIND) return 'Morph';
    if (leg.kind === 'level') { const s = LEVEL_KNOB_SPECS[macroLevelIdx(leg)]; return s ? s.label : 'Lvl'; }
    if (leg.kind === 'bank') { const m = bankMacroMeta(leg, legT(leg)); return m ? m.abbrev : 'Bank'; }
    if (leg.kind === AU_KIND) { const st = SEQ_AUTO_TARGETS[leg.key]; return st ? st.label : 'Smp'; }
    if (leg.kind === 'midi') return midiTargetName(leg.target).split(' ')[0];
    const km = S.knobMeta[kmKey(leg)];
    const c = metaParamFor(km, leg.key);
    return c ? shortLabel(String(c.name || c.label || leg.key)) : leg.key;
}
function macroLevelIdx(m) { return LEVEL_KNOB_SPECS.findIndex(x => x.key === m.key); }
/* `<comp>:<key>` — the automation owner's fullKey, and the editor's. */
function macroFullKey(m) {
    if (m.kind === 'level') { const c = legLevelCtx(m); return (c ? c.comp : levelComp()) + ':' + m.key; }
    return m.comp + ':' + m.key;
}
/* ── THE MIDI KIND (spec §2b, 2026-09-03): `{kind:'midi', target}` with target
 * `cc:<n>` (MIDI tracks only) / `at` / `pb` (every route). The value is
 * davebox's (GS.trackMidiVals — no readback on the wire); a turn sends NOW
 * through tN_pa_midi_out and is heard by the owner as a raw-target edit. */
export function midiVal(t, target) {
    const v = GS.trackMidiVals[t] && GS.trackMidiVals[t][target];
    return (typeof v === 'number') ? v : midiTargetDefault(target);
}
function midiTargetOnRoute(target, t) {
    if (midiTargetCC(target) >= 0) return GS.trackRoute[t] === 2;
    return midiTargetIsMidi(target);
}
/* Send a MIDI knob's value now and remember it; `edit` also tells the owner
 * (lock / take / rest), which every knob on a bank does. */
export function midiSendValue(t, target, nv, cur, edit) {
    const max = midiTargetMax(target);
    nv = Math.max(0, Math.min(max, nv | 0));
    if (!GS.trackMidiVals[t]) GS.trackMidiVals[t] = {};
    GS.trackMidiVals[t][target] = nv;
    host_module_set_param('t' + t + '_pa_midi_out', target + ' ' + midiTargetTo14(target, nv));
    if (edit) automationParamEdit(t, effectiveClip(t), 'midi', target, String(nv), String(cur == null ? nv : cur));
    S.midiValsDirty = true;
    GS.screenDirty = true;
}
function pbText(v) { const p = Math.round(((v - PB_CENTRE) / PB_CENTRE) * 100); return (p > 0 ? '+' : '') + p + '%'; }
const PB_SPRING_MS = 200;
/* The pitch-bend SPRING (Josh: "snap back automatically on a reasonable
 * curve"): from the release value to centre over PB_SPRING_MS, ease-out
 * cubic, sent at tick rate — and recorded if Record is on, as a wheel's
 * return would be. Shift + turn LATCHES (pbLatched): no spring until the next
 * plain touch-release. Runs from soundTick, resting included. */
/* One per TRACK: a knob can bend several, and each must come back. The return
 * is the same gesture as the bend (one recorded pass, one undo unit): it stays
 * open until the spring lands, which ends it. */
function pbSpringTick() {
    for (let t = 0; t < NUM_TRACKS; t++) {
        const sp = GS.pbSpring[t];
        if (!sp) continue;
        pbSpringTo(t, sp, Math.min(1, (GS.clockMs - sp.t0) / PB_SPRING_MS));
    }
}
function pbSpringTo(t, sp, k) {
    const e = 1 - Math.pow(1 - k, 3);
    const nv = Math.round(sp.from + (PB_CENTRE - sp.from) * e);
    const cur = midiVal(t, 'pb');
    if (nv !== cur) midiSendValue(t, 'pb', nv, cur, true);
    if (k >= 1) { GS.pbSpring[t] = null; automationParamTouch(t, effectiveClip(t), 'midi', 'pb', false); }
}
/* Leaving sound mode: nothing ticks the spring any more, so it lands now. */
function pbSpringFinish() {
    for (let t = 0; t < NUM_TRACKS; t++) if (GS.pbSpring[t]) pbSpringTo(t, GS.pbSpring[t], 1);
}
/* The hand let go of track t's bend. True when a spring took it over (it ends
 * the gesture); `latch` keeps the bend where it is. */
function pbRelease(t, latch) {
    GS.pbLatched[t] = !!latch;
    const cur = midiVal(t, 'pb');
    if (latch || cur === PB_CENTRE) return false;
    GS.pbSpring[t] = { from: cur, t0: GS.clockMs };
    return true;
}

/* A macro's AUTOMATION target string — the store's own key. A chain or level
 * macro is `<slot>:<comp>:<key>`; a bank macro is `seq:<track>:<dspKey>`; a
 * MIDI macro is its raw target. */
/* `knob` (0..7) is needed only by a SnapMorph leg, whose lane is the KNOB's
 * own position (`mac:<track>:<knob>`) — it is the one kind whose identity is
 * not in the leg itself. Callers that know the knob pass it; null → no lane. */
function macroAutoTarget(m, track, knob) {
    const t = S.gmac ? legT(m) : (track == null) ? S.track : track;
    if (S.gmac && t < 0) return null;                  /* a bus: no track's clip holds it */
    if (m.kind === MORPH_KIND) return (knob == null) ? null : 'mac:' + t + ':' + knob;
    if (m.kind === 'bank') { const key = seqAutoKeyFor(m.bank, m.k, m.alt); return key ? 'seq:' + t + ':' + key : null; }
    if (m.kind === AU_KIND) return 'seq:' + t + ':' + m.key;
    if (m.kind === 'midi') return m.target;
    return legSlot(m) + ':' + macroFullKey(m);
}
/* ...and the (slot, fullKey) pair the owner's gesture API takes for it. */
function macroAutoRef(m, track, knob) {
    const t = S.gmac ? legT(m) : (track == null) ? S.track : track;
    if (S.gmac && t < 0) return null;
    if (m.kind === MORPH_KIND) return (knob == null) ? null : { slot: 'mac', fullKey: t + ':' + knob };
    if (m.kind === 'bank') { const key = seqAutoKeyFor(m.bank, m.k, m.alt); return key ? { slot: 'seq', fullKey: t + ':' + key } : null; }
    if (m.kind === AU_KIND) return { slot: 'seq', fullKey: t + ':' + m.key };
    if (m.kind === 'midi') return { slot: 'midi', fullKey: m.target };
    return { slot: legSlot(m), fullKey: macroFullKey(m) };
}
/* A knob the page can address: assigned, and present on this route / pad mode. */
function macroLive(m) {
    if (!m) return false;
    /* A chain track, or a Move track on ITS OWN bus screen (S.bus is set there
     * with S.track ≥ 0; a session bus has no track). */
    if (m.kind === MORPH_KIND) return morphLegValid(m) && (S.gmac || S.track >= 0 && ((GS.trackRoute[S.track] | 0) === 0 || (GS.trackRoute[S.track] | 0) === 1));
    if (m.kind === 'level') return !!legLevelCtx(m);
    if (m.kind === 'bank') return !!bankMacroMeta(m, legT(m));
    if (m.kind === AU_KIND) return !!auMacroMeta(m, legT(m));
    if (m.kind === 'midi') return midiTargetOnRoute(m.target, legT(m));
    return true;
}

/* ── BANK-KNOB TARGETS (Josh, 2026-09-03: "keep these", by number) ──────────
 * davebox's own bank knobs as macro targets — the allow-list below IS the
 * ruling; anything not on it (the destructive one-shots, Steps Mode, the
 * quantize actions, Resolution) is not offered. A bank macro is a LIVE
 * control and shows on the page, but it does not record, lock, mute or
 * clear: the automation store has no target for sequencer params (yet).
 * Its bank belongs to a pad mode: melodic for CLIP..SEQ ARP, both for LIVE
 * ARP, drum for ALL LANES — off-mode it reads UNASSIGNED, like a vanished
 * chain target. Two entries have no generic knob: DELAY's Clock Feedback is
 * the K1 alternate (S.delayClockFb, touch + click), and the ALL LANES direction is a
 * custom knob (bankParams[t][7][6], -1 = unset). */
function bankMacroOnMode(bank, padMode) {
    if (auAutoBank(bank)) return false;          /* an Audio clip's sound: no bank card, not a macro (soundSeqMirror) */
    if (padMode === PMC) return false;
    /* An Audio track: no HARMONY, DELAY, SEQ ARP or LIVE ARP target (Josh,
     * 2026-10-31: "nope") — CLIP and NOTE FX stay. */
    if (padSampled(padMode) && bank >= 2 && bank <= 5) return false;
    if (bank === 7) return padMode === PMD;
    if (bank === 5) return true;
    return padMode !== PMD;
}
/* The knob's descriptor for a bank target — abbrev/full/min/max/fmt/sens —
 * or null when the bank is not on this track's pad mode. */
function bankMacroMeta(m, track) {
    const t = (track == null) ? S.track : track;
    if (t < 0 || !bankMacroOnMode(m.bank, GS.trackPadMode[t])) return null;
    if (m.alt === 'clkfb') return { abbrev: 'ClkFb', full: 'Clock Feedback', min: -100, max: 100, fmt: fmtSign, sens: 1 };
    if (m.bank === 7 && m.k === 6) return { abbrev: 'Dir', full: 'All Lanes Dir', min: 0, max: 3, fmt: fmtPlayDir, sens: 16 };
    const pm = BANKS[m.bank] && BANKS[m.bank].knobs[m.k];
    if (!pm || pm.scope === 'stub' || !pm.abbrev) return null;
    return pm;
}
function bankMacroAllowed(bank, k, alt) {
    return BANK_MACRO_ALLOW.some(e => e.bank === bank && e.k === k && (e.alt || null) === (alt || null));
}
function bankMacroValue(m, track) {
    const t = (track == null) ? S.track : track;
    if (m.alt === 'clkfb') return GS.delayClockFb[t] | 0;
    const v = GS.bankParams[t] && GS.bankParams[t][m.bank] ? GS.bankParams[t][m.bank][m.k] : 0;
    return (m.bank === 7 && v < 0) ? 0 : (v | 0);
}
/* The write: the same path the bank's own knob takes, so the bank page, the
 * DSP and the macro cannot disagree. */
function bankMacroWrite(m, nv) { bankMacroWriteFor(S.track, m, nv); }
function bankMacroWriteFor(t, m, nv) {
    if (m.alt === 'clkfb') {
        GS.delayClockFb[t] = nv;
        host_module_set_param('t' + t + '_delay_clock_fb', String(nv));
    } else if (m.bank === 7 && m.k === 6) {
        GS.bankParams[t][7][6] = nv;
        host_module_set_param('t' + t + '_all_lanes_playback_dir', String(nv));
    } else {
        GS.bankParams[t][m.bank][m.k] = nv;
        applyBankParam(t, m.bank, m.k, nv);
        if (m.bank === 5 && m.k === 0 && nv !== 0) GS.lastTarpStyle[t] = nv;
    }
    GS.screenDirty = true;
}
/* THE SCREEN'S COPY of an automated bank knob. The ENGINE applies a `seq:`
 * lane's value itself, at the tick, ahead of the tick's notes; the owner reads
 * where it has each one (pa_seq_vals, on the poll) and hands us (track, key,
 * value) to show. So this writes the mirrors the bank cards draw from and
 * NOTHING ELSE — a set_param from here would be a second, later writer of a
 * value the engine has already moved past, and would store a playback value
 * as the clip's own setting. Runs from the owner's tick whether or not sound
 * mode is open.
 *
 * ⚠⚠ REGISTERED FROM init() (ui.js), NOT from this module's body. It WAS a
 * module-scope `automationRegisterSeqApply(...)` call, and in the shipped
 * BUNDLE esbuild orders this module's body BEFORE ui_automation's — so the
 * registration ran and was then wiped by ui_automation's own
 * `var seqApplier = null`. Node runs a dependency's body first, so every test
 * passed while the device silently never applied a sequencer lane (Josh,
 * 2026-09-11: "the actual values on the sequencer bank oled cells don't change
 * on playback even though they have dots"). A runtime registration cannot
 * depend on module order at all. */
export function soundSeqMirror(track, key, val) {
    const st = SEQ_AUTO_TARGETS[key];
    if (!st || track < 0 || track > 7 || !isFinite(val)) return false;
    const nv = Math.max(st.min, Math.min(st.max, val | 0));
    /* an Audio clip's sound: the SAMPLE editor's copy */
    if (st.bank === AU_AUTO_BANK) return padSampled(GS.trackPadMode[track]) && auAutoMirror(track, st.field, nv);
    if (st.bank === AU_SLICES_BANK) return GS.trackPadMode[track] === PMS && auSlicesAutoMirror(track, st.field, nv);
    const m = { kind: 'bank', bank: st.bank, k: st.k };
    if (st.alt) m.alt = st.alt;
    if (!bankMacroOnMode(m.bank, GS.trackPadMode[track])) return false;   /* off-mode: nothing to show */
    if (bankMacroValue(m, track) === nv) return true;
    if (m.alt === 'clkfb') GS.delayClockFb[track] = nv;
    else {
        GS.bankParams[track][m.bank][m.k] = nv;
        /* The CLIP card's direction also lives per clip, for the clip views. */
        if (key === 'clip_playback_dir' && GS.clipPlaybackDir && GS.clipPlaybackDir[track])
            GS.clipPlaybackDir[track][GS.trackActiveClip[track]] = nv;
    }
    GS.screenDirty = true;
    return true;
}

/* The SEQUENCER's automatable settings for a track, as a snapshot sees them
 * (Josh, 2026-09-05: a snapshot holds "any automatable param, in fact"): every
 * SEQ_AUTO_TARGETS key that is ON for the track's pad mode → its value. The
 * restore writes through the bank knob's own path, exactly as automation
 * playback does, and skips a key whose value already matches. */
export function seqAutoSnapshot(track) {
    const out = {};
    for (const key in SEQ_AUTO_TARGETS) {
        const st = SEQ_AUTO_TARGETS[key];
        if (!bankMacroOnMode(st.bank, GS.trackPadMode[track])) continue;
        const m = { kind: 'bank', bank: st.bank, k: st.k };
        if (st.alt) m.alt = st.alt;
        const v = bankMacroValue(m, track);
        if (isFinite(v)) out[key] = v | 0;
    }
    return out;
}
export function seqAutoRestore(track, map) {
    if (!map || typeof map !== 'object') return 0;
    let n = 0;
    for (const key in map) {
        const st = SEQ_AUTO_TARGETS[key];
        const val = map[key];
        if (!st || !isFinite(val)) continue;
        if (!bankMacroOnMode(st.bank, GS.trackPadMode[track])) continue;
        const nv = Math.max(st.min, Math.min(st.max, val | 0));
        const m = { kind: 'bank', bank: st.bank, k: st.k };
        if (st.alt) m.alt = st.alt;
        if (bankMacroValue(m, track) === nv) continue;
        bankMacroWriteFor(track, m, nv);
        n++;
    }
    if (n) GS.screenDirty = true;
    return n;
}

/* A bank card's knob turned UNDER A HELD STEP (Josh, 2026-09-03: "a held step
 * plus a turn locks the knob if it is an automation target"): one whole step
 * per detent — deliberate, no accumulation — written live through the bank's
 * own path and heard by the owner as the step's lock. False when the knob is
 * not a target on this pad mode (the caller then declines, as before). */
export function bankKnobLockTurn(track, bank, k, altMode, delta) {
    const alt = (altMode && bank === 3 && k === 0) ? 'clkfb' : null;
    const key = seqAutoKeyFor(bank, k, alt);
    if (!key) return false;
    const m = { kind: 'bank', bank, k };
    if (alt) m.alt = alt;
    const meta = bankMacroMeta(m, track);
    if (!meta) return false;
    const tr = bankMacroTravel(meta);
    const cur = bankMacroValue(m, track);
    const nv = Math.max(meta.min, Math.min(meta.max, cur + (delta > 0 ? 1 : -1) * tr.step));
    if (nv === cur) return true;
    bankMacroWriteFor(track, m, nv);
    automationParamEdit(track, effectiveClip(track), 'seq', track + ':' + key, String(nv), String(cur));
    GS.screenDirty = true;
    return true;
}

/* The travel for a bank int: whole steps only (a bank value IS an integer),
 * range-normalised to ~255 positions with the declared step as a floor;
 * detents per step from the bank's own feel (a list or toggle keeps its
 * deliberate 8/16), the continuous ones the chain law's 2. */
/* A bank param as a macro target: the page law's int rule, unless the param
 * declares its own detent cost (meta.sens — the deliberate ones). */
function bankMacroTravel(meta) {
    const step = pageIntStep(meta.min, meta.max, 1);
    const sens = (meta.sens && meta.sens > 1) ? meta.sens : pageIntDetents(meta.min, meta.max);
    return { step, sens };
}
/* ...and for a macro LEG on one: a ranged leg turns across its OWN span (Josh,
 * 2026-10-31: bounded at 120-140 BPM, "pretty useless if i can only make 4 big
 * 5 bpm jumps") — the same law, over Lo..Hi instead of the whole range. */
function legIntTravel(leg, meta) {
    if (!legRanged(leg)) return bankMacroTravel(meta);
    const [a, b] = legBounds(leg, meta.min, meta.max);
    return bankMacroTravel(Object.assign({}, meta, { min: Math.round(a), max: Math.round(b) }));
}
function bankMacroCell(m, meta, v) {
    const span = meta.max - meta.min;
    const cell = { label: meta.abbrev, name: meta.full, text: String(meta.fmt ? meta.fmt(v) : v).toUpperCase() };
    if (span <= 1) { cell.kind = 'pill'; cell.norm = v ? 1 : 0; }
    else if (span <= 16) { cell.kind = 'valsq'; }
    else if (meta.min < 0) { cell.kind = 'arcbip'; cell.signed = Math.max(-1, Math.min(1, (v - (meta.min + meta.max) / 2) / (span / 2))); }
    else {
        /* a ranged leg's arc runs Lo..Hi: Tempo held to 120-140 is full at 140 */
        const [a, b] = (typeof m.lo === 'number' && legRanged(m)) ? legBounds(m, meta.min, meta.max) : [meta.min, meta.max];
        cell.kind = 'arc'; cell.norm = b > a ? Math.max(0, Math.min(1, (v - a) / (b - a))) : 0;
    }
    return cell;
}
const MACRO_UNTURNABLE = { file: 1, text: 1, opaque: 1 };

/* ── THE CHAIN STORE IS A MIRROR (Josh, 2026-09-03: "put it back") ─────────
 * davebox's store is the owner; the chain DSP's knob_N mappings are written
 * as a MIRROR of every chain-kind macro on a chain slot, so a whole-chain
 * PATCH carries the assignments (the host's patch serializer keeps them) —
 * and a patch LOAD reads them back through the same merge the first-visit
 * migration uses. A level macro has no chain form: mirrored as CLEAR, and
 * the merge keeps it when the chain slot is empty.
 * ⭑ A mapping mirrors its FIRST CHAIN-KIND LEG — the patch format has one
 * target per knob, so a leg's range and every other leg stay in the sidecar. */
function macroMirrorToChain(i, mp) {
    if (S.bus || S.track < 0 || GS.trackRoute[S.track] !== 0) return;
    macroMirrorToChainFor(i, mp, S.slot);
}
/* The same mirror against an EXPLICIT slot, for a deferred caller (an undo) whose
 * slot may no longer be the one showing. `slot < 0` means "not chain-addressable". */
function macroMirrorToChainFor(i, mp, slot) {
    if (slot < 0) return;
    const ci = macroChainLegIdx(mp), leg = ci >= 0 ? mp.legs[ci] : null;
    if (leg) queueChainWrite('knob_' + (i + 1) + '_set', leg.comp + ':' + leg.key, slot);
    else queueChainWrite('knob_' + (i + 1) + '_clear', '1', slot);
}

/* ── THE MERGE from the chain store: first visit, and after a patch load ──
 * Two knobs (four reads) per tick; committed whole when the walk completes
 * and persisted, so the first-visit migration never runs again for this
 * track. Rule per knob: a chain-store assignment WINS; an empty chain slot
 * keeps a level macro (the chain cannot express one) and clears a chain one.
 * ⭑ With legs (2026-09-05): the chain store re-points the mapping's FIRST
 * CHAIN-KIND LEG and keeps that leg's RANGE and every other leg; a mapping
 * with no chain leg gains one at the front; an empty chain slot drops the
 * chain leg and leaves the rest (an empty mapping becomes null). A one-leg
 * mapping is therefore exactly the old behaviour.
 * A Move bus or a MIDI track has no chain store: seeded empty at once.
 * Returns true while still walking. `S.macMergeWanted` asks for a re-run on
 * a seeded track (the patch-load path). */
/* Drop the mapping's first chain leg (the chain slot is empty); null when
 * that was its only leg. Never mutates the stored mapping. */
function macroDropChainLeg(mp) {
    const ci = macroChainLegIdx(mp);
    if (ci < 0) return mp || null;
    const legs = mp.legs.slice(); legs.splice(ci, 1);
    return legs.length ? { v: mp.v, legs } : null;
}
/* Re-point the mapping's first chain leg at `leg`, KEEPING its lo/hi; a
 * mapping with no chain leg gains one at the front, at whole range. */
function macroSetChainLeg(mp, leg) {
    if (!mp || !macroLegs(mp).length) return makeMapping(leg);
    const legs = mp.legs.slice(), ci = macroChainLegIdx(mp);
    if (ci >= 0) legs[ci] = Object.assign({}, leg, legShapeOf(legs[ci]));
    else legs.unshift(Object.assign({ lo: 0, hi: 1 }, leg));
    return { v: mp.v, legs };
}
function macroMigrateTick() {
    const t = S.track;
    if (t < 0) return false;
    const seeded = !!GS.trackMacros[t];
    if (seeded && !S.macMergeWanted) return false;
    if (S.bus || GS.trackRoute[t] !== 0) {
        S.macMergeWanted = false;
        if (!seeded) { GS.trackMacros[t] = [null, null, null, null, null, null, null, null]; writeSidecar(); }
        return false;
    }
    if (S.macMigrateFor !== t) {
        S.macMigrateFor = t; S.macMigrateK = 0;
        S.macMigrateTmp = seeded ? GS.trackMacros[t].map(mp => macroDropChainLeg(mp))
                                 : [null, null, null, null, null, null, null, null];
    }
    for (let n = 0; n < 2 && S.macMigrateK < 8; n++, S.macMigrateK++) {
        const a = readKnobAsn(S.macMigrateK);
        if (a.target && a.param)
            S.macMigrateTmp[S.macMigrateK] =
                macroSetChainLeg(GS.trackMacros[t] ? GS.trackMacros[t][S.macMigrateK] : null,
                                 { kind: 'chain', comp: a.target, key: a.param });
    }
    if (S.macMigrateK < 8) return true;
    GS.trackMacros[t] = S.macMigrateTmp;
    macroUndoRetire(t);
    S.macMigrateFor = -1; S.macMigrateTmp = null; S.macMergeWanted = false;
    S.macSeededFor = '';                                /* cells and values re-seed */
    writeSidecar();
    S.dirty = true;
    return false;
}
/* A whole-chain patch just loaded: its knob mappings are the truth for the
 * chain-kind macros. Runs from the tick, spread, the next time the macros
 * are looked at. */
function macroMergeAfterPatch() { S.macMergeWanted = true; S.macMigrateFor = -1; }

/* ── the turn law: movy's, applied in JS on an ABSOLUTE value ───────────────
 *
 * ⭑⭑ These knobs used to forward to the chain DSP as relative CCs and let it
 * decide (`chain_midi.c`, the CC 71-78 branch). That cost both resolution and
 * feel, for three separate reasons:
 *
 *  1. **The hardware delta magnitude was DROPPED.** The shadow framework hands
 *     davebox an ACCUMULATED detent count, and we sent exactly one tick per
 *     event regardless — so a fast turn moved LESS than a slow one. Same bug
 *     the session mixer had, same fix: drain the accumulator.
 *  2. **Sending N ticks instead would have been worse.** The DSP accelerates on
 *     the elapsed time BETWEEN events, and N events delivered in one batch are
 *     all stamped at once — every one of them at maximum acceleration.
 *  3. **The DSP's base step is the param's DECLARED step**, so a param
 *     declaring 0.1 over 0..1 has ten positions and nothing can recover them.
 *
 * So the value is owned here and written absolutely. The DSP's own
 * `knob_mappings[].current_value` accumulator goes unused as a result — nothing
 * reads it under SA. ⚠ If a relative-CC writer for these knobs ever comes
 * back, the two accumulators will disagree and the knob will jump on the
 * first turn.
 *
 * The law is RANGE NORMALISATION: the per-detent step is a fraction of the
 * param's own range, so every knob sweeps in the same number of detents
 * whatever its units — a wide range (reso 0.5..20) does not crawl and a narrow
 * one is not hair-trigger. movy (`MIN_STEP_RANGE_FRAC` = 1% of range) and
 * canvaskit (255 positions across the range, N detents each) are the SAME law
 * at different resolutions; expressed below in canvaskit's terms, because that
 * is what the block editor and the session mixer already use — so all three
 * knob surfaces match. Pinned by tests/js/test_macros_bank.mjs. */

/* ── KNOB TRAVEL — the dial, per param type ────────────────────────────────
 *
 * Josh, on the first cut: "knob travel end to end is too fast." It was movy's
 * unscaled 100 detents per sweep (and movy's own on-screen knobs are 200 — its
 * `ARC_DELTA_SCALE` halves them, which this had not ported).
 *
 * PER TYPE because one compromise cannot serve a 0..1 cutoff, an eight-voice
 * count and a three-entry waveform list. Read it as:
 *   `positions` = distinct values a full sweep crosses (step = span/positions)
 *   `sens`      = detents per position
 *   sweep       = positions x sens detents, end to end
 */
/* ⭐ THE PAGE LAW (Josh, 2026-09-13): a macro feels like the generated module
 * editor's knob for the same parameter — see PAGE_KNOB in ui_engine, where the
 * numbers are imported from the host's knob engine. This table WAS canvaskit's
 * continuous-cell default (255 positions × 2 detents = 510 a sweep) — 2.5× the
 * wrist of nusaw's own detune knob, which is exactly what Josh felt.
 *   float: 0.5 % of the range per detent, one detent a position — ~200 to sweep.
 *   int:   at least a whole unit per detent (perDetentStep); a NARROW range
 *          (2..16) takes ENUM_DELTA_DIV detents a unit, like a list — see
 *          macroCellFor, which sets the per-cell sens.
 *   enum:  ENUM_DELTA_DIV detents an option (unchanged; it always matched). */
const KNOB_TRAVEL = {
    float: { positions: PAGE_KNOB.positions, sens: 1 },
    int:   { positions: PAGE_KNOB.positions, sens: 1 },
    enum:  { positions: 0, sens: PAGE_KNOB.enumDiv },
};
/* Shift = FINE, as on the pages: a tenth of the step (an int never below one
 * whole unit), and the detent gate lifted so one click is one option. */
function fineStepFor(cell) {
    if (cell.options) return 1;
    if (cell.type === 'int') return Math.max(1, Math.round(cell.step * PAGE_KNOB.fine));
    return cell.step * PAGE_KNOB.fine;
}

/* The editable cell for a chain macro: makeCell (ui_discover) gives it the
 * bank editor's widget vocabulary and its short label from the target's
 * chain_params entry; the TRAVEL is this file's law (above), laid over the
 * discover defaults — so a macro knob feels like the levels and the session
 * mixer. `null` while the component's metadata has not been read;
 * `{ vanished: true }` when the target is not among the params the component
 * now exposes (module swapped) — drawn UNASSIGNED, never as a blank knob. */
/* `P5` for element 5 of a `pad` child level: the repeated element's tag in a
 * list row and a header. */
function childTag(prefix, n) { return String(prefix).charAt(0).toUpperCase() + n; }
/* The metadata row for a leg's key. A per-element key (`pad5_cutoff`, see
 * knobParamList) has no row of its own — chain_params describes the bare
 * `cutoff` — so it borrows that row, named with the element (`P5 Filter
 * Freq`). */
function metaParamFor(meta, key) {
    if (!meta) return null;
    const exact = meta.find(q => q && q.key === key);
    if (exact) return exact;
    const mm = /^([a-z]+)(\d+)_(.+)$/.exec(String(key));
    if (!mm) return null;
    const base = meta.find(q => q && q.key === mm[3]);
    if (!base) return null;
    return Object.assign({}, base, { key, name: childTag(mm[1], mm[2]) + ' ' + (base.name || base.label || mm[3]) });
}
function macroCellFor(m) {
    const meta = S.knobMeta[kmKey(m)];
    if (!meta) return null;
    const p = metaParamFor(meta, m.key);
    if (!p) return { vanished: true };
    const cell = makeCell(m.key, p);
    if (MACRO_UNTURNABLE[cell.kind]) return cell;      /* shown, never turned */
    const type = cell.options ? 'enum' : (cell.type === 'int' ? 'int' : 'float');
    const travel = KNOB_TRAVEL[type] || KNOB_TRAVEL.float;
    const span = cell.max - cell.min;
    const declared = (isFinite(p.step) && p.step > 0) ? Number(p.step) : 0;
    if (type === 'enum') { cell.step = 1; cell.sens = travel.sens; }   /* the options are the positions */
    else if (type === 'int') {
        /* The engine's perDetentStep and detentsPerStep: a whole unit per
         * detent at least, and a narrow range (a voice count, a pad index)
         * gated like a list so a flick cannot fly past it. */
        cell.step = pageIntStep(cell.min, cell.max, declared);
        cell.sens = pageIntDetents(cell.min, cell.max);
    } else {
        cell.step = span > 0 ? pageFloatStep(cell.min, cell.max) : (declared || 0.01);
        cell.sens = travel.sens;
    }
    return cell;
}

/* A turn, in DETENTS. Accumulated rather than written here: this is the MIDI
 * handler, the value may not be seeded yet, and a sweep must coalesce into one
 * write per tick rather than one per event. Only the tick knows the cell and
 * therefore the sens — converting here would apply sens 1 to every detent that
 * arrived before the metadata landed. A LEVEL macro is the level's own knob. */
function macroTurn(idx, delta) {
    const m = macroTarget(idx);
    if (!m) return;
    S.macTurnMs[idx] = nowMs();
    const mp = macroMapping(idx);
    if (S.shiftHeld && macroLegs(mp).some(l => l.kind === 'midi' && l.target === 'pb')) S.pbShiftTurned = true;
    /* (Alone on the knob: with a second target, or Full travel, the knob's own
     * position drives them all and the tick drains it.) */
    if (m.kind === 'level' && !S.gmac && !macroVDriven(mp)) {
        const li = macroLevelIdx(m);
        const spec = li >= 0 ? levelKnobSpec(li) : null;
        /* A LEVEL macro is the level's own knob — its feel, its step. A range
         * only bounds where it can go (and flips it, if inverted). */
        if (spec) onLevelTurn(li, legSteps(m, delta), legRanged(m) ? legBounds(m, levelMin(spec), spec.max) : null);
        return;
    }
    /* A bank macro: detents accumulate as for a chain param (its drain is in
     * macroTick, with the bank's own write path). */
    const dir = delta > 0 ? 1 : -1;
    /* Direction reversal RESETS the accumulator rather than unwinding it — the
     * canvaskit rule, and the part that makes a knob feel right. */
    if (dir !== S.macLastDir[idx]) { S.knobAccum[idx] = 0; S.macLastDir[idx] = dir; }
    S.knobAccum[idx] += delta;
}

/* Everything about a mapping that the caches depend on. ⭑ Lo/Hi are NOT in
 * here: a cell is the target's metadata and a val is its last known value, and
 * neither changes because the knob's range did. They used to be, which meant a
 * Lo/Hi turn dropped every cached cell and value and re-seeded the whole knob
 * — a chain round trip per leg, per detent, on the SPI callback. Ranges are
 * tracked by macroRangeSync below instead. */
function macroShapeOf(mp) {
    return macroLegs(mp).map(l =>
        (S.gmac ? legT(l) : '') + '|' + l.kind + '|' + (l.comp || '') + '|' + (l.kind === MORPH_KIND ? (l.snaps || []).join('+')
                                               : (l.key || l.target || (l.bank + ':' + l.k)))).join(',');
}
/* The ranges alone. */
function macroRangeSigOf(mp) { return macroLegs(mp).map(l => l.lo + ':' + l.hi).join(','); }
/* Notice a RANGE change, and only that: returns the indices of the legs whose
 * OWN range moved, or null. Never on first sight (a mapping arriving from a
 * project load has nothing to re-apply), and never when the identity changed
 * underneath it, because adding or re-pointing a leg must not yank its target
 * to `v`. Josh ruled on re-ranging (2026-09-10); he ruled nothing about
 * adding, and the design's promise that adding a leg moves nothing stands.
 *
 * ⚠⚠ PER LEG, not per mapping. Re-writing every leg "because they are all
 * idempotent" is not idempotent at all: a leg whose range did not change is
 * sitting wherever something else put it — automation, a direct edit, a preset —
 * and writing it at `lo + v·(hi−lo)` YANKS it to the knob's position. Only the
 * leg you re-ranged has a new meaning, so only it is written. */
function macroRangeSync(i, mp, identityChanged) {
    const sig = macroRangeSigOf(mp);
    const had = S.macRange[i];
    S.macRange[i] = sig;
    if (had == null || identityChanged || had === sig) return null;
    const a = had.split(','), b = sig.split(',');
    if (a.length !== b.length) return null;             /* a leg came or went: identity's job */
    const moved = [];
    for (let j = 0; j < b.length; j++) if (a[j] !== b[j]) moved.push(j);
    return moved.length ? moved : null;
}
/* Drop a knob's cached cells and values if its mapping is not the one they
 * were read for. Returns true when it dropped something. */
function macroShapeSync(i, mp) {
    const sig = macroShapeOf(mp);
    if (S.macShape[i] === sig) return false;
    S.macShape[i] = sig;
    S.macCells[i] = null; S.macVals[i] = null;
    S.macLegCells[i] = null; S.macLegVals[i] = null;
    S.macAnchorVal[i] = null;
    S.knobAccum[i] = 0; S.macLastDir[i] = 0;
    return true;
}

const MACRO_READS_PER_TICK = 2;

const MACRO_HAND_MS = 300;             /* a turned knob owns its value this long */
const MACRO_POLL_EVERY_STOPPED = 8;
/* The [track, bank] pairs the page's bank legs show, each once. */
function macroBankReads(store) {
    const out = [];
    for (const mp of store) for (const leg of macroLegs(mp)) {
        const t = legT(leg);
        if (leg.kind !== 'bank' || !bankMacroMeta(leg, t) || out.some(r => r[0] === t && r[1] === leg.bank)) continue;
        out.push([t, leg.bank]);
    }
    return out;
}
/* Tick only: one read of a leg that is not a chain param, if its value is not
 * in yet - a global leg's level, or All Slices (which nothing else reads while
 * its track's own editor is closed). Returns the reads spent. */
function macroLegSeed(leg) {
    if (leg.kind === AU_KIND) {
        const t = legT(leg), st = SEQ_AUTO_TARGETS[leg.key];
        if (!st || st.bank !== AU_SLICES_BANK || !auMacroMeta(leg, t) || auMacroValue(t, leg.key, false) != null || !legReadDue(leg)) return 0;
        if (legHeard(leg, auMacroValue(t, leg.key, true)) != null) S.dirty = true;
        return 1;
    }
    const c = S.gmac && leg.kind === 'level' ? legLevelCtx(leg) : null;
    if (!c || legLevelVal(c) != null || !legReadDue(leg)) return 0;
    const v = legHeard(leg, legLevelRead(c));
    if (v != null) { S.gLevels.set(levelAddr(c), v); S.dirty = true; }
    return 1;
}
/* Tick only: the migration, the seed (metadata then value, in knob order, two
 * round trips a tick), the turn law's drain, and the re-read. */
function macroTick() {
    if (!macrosActive()) return;
    if (macroMigrateTick()) return;                   /* first visit, or a patch just loaded */
    const store = macroStore();
    /* `macrosRev`: a project load replaces the stores, and its modules, under a
     * page that may be resting open. */
    const seedKey = (S.gmac ? 'gmac' : S.slot + '/' + (S.bus ? S.bus.id : 'slot') + '/' + S.track) + '/' + GS.macrosRev;
    if (S.macSeededFor !== seedKey) {
        if (S.macSeededFor) S.knobMeta = {};
        S.macSeededFor = seedKey;
        S.macSilent = {};
        S.gLevels.clear();
        S.macBankTodo = macroBankReads(store);
        /* A knob with several targets finds its position from them again once a
         * snapshot recall (or a project load) moved them under it: a turn from
         * the old position would throw them all back. (The poll would get there
         * too, up to 0.7 s later and never under a finger.) Kept per page: each
         * has its own knobs, and may be opened long after the recall. Not for a
         * chain preset, which keeps the position, nor with a SnapMorph on the
         * knob: the position is then the morph's own. */
        const page = S.gmac ? 'g' : S.track;
        if (S.macRevSeen[page] !== GS.macrosRev) {
            S.macRevSeen[page] = GS.macrosRev;
            for (const mp of store) if (macroMulti(mp) && macroAnchorIdx(mp) >= 0 && !mp.legs.some(l => l.kind === MORPH_KIND)) mp.v = null;
        }
        for (let i = 0; i < 8; i++) { S.macVals[i] = null; S.macCells[i] = null; S.macLegCells[i] = null; S.macLegVals[i] = null; S.knobAccum[i] = 0; S.macLastDir[i] = 0; S.macRange[i] = null; S.macApplyRange[i] = null; }
    }
    let reads = 0;
    for (let i = 0; i < 8; i++) {
        const idChanged = macroShapeSync(i, store[i]);
        if (idChanged) S.dirty = true;
        const moved = macroRangeSync(i, store[i], idChanged);
        if (moved) S.macApplyRange[i] = S.macApplyRange[i] ? S.macApplyRange[i].concat(moved.filter(j => S.macApplyRange[i].indexOf(j) < 0)) : moved;
    }
    /* Bank targets: the bank's values re-read once per seed (readBankParams
     * is a round trip per bank), then live off davebox's own mirrors. */
    while (S.macBankTodo.length && reads < MACRO_READS_PER_TICK) {
        const [bt, bank] = S.macBankTodo.shift();
        readBankParams(bt, bank);
        reads++; S.dirty = true;
    }
    /* MAPPED knobs seed first: each chain leg needs its component's metadata
     * and its cell, and `v` comes from the first one that answers — after that `v` is the authority and nothing here reads again. */
    for (let i = 0; i < 8 && reads < MACRO_READS_PER_TICK; i++) {
        const mp = store[i];
        if (!macroVDriven(mp)) continue;
        const legs = mp.legs;
        /* macroShapeSync above has already dropped these if the mapping
         * changed, so allocating is all that is left. */
        if (!S.macLegCells[i]) {
            S.macLegCells[i] = new Array(legs.length).fill(null);
            S.macLegVals[i] = new Array(legs.length).fill(null);
        }
        for (let j = 0; j < legs.length && reads < MACRO_READS_PER_TICK; j++) {
            const leg = legs[j];
            if (leg.kind === MORPH_KIND) {
                /* The morph engine seeds itself within this tick's read budget
                 * (snapshot files once, then chain_params + module id per
                 * shared component). Its "value" is the knob position. */
                const r = morphPrepare(S.track, i, leg, MACRO_READS_PER_TICK - reads);
                if (r.reads) { reads += r.reads; S.dirty = true; }
                if (r.ready && S.macLegVals[i][j] == null && mp.v != null) S.macLegVals[i][j] = mp.v;
                continue;
            }
            if (leg.kind !== 'chain') { reads += macroLegSeed(leg); continue; }
            if (!S.knobMeta[kmKey(leg)]) {
                S.knobMeta[kmKey(leg)] = macroMetaRead(leg);
                reads++; S.dirty = true;
            }
            if (!S.macLegCells[i][j]) S.macLegCells[i][j] = legCell(leg);
            /* ⚠ EVERY chain leg's value, not just leg 0's. A leg writes its
             * PREVIOUS value to the automation owner as the rest point, and an
             * unread prev used to go out as `''` — which normValue turns into
             * 0, i.e. the parameter's MINIMUM, silently. A lane would then rest
             * at 0.5 for a 0.5..20 reverb instead of where it actually was. */
            const c = S.macLegCells[i][j];
            if (c && !c.vanished && S.macLegVals[i][j] == null && reads < MACRO_READS_PER_TICK && legReadDue(leg)) {
                S.macLegVals[i][j] = legHeard(leg, parseValue(c, engineGet(legSlot(leg), leg.comp, leg.key)));
                reads++; S.dirty = true;
            }
        }
        /* `v` is seeded from the first ADDRESSABLE leg — leg 0 may be a
         * vanished module or an off-route target, and forcing v to 0 there
         * would move every other leg to the bottom on the next turn. With
         * none addressable, v stays null and the detents wait. A leg whose
         * value is still on its way is waited for; a silent one is passed
         * over. The values are the ones just read: nothing is read twice. */
        if (mp.v == null) {
            /* A SnapMorph leg seeds LAST (it reads as 0 — the first snapshot):
             * a real target's position is the truth when there is one. */
            const order = legs.map((l, j) => j).sort((a, b) => (legs[a].kind === MORPH_KIND) - (legs[b].kind === MORPH_KIND));
            for (const j of order) {
                if (!macroLive(legs[j])) continue;
                const c = S.macLegCells[i][j];
                if (legUnread(legs[j], c, S.macLegVals[i][j])) break;
                const raw = legs[j].kind === 'chain' ? S.macLegVals[i][j] : legReadRaw(legT(legs[j]), legs[j], c);
                const n = legRawToNorm(legT(legs[j]), legs[j], c, raw);
                if (n == null) continue;
                mp.v = legNormToV(legs[j], n);
                S.dirty = true;
                break;
            }
        }
    }
    for (let i = 0; i < 8 && reads < MACRO_READS_PER_TICK; i++) {
        const m = macroLeg0(store[i]);
        if (!m || macroVDriven(store[i])) continue;
        if (m.kind !== 'chain') { reads += macroLegSeed(m); continue; }
        if (!S.knobMeta[kmKey(m)]) {
            S.knobMeta[kmKey(m)] = macroMetaRead(m);
            reads++; S.dirty = true;
        }
        if (!S.macCells[i]) S.macCells[i] = macroCellFor(m);
        const cell = S.macCells[i];
        if (cell && !cell.vanished && S.macVals[i] == null && reads < MACRO_READS_PER_TICK && legReadDue(m)) {
            S.macVals[i] = legHeard(m, parseValue(cell, engineGet(legSlot(m), m.comp, m.key)));
            reads++; S.dirty = true;
        }
    }
    /* ── A RANGE EDIT APPLIES NOW ────────────────────────────────────────
     * Josh, 2026-09-10, REVERSING his own §6.2 ruling of 09-05 ("it takes
     * effect on the NEXT turn"): set a Lo or a Hi and the target moves while
     * you are setting it, which is what upstream does and what makes a range
     * audible instead of theoretical.
     *
     * It runs HERE, in the tick, rather than in the Lo/Hi turn handler,
     * because only here is the mapping known to be SEEDED — `v` read, every
     * chain leg's cell and previous value in. Writing from the handler would
     * send an unseeded prev to the automation owner as `''`, which normValue
     * reads as the parameter's MINIMUM, and the lane would rest at the wrong
     * place. So the handler edits the store and the tick notices (the range
     * signature above) and applies once the reads are in — the detents wait,
     * exactly as a turn's do.
     *
     * ⭑ MULTI: `v` is the authority and does not move; each leg is re-written
     * at `lo + v·(hi − lo)` of its own range. Legs whose range did not change
     * land on the value they already hold and write nothing.
     * ⭑ ONE leg: there is no `v` — the plain path's value IS the knob's
     * position — so applying a range means CLAMPING what is there into the new
     * bounds. Inside the range, nothing moves; outside, it comes in now
     * instead of on the first detent. */
    for (let i = 0; i < 8; i++) {
        if (!S.macApplyRange[i] || !S.macApplyRange[i].length) continue;
        const mp = store[i];
        if (!mp) { S.macApplyRange[i] = null; continue; }
        if (macroVDriven(mp)) {
            if (mp.v == null || macroLegsUnseeded(i, mp)) continue;     /* wait for the seed */
            const legs = mp.legs, cells = S.macLegCells[i] || [];
            const due = S.macApplyRange[i];
            macroGrouped(i, mp, () => { for (const j of due) if (legs[j]) macroLegApply(i, j, legs[j], mp.v, cells[j]); });
            const aj = macroAnchorIdx(mp, S.macLegCells[i]);
            if (aj >= 0 && S.macLegVals[i]) S.macAnchorVal[i] = S.macLegVals[i][aj];
        } else {
            const leg = macroLeg0(mp);
            if (!leg || !macroLive(leg)) { S.macApplyRange[i] = null; continue; }
            const cell = leg.kind === 'chain' ? S.macCells[i] : null;
            if (leg.kind === 'chain' && (!cell || cell.vanished || MACRO_UNTURNABLE[cell.kind])) { S.macApplyRange[i] = null; continue; }
            if (legUnread(leg, cell, S.macVals[i])) continue;           /* wait for the seed */
            const raw = leg.kind === 'chain' ? S.macVals[i] : legReadRaw(legT(leg), leg, cell);
            const n = legRawToNorm(legT(leg), leg, cell, raw);
            if (n != null) {
                const lo = Math.min(leg.lo, leg.hi), hi = Math.max(leg.lo, leg.hi);
                const f = Math.max(lo, Math.min(hi, n));
                if (f !== n) {
                    const got = legWriteNorm(legT(leg), leg, f, cell, raw);
                    if (got != null && leg.kind === 'chain') S.macVals[i] = got;
                }
            }
        }
        S.macApplyRange[i] = null;
        S.dirty = true;
    }
    /* Loaded knobs drain whatever detents arrived — including any from while
     * the reads above were still in flight, which is why they ACCUMULATE. */
    for (let i = 0; i < 8; i++) {
        if (!S.knobAccum[i]) continue;
        const mp = store[i];
        if (macroVDriven(mp)) {
            /* THE MAPPED TURN. The knob's own travel law — the float law, 255
             * positions at 2 detents — applied to `v`, then every leg written
             * through its range. Each leg records its own lane (ruling A). */
            const tr = KNOB_TRAVEL.float;
            let steps = 0;
            while (S.knobAccum[i] >= tr.sens) { steps++; S.knobAccum[i] -= tr.sens; }
            while (S.knobAccum[i] <= -tr.sens) { steps--; S.knobAccum[i] += tr.sens; }
            if (!steps) continue;
            /* Shift = FINE on the knob's own position too: a tenth of a detent. */
            if (S.shiftHeld) steps *= PAGE_KNOB.fine;
            /* ⚠ WAIT until v and every addressable chain leg's previous value
             * are known — the detents ACCUMULATE meanwhile, exactly as the
             * plain path's do while its reads are in flight. Turning early
             * would record a rest point of `''` (see the seed above). */
            if (mp.v == null && macroLegs(mp).every(l => !macroLive(l) || legSilent(l))) continue;   /* nothing here answers */
            if (mp.v == null || macroLegsUnseeded(i, mp)) { S.knobAccum[i] += steps * tr.sens; continue; }
            const nv = Math.max(0, Math.min(1, mp.v + steps / tr.positions));
            if (nv === mp.v) continue;
            mp.v = nv;
            const legs = mp.legs, cells = S.macLegCells[i] || [];
            macroGrouped(i, mp, () => { for (let j = 0; j < legs.length; j++) macroLegApply(i, j, legs[j], nv, cells[j]); });
            /* Remember the anchor's new value so the poll can tell our own
             * write from someone else's. */
            const aj = macroAnchorIdx(mp, S.macLegCells[i]);
            if (aj >= 0 && S.macLegVals[i]) S.macAnchorVal[i] = S.macLegVals[i][aj];
            S.macDirty = true;                          /* `v` is sidecar state */
            S.dirty = true;
            continue;
        }
        const m = macroLeg0(store[i]), cell = S.macCells[i];
        const mt = legT(m);                          /* the leg's track: S.track off the global page */
        if (m && m.kind === 'midi') {
            if (!midiTargetOnRoute(m.target, mt)) { S.knobAccum[i] = 0; continue; }
            /* cc/at: one unit per two detents (a 7-bit sweep in ~254); pb: the
             * 14-bit span at the chain law's 255 positions. */
            const step = m.target === 'pb' ? 64 : 1, sens = 2;
            let steps = 0;
            while (S.knobAccum[i] >= sens) { steps++; S.knobAccum[i] -= sens; }
            while (S.knobAccum[i] <= -sens) { steps--; S.knobAccum[i] += sens; }
            if (!steps) continue;
            if (m.target === 'pb') GS.pbSpring[mt] = null;    /* the hand owns it again */
            const cur = midiVal(mt, m.target);
            const mx = midiTargetMax(m.target);
            let nv = Math.max(0, Math.min(mx, cur + legSteps(m, steps) * step));
            nv = Math.round(legClamp(nv, m, 0, mx));
            if (nv !== cur) { midiSendValue(mt, m.target, nv, cur, true); S.dirty = true; }
            continue;
        }
        if (m && m.kind === AU_KIND) {
            const meta = auMacroMeta(m, mt);
            const cur = meta ? auMacroValue(mt, m.key, false) : null;
            if (cur == null) { S.knobAccum[i] = 0; continue; }
            const tr = legIntTravel(m, meta);
            let steps = 0;
            while (S.knobAccum[i] >= tr.sens) { steps++; S.knobAccum[i] -= tr.sens; }
            while (S.knobAccum[i] <= -tr.sens) { steps--; S.knobAccum[i] += tr.sens; }
            if (!steps) continue;
            let nv = Math.max(meta.min, Math.min(meta.max, cur + legSteps(m, steps) * tr.step));
            nv = Math.round(legClamp(nv, m, meta.min, meta.max));
            if (auMacroWrite(mt, m.key, nv)) S.dirty = true;   /* records as the editor's knob does */
            continue;
        }
        if (m && m.kind === 'bank') {
            const meta = bankMacroMeta(m, mt);
            if (!meta) { S.knobAccum[i] = 0; continue; }
            const tr = legIntTravel(m, meta);
            let steps = 0;
            while (S.knobAccum[i] >= tr.sens) { steps++; S.knobAccum[i] -= tr.sens; }
            while (S.knobAccum[i] <= -tr.sens) { steps--; S.knobAccum[i] += tr.sens; }
            if (!steps) continue;
            const cur = bankMacroValue(m, mt);
            let nv = Math.max(meta.min, Math.min(meta.max, cur + legSteps(m, steps) * tr.step));
            nv = Math.round(legClamp(nv, m, meta.min, meta.max));
            if (nv !== cur) {
                bankMacroWriteFor(mt, m, nv);
                /* A bank param is an automation target too (seq:<t>:<key>):
                 * the owner decides lock / take / plain, as for a chain knob. */
                const ref = macroAutoRef(m);
                if (ref) macAutoEdit(mt, ref.slot, ref.fullKey, String(nv), String(cur));
                S.dirty = true;
            }
            continue;
        }
        if (m && m.kind === 'level') {
            /* A GLOBAL level (a track's own turns at once: macroTurn): the
             * level's step and feel, on the mixer its leg names. */
            const c = legLevelCtx(m), cur = c ? legLevelVal(c) : null;
            if (cur == null) { if (!c || legSilent(m)) S.knobAccum[i] = 0; continue; }
            const nv = levelStep(c.spec, cur, legSteps(m, S.knobAccum[i]),
                                 legRanged(m) ? legBounds(m, levelMin(c.spec), c.spec.max) : null);
            S.knobAccum[i] = 0;
            if (nv !== cur) { legLevelWrite(mt, c, nv, cur); S.dirty = true; }
            continue;
        }
        if (!m || m.kind !== 'chain' || !cell || cell.vanished) continue;
        if (S.macVals[i] == null) { if (legSilent(m)) S.knobAccum[i] = 0; continue; }
        if (MACRO_UNTURNABLE[cell.kind]) { S.knobAccum[i] = 0; continue; }
        /* Shift = FINE (the page law): the gate lifts and the step shrinks. */
        const fine = !!S.shiftHeld;   /* sound mode's own mirror of Shift */
        const sens = fine ? 1 : (cell.sens || 1);
        let steps = 0;
        while (S.knobAccum[i] >= sens) { steps++; S.knobAccum[i] -= sens; }
        while (S.knobAccum[i] <= -sens) { steps--; S.knobAccum[i] += sens; }
        if (!steps) continue;
        const cur = S.macVals[i];
        /* ⭑ A RANGED single leg is this path plus a CLAMP — never the `v`
         * machinery. It keeps the target's own feel (a unit a detent, four
         * an enum step or a narrow int) and simply cannot leave lo..hi; an
         * inverted leg flips the step's sign. §6.5 falls out of the clamp
         * landing on the enum's own grid. A value already outside the range
         * clamps in on the first turn, which is the constraint doing its job. */
        const inc = fine ? fineStepFor(cell) : cell.step;
        const next = legClamp(clampValue(cell, (cur == null ? cell.min : cur) + inc * legSteps(m, steps)), m, cell.min, cell.max, cell);
        if (next === cur) continue;
        S.macVals[i] = next;                             /* optimistic, drawn now */
        const wire = commitString(cell, next), prevWire = commitString(cell, cur);
        queueWrite(m.key, wire, m.comp, legSlot(m));
        /* The ONE owner of what a knob edit means — record, lock, override —
         * is ui_automation; a macro is its target, so it goes there exactly as
         * an editor knob does (held step = a lock, Record = a take). */
        macAutoEdit(mt, legSlot(m), macroFullKey(m), wire, prevWire);
        S.dirty = true;
    }
    S.macReadsThisTick = reads;
}
/* Leg j of knob i to the knob's position `v`, through the leg's own range. */
function macroLegApply(i, j, leg, v, cell) {
    const vals = S.macLegVals[i];
    const got = legWriteNorm(legT(leg), leg, leg.lo + v * (leg.hi - leg.lo), cell, vals ? vals[j] : null, i);
    if (got != null && vals) vals[j] = got;
}
/* One round-robin re-read while the page is up: every tick when the transport
 * runs (automation moves values), every 8th at rest. AFTER the write drain, so
 * a read never overtakes the turn it is reading back; the touched knob and any
 * knob with detents in flight keep their own value — a read-back mid-sweep
 * would stutter the knob backwards under the hand. */
/* Re-read one GLOBAL leg's level; true when it moved. */
function macroLevelPoll(leg) {
    const c = S.gmac && leg.kind === 'level' ? legLevelCtx(leg) : null;
    if (!c || legLevelVal(c) == null) return false;
    const v = legLevelRead(c);
    if (v == null || v === legLevelVal(c)) return false;
    S.gLevels.set(levelAddr(c), v);
    return true;
}
function macroPollTick() {
    if (!macrosActive() || S.view !== VIEW_MACROS) return;
    const store = macroStore();
    if (S.macReadsThisTick || S.pendingWrites.length) return;
    S.macPollTick++;
    if (!GS.playing && (S.macPollTick % MACRO_POLL_EVERY_STOPPED)) return;
    for (let n = 0; n < 8; n++) {
        const i = (S.macPoll + n) % 8;
        /* ⭑ A MULTI knob FOLLOWS ITS ANCHOR (its first addressable leg). Its
         * legs can disagree, so there is no position that is exactly right —
         * but a recorded macro sweep wrote every leg from one `v`, so in the
         * case that actually happens they agree and the anchor IS the answer.
         *
         * ⚠⚠ Re-derive ONLY when the anchor moved to a value we did not write.
         * Doing it every poll would reset `v` to the anchor's own grid, and a
         * slow turn on a coarse anchor (one detent every 300 ms) would then
         * lose its progress between detents and never advance. Our own write
         * is remembered in macAnchorVal, so it reads as "no change". */
        if (macroVDriven(store[i])) {
            const mp = store[i];
            if (i === S.touchedIdx || (GS.clockMs - (S.macTurnMs[i] || 0)) < MACRO_HAND_MS) continue;
            const j = macroAnchorIdx(mp, S.macLegCells[i]);
            if (j < 0 || !S.macLegCells[i]) continue;
            const leg = mp.legs[j], c = S.macLegCells[i][j];
            if (macroLevelPoll(leg)) S.dirty = true;
            const raw = legReadRaw(legT(leg), leg, c);
            /* Empty is UNKNOWN, not a value, and it was this tick's read. */
            if (raw == null && leg.kind !== 'chain') continue;
            S.macPoll = i + 1;
            if (raw == null) break;
            if (raw === S.macAnchorVal[i]) break;              /* our own write, or nothing moved */
            S.macAnchorVal[i] = raw;
            if (S.macLegVals[i]) S.macLegVals[i][j] = raw;
            const nv = legNormToV(leg, legRawToNorm(legT(leg), leg, c, raw));
            if (nv != null && nv !== mp.v) { mp.v = nv; S.dirty = true; }
            break;
        }
        const m = macroLeg0(store[i]), cell = S.macCells[i];
        /* A LEVEL macro re-reads the level's own cache (Josh, 2026-09-03: a
         * bus-pan macro "records and plays back but the widget never moves"
         * — the levels were seeded once and never re-read). */
        if (m && m.kind === 'level') {
            if (i === S.touchedIdx || (GS.clockMs - (S.macTurnMs[i] || 0)) < MACRO_HAND_MS) continue;
            if (S.gmac ? macroLevelPoll(m) : levelPollOne(macroLevelIdx(m))) S.dirty = true;
            S.macPoll = i + 1;
            break;
        }
        if (!m || m.kind !== 'chain' || !cell || cell.vanished || S.macVals[i] == null) continue;
        /* ⚠ Skip a knob under the HAND (touched, or turned within the last
         * moment) — NOT one with a leftover sub-step remainder in its
         * accumulator: that remainder never clears on its own, and skipping
         * on it silenced every knob but the first once turned (Josh,
         * 2026-09-03: "only the 1st macro widget is visualizing"). */
        if (i === S.touchedIdx || (GS.clockMs - (S.macTurnMs[i] || 0)) < MACRO_HAND_MS) continue;
        const v = parseValue(cell, engineGet(legSlot(m), m.comp, m.key));
        if (v != null && v !== S.macVals[i]) { S.macVals[i] = v; S.dirty = true; }   /* empty: keep what is known */
        S.macPoll = i + 1;
        break;
    }
}

/* Knob k's automation on the current non-editor page - a level on SOUND +
 * CONFIG, a macro (any of its legs) on MACROS - for the ring paint under
 * Mute / Delete: 'auto', 'auto-off' or ''. */
function pageKnobAuto(k) {
    if (macrosActive()) return macroAutoMark(k, macroMapping(k));
    const li = midiMixActive() ? -1 : levelIdxForKnob(k);
    const tg = midiMixActive() ? ((MIDI_MIX_SPECS[k] && MIDI_MIX_SPECS[k].target) || null)
             : (li >= 0 && levelPageSpec(li)) ? S.slot + ':' + levelFullKey(li) : null;
    const st = tg ? automationStateFor(S.track, effectiveClip(S.track), tg) : null;
    return st ? (st.active ? 'auto' : 'auto-off') : '';
}

const upper = (x) => String(x == null ? '' : x).toUpperCase();
/* The page's eight cells. `live` = sound mode is open on this track and its
 * caches are the values; otherwise (the rest peek) the layout with `--`. An
 * unassigned or vanished macro reads UNASSIGNED in the touched header and `--`
 * in the cell — a labelled cell, never a blank knob (spec §2). */
function macroCells(track, live) {
    /* t is -1 on the GLOBAL page: each leg answers for its own track. */
    const t = track;
    const store = macroStore(t);
    const cells = [];
    cells.focusIdx = -1;
    const focus = (live && t === GS.activeTrack) ? autoLaneFocus() : null;
    for (let i = 0; i < 8; i++) {
        const mp = store[i];
        const m = macroLeg0(mp);
        const k = 'K' + (i + 1);
        const unassigned = (label) => ({ kind: 'valsq', label: label || k, name: k + ' UNASSIGNED', text: '--' });
        if (!m) { cells.push(unassigned()); continue; }
        /* The leg's own track on the global page (t is -1 there). */
        const lt = S.gmac ? legT(m) : t;
        /* A MAPPED knob has no single parameter to BE, so it draws as a plain
         * arc of its own position under its own label (design §3.1) — and the
         * automation dot is ON if ANY leg is automated, because ruling A puts
         * the lanes on the legs. */
        if (macroMulti(mp)) {
            if (!macroMappingLive(mp)) { cells.push(unassigned()); continue; }
            const v = live ? mp.v : null;
            const cellM = { kind: 'arc', label: upper(macroMultiLabel(t, i)), name: upper(macroMultiName(mp)),
                            text: v == null ? '--' : Math.round(v * 100) + '%', norm: v == null ? 0 : v };
            if (live) {
                /* A leg is the lane: marked and highlighted — a mapped knob
                 * has no one value to show for it. */
                if (focus && mp.legs.some(l => macroLive(l) && macroAutoTarget(l, t, i) === focus.target)) {
                    cellM.lock = true;
                    if (focus.step >= 0) cells.focusIdx = i;
                }
                const mark = macroAutoMark(i, mp);
                if (mark) cellM.auto = mark;
            }
            /* The global page's header names where the FIRST leg lives. */
            if (S.gmac) cellM.name = gmacScope(m) + ' ' + cellM.name;
            cells.push(cellM);
            continue;
        }
        let cell;
        if (S.gmac && !macroLive(m)) { cells.push(unassigned()); continue; }
        if (m.kind === MORPH_KIND) {
            /* A SNAPMORPH knob: like a mapped knob, an arc of its own position
             * — its "value" is where it sits between the snapshots. */
            if (live && !macroLive(m)) { cells.push(unassigned()); continue; }
            /* Its lane is the knob's own position (0..1): a held step shows
             * where the lane puts it there. */
            const hv = (live && t === GS.activeTrack) ? autoHeldValue(macroAutoTarget(m, t, i)) : null;
            const v = live ? (hv ? hv.norm / 16383 : mp.v) : null;
            cell = { kind: 'arc', label: 'MORPH', name: upper(MORPH_LABEL + ' ' + morphSnapsLabel(m)),
                     text: v == null ? '--' : Math.round(v * 100) + '%', norm: v == null ? 0 : v };
        } else if (m.kind === 'level') {
            const li = macroLevelIdx(m);
            const lc = live ? legLevelCtx(m) : null;
            const spec = live ? (lc && lc.spec) : (li >= 0 ? LEVEL_KNOB_SPECS[li] : null);
            if (!spec) { cells.push(unassigned()); continue; }
            const hv = (live && t === GS.activeTrack) ? autoHeldValue(macroAutoTarget(m, t, i)) : null;
            const hf = hv ? parseFloat(hv.wire) : NaN;
            const v = live ? (isFinite(hf) ? hf : S.gmac ? legLevelVal(lc) : S.levelVals[li]) : null;
            if (spec.strip) {
                cell = stripCell(spec, v == null ? spec.def : v, NaN);
                if (v == null) cell.text = '--';
            } else {
                cell = { label: spec.label, name: spec.name, text: v == null ? '--' : spec.fmt(v) };
                if (spec.widget === 'arcbip') { cell.kind = 'arcbip'; cell.signed = v == null ? 0 : Math.max(-1, Math.min(1, (v - 0.5) * 2)); }
                else { cell.kind = spec.widget; cell.norm = v == null ? 0 : Math.max(0, Math.min(1, v / spec.max)); }
            }
        } else if (m.kind === 'bank') {
            const meta = bankMacroMeta(m, lt);
            if (!meta) { cells.push(unassigned()); continue; }
            const tg = (live && t === GS.activeTrack) ? macroAutoTarget(m, t, i) : null;
            const hv = tg ? autoHeldValue(tg) : null;
            cell = bankMacroCell(m, meta, hv ? (Number(hv.wire) | 0) : bankMacroValue(m, lt));
        } else if (m.kind === AU_KIND) {
            const meta = auMacroMeta(m, lt);
            if (!meta) { cells.push(unassigned()); continue; }
            const hv = (live && t === GS.activeTrack) ? autoHeldValue(macroAutoTarget(m, t, i)) : null;
            const v = hv ? (Number(hv.wire) | 0) : auMacroValue(lt, m.key, false);
            /* no sample yet (or ALL SLICES on a Loop clip): nothing to drive */
            cell = v == null ? Object.assign(bankMacroCell(m, meta, meta.min), { text: '--' }) : bankMacroCell(m, meta, v);
        } else if (m.kind === 'midi') {
            if (!midiTargetOnRoute(m.target, lt)) { cells.push(unassigned()); continue; }
            const hv = (live && t === GS.activeTrack) ? autoHeldValue(m.target) : null;
            const fv = hv ? parseInt(hv.wire, 10) : NaN;
            cell = midiCellFor(m.target, isFinite(fv) ? fv : midiVal(lt, m.target));
        } else {
            /* ⚠⚠ TWO CACHES, ONE DISPLAY. `macCells/macVals` are the PLAIN
             * path's; `macLegCells/macLegVals` are the v-driven path's, filled
             * per leg. Travel: Full made a ONE-leg knob v-driven, so its seed
             * moved to the leg cache — and this read, which only knew the plain
             * one, found nothing and drew the "--" placeholder. On the device
             * that is the knob VANISHING from the page while still working
             * perfectly, which is exactly what Josh saw within minutes of
             * getting the build (2026-09-10). The knob's identity does not
             * change with its travel, so the display takes whichever cache
             * holds it. */
            const ec = live ? (S.macCells[i] || (S.macLegCells[i] && S.macLegCells[i][0]) || null) : null;
            if (ec && ec.vanished) { cells.push(unassigned()); continue; }
            const v = live ? (S.macVals[i] != null ? S.macVals[i]
                              : (S.macLegVals[i] ? S.macLegVals[i][0] : null)) : null;
            if (!ec || v == null) {
                cell = { kind: 'valsq', label: ec ? upper(ec.short) : k,
                         name: ec ? upper(ec.label) : k, text: '--' };
            } else {
                cell = toRenderCell(ec, v);
                /* ⭐ THE DIAL SHOWS THE KNOB, NOT THE PARAMETER (Josh,
                 * 2026-09-10: "the knob on oled should always [match the]
                 * direction of turns to match the physical knob — e.g. when
                 * the range is inverted, the knob shouldn't turn in reverse on
                 * the oled, b/c the physical knob doesn't actually turn in
                 * reverse").
                 *
                 * A ranged one-leg macro drives its target through a WINDOW of
                 * that target's range, and toRenderCell knows only the target —
                 * so it drew the PARAMETER's position, which on an inverted leg
                 * (lo > hi) falls as your hand rises. `legNormToV` is already
                 * the inverse map the seed uses, and it inverts for lo > hi,
                 * so the dial now rises with the hand in both directions and a
                 * small window uses the whole dial instead of a sliver of it.
                 * ⭑ The TEXT is untouched: the number is the parameter's, and
                 * it is the parameter you are setting.
                 * ⚠ This is the DISPLAY half only. How far a detent travels —
                 * the other half of Josh's note ("full physical range against a
                 * limited resolution") — is the TURN LAW, and that is the
                 * slow-knob trap the one-leg law was written against
                 * ([[schwung-canvaskit-continuous-cell-default-is-the-slow-law]]).
                 * It is not changed here; it needs his ruling. */
                /* ⭐ A FULL-TRAVEL leg is driven by `v`, and `v` IS the knob's
                 * position — so the dial is `v` directly, whatever the range.
                 * (The knob keeps its parameter's NAME and value: travel
                 * changes the feel, not the identity. See macroVDriven.) */
                if (cell && legFullTravel(m) && mp && mp.v != null) {
                    if (cell.norm != null) cell.norm = mp.v;
                    if (cell.signed != null) cell.signed = Math.max(-1, Math.min(1, (mp.v - 0.5) * 2));
                }
                else if (cell && legRanged(m) && ec.max > ec.min) {
                    const _pn = (v - ec.min) / (ec.max - ec.min);
                    const _kv = legNormToV(m, _pn);
                    if (_kv != null) {
                        if (cell.norm != null) cell.norm = _kv;
                        if (cell.signed != null) cell.signed = Math.max(-1, Math.min(1, (_kv - 0.5) * 2));
                        if (cell.modNorm != null && cell.modulated) {
                            const _mv = legNormToV(m, cell.modNorm);
                            if (_mv != null) cell.modNorm = _mv;
                        }
                    }
                }
            }
        }
        /* ⭑ THE GLOBAL HEADER ALWAYS NAMES THE TRACK OR BUS (2026-11-22),
         * abbreviated so the tail truncation only ever eats the param name:
         * `T3 CUTOFF`, `T3 FX1 MIX`, `MST FX1 MIX`, `SNA RETURN`. */
        if (S.gmac && cell) cell.name = gmacScope(m) + ' ' + (cell.name || '');
        if (live && macroLive(m)) {
            const mark = macroAutoMark(i, mp);
            if (mark) cell.auto = mark;
            if (focus && macroAutoTarget(m, t, i) === focus.target) { cell.lock = true; if (focus.step >= 0) cells.focusIdx = i; }
        }
        cells.push(cell);
    }
    /* Every macro answers touch + click — its own editor (Josh, 2026-10-04:
     * "macro editor, each knob gets touch+jog to enter that knobs editor"), so
     * every cell wears the corner brackets, as the triggers do. */
    for (const c of cells) if (c) c.opens = true;
    return cells;
}
function macroCardHints() {
    /* A touched macro's click opens ITS editor — EDIT when it has a choice
     * made, ASSIGN when empty (soundMacroKnobClick's door rule). Untouched,
     * a click opens the bank map — or, with a step held, the jog reveals its
     * page (§2). */
    const _tk = S.touchedIdx >= 0 ? S.touchedIdx : GS.knobTouched;
    if (_tk >= 0 && _tk < NUM_KNOBS)
        return [['CLK', macroLegs(macroMapping(_tk)).length ? 'EDIT' : 'ASSIGN'], ['BACK', 'OUT']];
    return withBack(cardJogHints(_tk >= 0));
}
function renderMacros() {
    clear_screen();
    kitUseLayout('bank');
    const mc = macroCells(S.track, true);
    drawKitBankPage(mc, {
        headerText: S.gmac ? 'GLOBAL MACROS' : 'MACROS', headerGlyph: 'perf', headerRight: bankHeaderRight(false),
        touchedIdx: S.touchedIdx, focusIdx: mc.focusIdx,
        footer: macroCardHints(),
    });
}
/* The rest peek of a track remembered on MACROS (ui_render's card gate, sound
 * mode closed): the page from the store, no reads. */
/* The rings for the two kit-page banks sound mode owns: the same cells the
 * page draws (see ui_knob_leds registerRingCells). Only while the mode is
 * open on this track — including RESTING, which is the whole point: the
 * knobs work on the overview, so the rings say where they sit. */
registerRingCells(BANK_MACROS, () => (S.active && !soundIsGlobal() && S.track === GS.activeTrack && S.track >= 0) ? macroCells(S.track, true) : null);
registerRingCells(BANK_SOUND, () => (S.active && !soundIsGlobal() && S.track === GS.activeTrack && S.track >= 0 && S.view !== VIEW_EDIT)
    ? (midiTrack() ? midiMixCells() : levelCells()) : null);

/* The GLOBAL page's rings (Session View's ring painter, ui_leds): the cells
 * the page draws, while it is open. registerRingCells is keyed by a TRACK bank
 * and never reaches Session, hence its own export. */
export function globalMacroRingCells() {
    return (S.active && S.gmac && S.view !== VIEW_EDIT) ? macroCells(-1, true) : null;
}
registerSessionRingCells(globalMacroRingCells);

export function renderMacrosPeek(track) {
    clear_screen();
    kitUseLayout('bank');
    const live = S.active && S.track === track;
    drawKitBankPage(macroCells(track, live), {
        headerText: 'MACROS', headerGlyph: 'perf', headerRight: bankHeaderRight(false),
        touchedIdx: live ? S.touchedIdx : -1,
        footer: macroCardHints(),
    });
}

/* ---- LFO editor (P7 absorb) ---------------------------------------------
 * lfoN:* slot params, the host editor's exact item list and display rules.
 * Values cached in S.lfoVals at open (11 reads, one-time) and updated
 * optimistically on edit; writes ride the slot-write queue. The one new
 * visual: a live waveform strip (shapeSample) under the list. */

const LFO_KEYS = ['enabled', 'shape', 'polarity', 'sync', 'rate_div', 'rate_hz',
    'depth', 'phase_offset', 'retrigger', 'target', 'target_param'];

/* ⭐ TWO BACKING STORES, ONE EDITOR (Block 5, Josh: "add lfos to move tracks
 * b/c they can target the move bus's effects").
 *
 * A chain slot's LFOs are chain params — `lfo1:rate_hz`. A MOVE bus's are the
 * host's per-bus rack LFOs — `move_fx:<N>:lfo1:rate_hz`. Same field vocabulary,
 * same editor, different address; everything below composes the key through
 * here so neither path can be half-converted.
 *
 * ⚠ A Move bus's LFO cannot live in the chain: a chain LFO writes through
 * chain_mod_set_param_string, which resolves only synth/fx<N>/midi_fx<N> inside
 * its own chain instance and has no reach into host-layer Move-bus state. The
 * host grew per-bus LFOs for exactly this. */
function lfoOnBus()  { return !!(S.bus && S.bus.kind === 'move'); }
function lfoKey(key) {
    const k = 'lfo' + (S.lfoNum + 1) + ':' + key;
    return lfoOnBus() ? S.bus.prefix + k : k;
}
/* A target is STORED bare — `fx1`, never `move_fx:2:fx1` — because the LFO
 * already belongs to its bus and the host parses the bare form (it is the same
 * shape a chain LFO stores). Reading that component's metadata, though, needs
 * the full address. Keep the two apart: conflating them reads the CHAIN's fx1
 * while displaying the BUS's, which looks like a working screen. */
function lfoCompAddr(compKey) {
    return (lfoOnBus() && /^fx\d+$/.test(compKey)) ? S.bus.prefix + compKey : compKey;
}

function openLfoEditor(lfoNum) {
    S.lfoNum = lfoNum;
    S.lfoVals = {};
    for (const k of LFO_KEYS) S.lfoVals[k] = engineGetChainParam(S.slot, lfoKey(k)) || '';
    S.lfoIdx = 0;
    S.lfoEditing = false;
    S.view = VIEW_LFO;
}

function lfoItems() {
    const sync = S.lfoVals.sync === '1';
    const items = [
        { key: 'target', label: 'Target', type: 'action' },
        { key: 'enabled', label: 'Enabled', type: 'enum', options: ['Off', 'On'] },
        { key: 'shape', label: 'Shape', type: 'enum', options: LFO_SHAPES },
        { key: 'polarity', label: 'Mode', type: 'enum', options: ['Unipolar', 'Bipolar'] },
        { key: 'sync', label: 'Sync', type: 'enum', options: ['Free', 'Sync'] },
    ];
    if (sync) items.push({ key: 'rate_div', label: 'Rate', type: 'enum', options: LFO_DIVISIONS });
    else items.push({ key: 'rate_hz', label: 'Rate', type: 'float', min: 0.1, max: 20.0, step: 0.1 });
    items.push({ key: 'depth', label: 'Depth', type: 'float', min: -1, max: 1, step: 0.01 });
    items.push({ key: 'phase_offset', label: 'Phase', type: 'float', min: 0, max: 1, step: 0.0417 });
    items.push({ key: 'retrigger', label: 'Retrigger', type: 'enum', options: ['Off', 'On'] });
    return items;
}

function lfoDisplayValue(item) {
    const raw = S.lfoVals[item.key];
    if (raw === null || raw === undefined || raw === '') {
        if (item.key === 'target') return 'None';
        return '';
    }
    switch (item.key) {
        case 'enabled':   return raw === '1' ? 'On' : 'Off';
        case 'shape': {
            const i = parseInt(raw);
            return (i >= 0 && i < LFO_SHAPES.length) ? LFO_SHAPES[i] : raw;
        }
        case 'polarity':  return raw === '1' ? 'Bipolar' : 'Unipolar';
        case 'sync':      return raw === '1' ? 'Sync' : 'Free';
        case 'rate_div': {
            const i = parseInt(raw);
            return (i >= 0 && i < LFO_DIVISIONS.length) ? LFO_DIVISIONS[i] : raw;
        }
        case 'rate_hz':   return parseFloat(raw).toFixed(1) + ' Hz';
        case 'depth':     return Math.round(parseFloat(raw) * 100) + '%';
        case 'phase_offset': return Math.round(parseFloat(raw) * 360) + 'deg';
        case 'retrigger': return raw === '1' ? 'On' : 'Off';
        case 'target': {
            const t = S.lfoVals.target, p = S.lfoVals.target_param;
            return (t && p) ? compParamLabel(t, p) : 'None';
        }
        default: return raw;
    }
}

/* An LFO enum's value IS its index, stored as a string — so the picker's
 * selection and the row's value are the same number, and these two helpers are
 * the only place that has to know it. */
function lfoRawIndex(item) {
    const v = parseInt(S.lfoVals[item.key] || '0');
    return (v >= 0 && v < item.options.length) ? v : 0;
}
function lfoSetIndex(item, i) {
    const v = Math.max(0, Math.min(item.options.length - 1, i | 0));
    if (String(v) === S.lfoVals[item.key]) return;
    S.lfoVals[item.key] = String(v);
    queueChainWrite(lfoKey(item.key), String(v));
}

function lfoAdjust(item, delta) {
    if (item.type === 'enum') {
        let v = parseInt(S.lfoVals[item.key] || '0') + delta;
        if (v < 0) v = 0;
        if (v >= item.options.length) v = item.options.length - 1;
        if (String(v) === S.lfoVals[item.key]) return;
        S.lfoVals[item.key] = String(v);
        queueChainWrite(lfoKey(item.key), String(v));
    } else if (item.type === 'float') {
        let v = parseFloat(S.lfoVals[item.key] || '0') + item.step * delta;
        if (v < item.min) v = item.min;
        if (v > item.max) v = item.max;
        const s = v.toFixed(4);
        if (s === S.lfoVals[item.key]) return;
        S.lfoVals[item.key] = s;
        queueChainWrite(lfoKey(item.key), s);
    }
}

/* Target picker: components (ported from the host's makeSlotLfoCtx). Probed
 * the davebox way — engineLoadedModule, not the host's *_module key shape. */
function lfoCompList() {
    const comps = [];
    /* Same shape as knobTargetList: the row names the MODULE, and the slot comes
     * back as a `qual` only where a name repeats. Two MIDI FX slots exist here,
     * so this list can collide in two families rather than one. */
    const probe = (key, label) => {
        const addr = lfoCompAddr(key);
        const m = engineLoadedModule(S.slot, addr);
        if (m) comps.push({ key, name: String(engineGet(S.slot, addr, 'name') || m),
                            slot: label });
    };
    if (lfoOnBus()) {
        /* A Move bus's components are its insert FX and nothing else — Move owns
         * the voice, so there is no synth row to offer and no MIDI FX. Same
         * enumeration the MACROS target list already does for a bus (:3616).
         * ⚠ BUS_BLOCKS, never a literal 4: this fork runs MOVE_FX_BLOCKS=4 where
         * upstream has 2, and the count must come from one place. */
        for (const n of BUS_BLOCKS) probe('fx' + n, 'FX ' + n);
    } else {
    probe('synth', 'Synth');
    for (let i = 1; i <= 4; i++) probe('fx' + i, 'FX ' + i);
    for (let i = 1; i <= 2; i++) probe('midi_fx' + i, 'MIDI FX ' + i);
    }
    qualifyDuplicates(comps);
    for (const c of comps) c.label = c.name;
    comps.push({ key: 'lfo' + (S.lfoNum === 0 ? 2 : 1), label: 'LFO ' + (S.lfoNum === 0 ? 2 : 1) });
    comps.push({ key: '__clear__', label: '[Clear Target]' });
    return comps;
}

function openLfoTargets() {
    S.lfoComps = lfoCompList();
    S.lfoCompIdx = 0;
    S.view = VIEW_LFO_TARGET;
}

function lfoParamList(compKey) {
    if (compKey === 'lfo1' || compKey === 'lfo2') return LFO_TARGET_PARAMS.slice();
    const out = [];
    const cp = engineGet(S.slot, lfoCompAddr(compKey), 'chain_params');
    if (cp) {
        try {
            for (const p of (JSON.parse(cp) || [])) {
                if (p && p.key && (p.type === 'float' || p.type === 'int' || p.type === 'enum')) {
                    out.push({ key: p.key, label: p.name || p.label || p.key });
                }
            }
        } catch (e) { /* empty list renders NO PARAMS */ }
    }
    return out;
}

function openLfoParams(compKey) {
    S.lfoParams = lfoParamList(compKey);
    S.lfoParamIdx = 0;
    S.view = VIEW_LFO_PARAM;
}

function commitLfoTarget(compKey, paramKey) {
    S.lfoVals.target = compKey || '';
    S.lfoVals.target_param = paramKey || '';
    queueChainWrite(lfoKey('target'), S.lfoVals.target);
    queueChainWrite(lfoKey('target_param'), S.lfoVals.target_param);
    S.view = VIEW_LFO;
}

function renderLfo() {
    /* ⭑ Floats now (Josh, 2026-08-28). It was the spec's not-a-list exception
     * because of the waveform strip — but the strip does not need the full
     * width to say what shape is running, so it moves INSIDE the box and the
     * screen stops being an exception. It shows ONE cycle rather than two: half
     * the width, and a single cycle is what identifies a shape anyway.
     *
     * ⚠ Rows drop from 4 to 3 to make room. The strip is the reason to be on
     * this screen at all — it is the only thing here that shows the LFO doing
     * something — so it keeps its place and the list gives way. */
    /* ⚠ ASPECT RATIO, not width. The strip was one cycle across the box's whole
     * width — 101px of span against 7px of height, **14:1**, which reads as a
     * stretched smear rather than a shape (Josh: "far too stretched"). The
     * full-screen original was two cycles across 125px at 13px tall = 4.8:1.
     * THREE cycles inside the box is 34px each at 7px = 4.8:1 — the original
     * proportions exactly, and it costs no height, so the list keeps its rows.
     * More cycles is the free lever here; more height is not. */
    const WAVE_H = 11, WAVE_CYCLES = 3;
    const rows = lfoItems().map((item, idx) =>
        ({ label: item.label, hdr: true, value: lfoDisplayValue(item),
           editing: idx === S.lfoIdx && S.lfoEditing }));
    renderInChain(rows, S.lfoIdx, undefined, { visible: 3, footer: WAVE_H });

    /* The strip, inside the box's foot. Geometry comes from the stack so the
     * two cannot drift: drawKitStackedList reports where its box is. */
    const box = kitStackBox(Math.max(1, soundStackDepth()));
    const shape = LFO_SHAPE_IDS[parseInt(S.lfoVals.shape) | 0] || 'sine';
    const bipolar = S.lfoVals.polarity === '1';
    const phase = parseFloat(S.lfoVals.phase_offset) || 0;
    const botY = box.y + box.h - 3, topY = botY - (WAVE_H - 4);
    const x0 = box.x + 3, spanW = box.w - 7;
    const baseY = bipolar ? Math.round((topY + botY) / 2) : botY;
    const amp = bipolar ? (botY - topY) / 2 : (botY - topY);
    for (let x = x0; x <= x0 + spanW; x += 2) set_pixel(x, baseY, 1);
    const yAt = (i) => {
        const v = shapeSample(shape, (i / spanW) * WAVE_CYCLES + phase);
        return bipolar ? Math.round(baseY - v * amp)
                       : Math.round(botY - ((v + 1) / 2) * amp);
    };
    let px = x0, py = yAt(0);
    for (let i = 1; i <= spanW; i++) {
        const y = yAt(i);
        plotLine(px, py, x0 + i, y, 1);
        px = x0 + i; py = y;
    }
    kitHudTap('Lfo', { shape, bipolar, phase, retrigger: S.lfoVals.retrigger === '1', cycles: WAVE_CYCLES });
    if (S.lfoVals.retrigger === '1') {
        fill_rect(x0, Math.max(topY, Math.min(botY - 2, yAt(0) - 1)), 3, 3, 1);
    }
}

function renderLfoTarget() {
    /* Every row here opens the param picker — the modules and the other LFO
     * alike — so all of them are doors and take the chevron (§5.0).
     * `[Clear Target]` is terminal: it commits and leaves. */
    renderInChain(S.lfoComps.map(c => ({ label: c.label, qual: c.qual,
                                         chevron: c.key !== '__clear__' })),
                  S.lfoCompIdx);
}

function renderLfoParam() {
    /* Mirrors the knob pair exactly: TARGET keeps the full screen (its rows open
     * per-module submenus), PARAM floats over it. */
    renderInChain(S.lfoParams.map(p => p.label), S.lfoParamIdx, 'NO PARAMS');
}

function menuEnter() {
    if (S.confirmItem) {
        const row = S.confirmItem;
        S.confirmItem = null;
        if (S.confirmIdx === 1) commitItem(row);
        S.dirty = true;
        return;
    }
    const row = S.menuRowsCache[S.menuIdx];
    if (!row) return;
    /* Choosing a repeated element stays on the SAME level and only qualifies
     * its keys, so it pushes the breadcrumb like any other descent — Back then
     * pops back to the selector with no special case, because every stack entry
     * carries the child index it was pushed with. */
    /* Picking a mode is BOTH navigation and an engine write — minijv's `mode`
     * switches the JV-880 between single-patch and 8-part multitimbral, so
     * walking into the performance tree without setting it would show you
     * controls the engine isn't running. The index is the DECLARED position,
     * which is what the module's param takes. */
    if (row.kind === 'mode') {
        if (S.modeParam) queueWrite(S.modeParam, String(row.index));
        S.menuStack.push({ levelKey: S.menuKey, cursor: S.menuIdx, child: S.menuChild });
        S.menuKey = row.level;
        S.menuChild = -1;
        S.menuIdx = 0;
        S.menuEditing = false;
        S.pendingAction = { t: 'menuload' };
        return;
    }
    if (row.kind === 'child') {
        S.menuStack.push({ levelKey: S.menuKey, cursor: S.menuIdx, child: S.menuChild });
        S.menuChild = row.childIndex;
        S.menuIdx = 0;
        S.menuEditing = false;
        S.pendingAction = { t: 'menuload' };
        return;
    }
    if (row.kind === 'level') {
        S.menuStack.push({ levelKey: S.menuKey, cursor: S.menuIdx, child: S.menuChild });
        S.menuKey = row.level;
        S.menuChild = -1;
        S.menuIdx = 0;
        S.menuEditing = false;
        /* Queued, not called: this runs in the MIDI handler and the refresh
         * reads the engine — a dynamic level reads TWICE (list + selection).
         * soundTick drains it after the pending writes, so a level entered
         * right after an edit reads back the value that edit already landed. */
        S.pendingAction = { t: 'menuload' };
        return;
    }
    /* Selecting a dynamic item IS the errand: write the module's select_param,
     * then go where it says (obxd sends you back to root, where the newly
     * chosen bank's presets now live). Unwind to that level if it's already
     * behind us rather than pushing a second copy onto the stack. */
    if (row.kind === 'item') {
        /* A committing list asks first. One click is not enough to overwrite
         * something you cannot get back. */
        if (row.commits) { S.confirmItem = row; S.confirmIdx = 0; S.dirty = true; return; }
        commitItem(row);
        return;
    }
    menuEnterRow(row);
}

function commitItem(row) {
    if (row.selectKey) queueWrite(row.selectKey, String(row.index));
        /* Choosing from a dynamic list usually REPLACES the preset set behind it
         * — that is what obxd's and dexed's banks are for. The baked-name cache
         * is keyed by module|comp|count, none of which a bank switch changes,
         * so without this you keep browsing the previous bank's names against
         * the new bank's sounds. Drop it and let the next open rescan. */
        dropBakedNames();
        const target = row.navigateTo;
        if (target && S.levels && S.levels[target]) {
            const at = S.menuStack.findIndex(e => e.levelKey === target);
            if (at >= 0) {
                const entry = S.menuStack[at];
                S.menuStack.length = at;
                S.menuIdx = entry.cursor;
                /* Unwinding lands on the level as it was ENTERED, so restore
                 * the element that was chosen there rather than resetting. */
                S.menuChild = (entry.child != null) ? entry.child : -1;
            } else {
                S.menuStack.push({ levelKey: S.menuKey, cursor: S.menuIdx, child: S.menuChild });
                S.menuIdx = 0;
                S.menuChild = -1;
            }
            S.menuKey = target;
        }
    S.menuEditing = false;
    S.pendingAction = { t: 'menuload' };
}

function menuEnterRow(row) {
    const c = row.cell;
    /* Each param type opens the editor it needs. The shared components do the
     * work — the browser and the keyboard are the host's, not reimplementations
     * — so supporting a type is wiring, not writing an editor. */
    if (c && c.kind === 'file') { S.pendingAction = { t: 'file', idx: S.menuIdx }; return; }
    if (c && c.kind === 'text') { S.pendingAction = { t: 'textedit', idx: S.menuIdx }; return; }
    if (c && c.kind === 'opaque') { S.presetMsg = 'EDIT IN ' + String(c.type).toUpperCase(); return; }
    /* Click toggles edit on the highlighted param: jog then changes the
     * value instead of moving the cursor. One knob, two jobs, switched
     * explicitly — the alternative is editing whatever you scroll past. */
    S.menuEditing = !S.menuEditing;
}

function startTextEdit(idx) {
    const row = S.menuRowsCache[idx];
    if (!row) return;
    openTextEntry({
        title: String(row.label || '').toUpperCase(),
        initialText: String(row.raw || ''),
        onConfirm: (txt) => {
            queueWrite(row.pkey || row.key, String(txt));
            row.raw = String(txt);
            row.val = String(txt);
            S.dirty = true;
        },
        onCancel: () => { S.dirty = true; },
    });
}

function fileActivate() {
    const res = activateFilepathBrowserItem(S.fileState);
    if (res.action === 'open') {
        refreshFilepathBrowser(S.fileState, FS_ADAPTER);
        syncFilepathPreviewToSelection(S.fileState, FILE_BROWSER_PARAM_IO);
        return;
    }
    if (res.action === 'select') {
        commitFilepathSelection(S.fileState, res.value);
        queueWrite(S.fileKey, res.value);
        const row = S.menuRowsCache.find(r => (r.pkey || r.key) === S.fileKey);
        if (row) { row.raw = res.value; row.val = res.value; }
        /* ⭑ A PICK GOES BACK WHERE THE PICK WAS ASKED FOR. From the wave
         * editor that is the waveform — which redraws on the new sample by
         * itself, because refreshSourcePath is watching the value we just
         * queued. VIEW_MENU is davebox's own answer and is still right for
         * davebox's own browse. */
        /* ⭐ Back where the pick was ASKED FOR: the waveform if the wave editor
         * sent us, the GRID if a grid cell did, and davebox's own menu only when
         * davebox's own menu opened it. */
        S.view = (wavErrand && wavEditActive()) ? VIEW_WAV
               : (ppFileErrand ? VIEW_EDIT : VIEW_MENU);
        if (ppFileErrand) { ppSuppressOnce = false; ppDivedOut = false; }
        ppFileErrand = false;
        wavErrand = false;
        S.presetMsg = '';
    }
}

/* Back pops one level; at the root it returns to the picker it came from. */
function menuBack() {
    if (S.menuEditing) { S.menuEditing = false; return true; }
    const prev = S.menuStack.pop();
    if (!prev) return false;
    S.menuKey = prev.levelKey;
    S.menuIdx = prev.cursor;
    S.menuChild = (prev.child != null) ? prev.child : -1;
    S.pendingAction = { t: 'menuload' };   /* engine reads belong in tick */
    return true;
}

function menuStep(delta) {
    if (S.confirmItem) { S.confirmIdx = S.confirmIdx ? 0 : 1; return; }
    const row = S.menuRowsCache[S.menuIdx];
    if (!S.menuEditing || !row || row.kind !== 'param' || !row.cell) {
        S.menuIdx = listMove(S.menuRowsCache.length, S.menuIdx, delta);
        S.menuEditing = false;
        return;
    }
    const next = stepValue(row.cell, row.val, delta > 0 ? 1 : -1);
    if (next === row.val) return;
    row.val = next;                       /* optimistic, drawn now */
    queueWrite(row.pkey || row.key, commitString(row.cell, next));
}

/* ---- baked bank ----
 * A baked bank publishes a COUNT and the name of the CURRENT preset only —
 * there is no bulk name list (obxd's items_param is its FXB bank files, not
 * preset names). So a browsable list has to be built by selecting each index
 * in turn and reading the name back. That is done ONCE per module+comp, cached,
 * budgeted across ticks, and the original index is restored at the end.
 *
 * The unavoidable cost: the scan riffles the module through every preset, so
 * with notes sounding you hear it sweep. Once per entry, not per scroll. */
/* ---- baked name cache, on disk ----
 *
 * The scan is the expensive thing in this module: one write + one read per
 * preset, so minijv's 4096 cost ~22s of riffling before you can read a list.
 * That cost is worth paying ONCE, not once per visit and never twice per boot.
 * Nothing about a ROM's preset names changes between sessions.
 *
 * Identity cannot come from the module id alone: obxd and dexed swap the whole
 * preset set underneath an unchanged id, comp and count.
 *
 * It also cannot be inferred from the hierarchy's dynamic levels, which was the
 * first attempt. minijv declares THREE — `jump_to_expansion` and
 * `load_expansion` genuinely change the patch set, but `do_save_to_slot` is a
 * write-only save COMMAND, and folding that into identity would throw away 4096
 * cached names every time you saved a patch. `navigate_to` doesn't separate
 * them either: minijv's save slot and its expansion jump both point at `patch`.
 *
 * So don't guess from names — ASK THE SET WHAT IT IS. A fingerprint of the
 * preset names at a few fixed indices identifies the set directly: it changes
 * exactly when the thing we cached changes, whatever caused it. Three samples
 * against 4096 is free, and it also catches the case a bank-identity key never
 * could — new content dropped into a bank that kept the same count.
 *
 * Each distinct fingerprint gets its own file, so alternating between two banks
 * reads both from disk rather than re-scanning on every switch. */
/* In OUR install, not stock's cache/: dAVEBOx Legacy writes the same name
 * under /data/UserData/schwung/cache, so sharing it meant each product read the
 * other's cached names, and our uninstaller wiped Legacy's cache. */
const BAKED_CACHE_DIR = '/data/UserData/daveboxSA/cache/davebox-presetnames';
const BAKED_CACHE_V = 2;

/* Sampling MOVES the module's preset index — the caller restores it. Kept out
 * of the memory-cache path so a warm list opens without perturbing the sound. */
function bakedFingerprint(sp, count) {
    if (!count) return '';
    const idxs = (count <= 3) ? [0] : [0, count >> 1, count - 1];
    const out = [];
    for (const i of idxs) {
        engineSet(S.slot, S.comp, sp.listKey, String(i));
        out.push(engineGet(S.slot, S.comp, sp.nameKey) || '');
    }
    return out.join('');
}

function hashStr(s) {
    let h = 5381;
    for (let i = 0; i < s.length; i++) h = (((h << 5) + h) ^ s.charCodeAt(i)) >>> 0;
    return h.toString(16);
}

function bakedCachePath(key, fp) {
    const stem = (key + '_' + hashStr(fp)).replace(/[^A-Za-z0-9._-]/g, '_');
    return BAKED_CACHE_DIR + '/' + stem + '.json';
}

function loadBakedCache(key, fp, count) {
    let txt = null;
    try { txt = host_read_file(bakedCachePath(key, fp)); } catch (e) { return null; }
    if (!txt) return null;
    try {
        const o = JSON.parse(txt);
        if (!o || o.v !== BAKED_CACHE_V || o.key !== key || o.fp !== fp) return null;
        if (!Array.isArray(o.names) || o.names.length !== count) return null;
        return o.names;
    } catch (e) { log('baked cache parse failed: ' + e); return null; }
}

function saveBakedCache(key, fp, names) {
    host_ensure_dir(BAKED_CACHE_DIR);
    try {
        host_write_file(bakedCachePath(key, fp),
                        JSON.stringify({ v: BAKED_CACHE_V, key, fp, names }));
    } catch (e) { log('baked cache write failed: ' + e); }
}

function openBaked() {
    if (!S.presetSpec) return;
    ensureBakedNames();
    S.view = VIEW_PRESET_BAKED;
    S.presetMsg = '';
    captureOriginal();
}

/* Resolve the module's preset NAMES: memory cache, else disk cache, else arm
 * the scan. Split out of openBaked() 2026-08-31 so the module editor's Presets
 * page can show the same list from the same cache — ONE owner for a decision
 * that is easy to get subtly different (which fingerprint counts as a hit, when
 * the index is restored, when a partial list is allowed to persist).
 *
 * ⚠⚠ THE SCAN IS AUDIBLE. Each step WRITES the preset index and reads the name
 * back, so the module really does load every preset as it walks — that is the
 * whole reason the names are cached at all, and why nothing here runs on a jog
 * past a page. The index is restored when the walk completes; a walk abandoned
 * half way persists nothing. */
function ensureBakedNames() {
    const sp = S.presetSpec;
    if (!sp) return;
    S.bakedCount = parseInt(engineGet(S.slot, S.comp, sp.countKey) || '0', 10) || 0;
    S.bakedIdx = parseInt(engineGet(S.slot, S.comp, sp.listKey) || '0', 10) || 0;

    const key = S.moduleId + '|' + S.comp + '|' + S.bakedCount;
    let via = 'scanning';
    if (key === S.bakedCacheKey && S.bakedNames.length === S.bakedCount) {
        /* Warm in memory. Selecting any dynamic item drops this (dropBakedNames,
         * from BOTH pickers — davebox's menu and the grid's select_param write),
         * so a bank switch cannot land here — which is what earns skipping the
         * sampling. */
        S.bakedScan = -1;
        via = 'memory';
    } else {
        const fp = bakedFingerprint(sp, S.bakedCount);
        engineSet(S.slot, S.comp, sp.listKey, String(S.bakedIdx));   /* undo sampling */
        const cached = loadBakedCache(key, fp, S.bakedCount);
        if (cached) {
            S.bakedNames = cached;
            S.bakedCacheKey = key;
            S.bakedFp = fp;
            S.bakedScan = -1;
            via = 'disk';
        } else {
            S.bakedNames = new Array(S.bakedCount).fill('');
            S.bakedCacheKey = key;
            S.bakedFp = fp;
            S.bakedScanRestore = S.bakedIdx;
            S.bakedScan = S.bakedCount ? 0 : -1;
        }
    }
    log('baked: ' + S.bakedCount + ' via ' + sp.listKey + ' (' + via + ')');
}

/* Are the module's preset names complete and current?
 *
 * ⚠⚠ "Current" means THIS module's, in THIS slot: the key must match, not just
 * the length. Without that check, obxd's 128 names survived a track switch (the
 * retarget cleared the KEY but not the list) and a module swap (runDiscovery
 * touches none of this), and minijv opened on obxd's preset list — Josh,
 * 2026-09-03: "when i loaded mini-jv on a new track IT was showing the obxd
 * preset list". Length alone cannot tell two 128-preset sets apart. */
function bakedNamesReady() {
    return !!S.presetSpec && S.bakedScan < 0 && S.bakedCount > 0 &&
           S.bakedNames.length === S.bakedCount &&
           S.bakedCacheKey === S.moduleId + '|' + S.comp + '|' + S.bakedCount;
}

/* Forget the in-memory names. ONE owner for every "the set behind the list is
 * not the set we walked" moment: a bank pick from either picker, a retarget, a
 * swap. The disk cache is untouched — it is keyed by fingerprint, so the next
 * ensureBakedNames re-identifies the set and reads the right file back. */
/* Is this bare key some level's select_param — the write that REPLACES the
 * preset set (obxd's fxb bank, dexed's cartridge)? */
function isSelectParamKey(k) {
    if (!k || !S.levels) return false;
    for (const lk of Object.keys(S.levels)) {
        const lv = S.levels[lk];
        if (lv && lv.items_param && lv.select_param === k) return true;
    }
    return false;
}

function dropBakedNames() {
    S.bakedCacheKey = '';
    S.bakedNames = [];
    S.bakedCount = 0;
    S.bakedScan = -1;
}

/* One slice of the prescan. Runs from soundTick only.
 *
 * Rate is transport-aware. Each step is a write plus a read — two synchronous
 * SHM round-trips — and while the sequencer is PLAYING that budget belongs to
 * note timing, which is the product. Stopped, nothing competes, so the scan can
 * run an order of magnitude harder: minijv's 4096 presets go from ~22s to ~4s,
 * and the audible riffle through every preset shortens with it. */
function bakedScanRate() {
    return GS.playing ? BAKED_SCAN_PER_TICK : BAKED_SCAN_PER_TICK_IDLE;
}

function stepBakedScan() {
    const sp = S.presetSpec;
    if (!sp || S.bakedScan < 0) return;
    for (let n = 0; n < bakedScanRate() && S.bakedScan < S.bakedCount; n++) {
        const i = S.bakedScan++;
        engineSet(S.slot, S.comp, sp.listKey, String(i));
        S.bakedNames[i] = engineGet(S.slot, S.comp, sp.nameKey) || ('Preset ' + (i + 1));
    }
    if (S.bakedScan >= S.bakedCount) {
        S.bakedScan = -1;
        S.bakedIdx = S.bakedScanRestore;
        engineSet(S.slot, S.comp, sp.listKey, String(S.bakedIdx));
        /* Paid for it — keep it. The write lands here, at the end of the scan,
         * so a scan abandoned half-way never persists a partial list. */
        saveBakedCache(S.bakedCacheKey, S.bakedFp, S.bakedNames);
    }
    S.dirty = true;
}

/* Selecting a baked preset IS writing the index — the same act as auditioning
 * it, so scrolling previews for free and Load is just "stop reverting". */
function applyBaked(idx) {
    const sp = S.presetSpec;
    if (!sp || !S.bakedCount) return;
    engineSet(S.slot, S.comp, sp.listKey, String(idx));
}

function commitBaked() {
    applyBaked(S.bakedIdx);
    S.origState = null;
    S.presetMsg = '';
    S.pendingDiscover = 4;
    S.view = VIEW_EDIT;         /* same errand-is-over rule as the user list */
}

/* Every entry point below runs from soundTick(), never from a MIDI handler. */
/* Runs from soundTick. Keeps the block you were on when the new track has
 * something loaded there; otherwise shows the chain so you can choose. */
/* `picker` forces the block LIST instead of reopening the block you were on.
 *
 * Set unless you were genuinely INSIDE a block's editor on a chain slot — see
 * `keepPlace` in soundRetarget for why that is the only case where reopening
 * one is what you asked for. */
function retargetOpen(picker) {
    refreshBlockNames();
    if (!picker && engineLoadedModule(S.slot, S.comp)) {
        S.view = VIEW_EDIT;
        runDiscovery();
    } else {
        S.view = VIEW_BLOCKS;
    }
}

/* `then` is honoured for EVERY action (2026-09-05), not only the retarget: a
 * follow onto a Move track lands via soundEnterMove's `names` action, and the
 * no-editor screen has to be queued behind that one too. */
function runAction(a) {
    const _v0 = S.view;
    runActionBody(a);
    if (a.then && a.t !== 'retarget') S.pendingAction = a.then;   /* retarget chains it itself */
    log('action ' + a.t + (a.view !== undefined ? '(' + a.view + ')' : '') + ': view ' + _v0 + ' -> ' + S.view +
        ' track ' + S.track + ' slot ' + S.slot + ' next ' + (S.pendingAction ? S.pendingAction.t : '-'));
}

function runActionBody(a) {
    if (a.t === 'names')        refreshBlockNames();
    else if (a.t === 'bus')     enterBus(a.bus, a.door);
    else if (a.t === 'leavebus') leaveBus();
    else if (a.t === 'retarget') {
        retargetOpen(a.picker);
        /* A follow's second step (followPlan): the screen the retarget cannot
         * reach by itself. One action, next tick, after discovery is queued. */
        if (a.then) S.pendingAction = a.then;
    }
    else if (a.t === 'modbusadd') {
        /* The picker for one bus insert. Same catalogue as a chain FX block —
         * openBrowse maps the key onto the fx spec. */
        openBrowse(a.comp);
    }
    else if (a.t === 'modbuscreate') {
        const at = ModBus.modBusCreate(S.modBus, S.slot);
        ModBus.modBusRefreshConfig(S.modBus, S.slot);
        if (at >= 0) {
            /* Land ON the bus just made, by INDEX rather than by list position:
             * a new bus fills the lowest hole, so its row is not the last one. */
            const rows = ModBus.modBusRows(S.modBus, engineModuleAbbrev);
            const at2 = rows.findIndex((r) => r.kind === 'bus' && r.index === at);
            if (at2 >= 0) S.modBusIdx = at2;
        }
        S.dirty = true;
    }
    else if (a.t === 'modbusdelete') {
        ModBus.modBusDelete(S.modBus, S.slot, a.group | 0);
        ModBus.modBusRefreshConfig(S.modBus, S.slot);
        S.view = VIEW_MODBUS;
        const n = ModBus.modBusRows(S.modBus, engineModuleAbbrev).length;
        if (S.modBusIdx >= n) S.modBusIdx = Math.max(0, n - 1);
        S.dirty = true;
    }
    else if (a.t === 'modbusvoice') {
        ModBus.modBusToggleVoice(S.modBus, S.slot, a.group | 0, a.id);
        ModBus.modBusRefreshConfig(S.modBus, S.slot);
        S.dirty = true;
    }
    else if (a.t === 'modbus') {
        /* TWO round trips, once, on entry — the voice list and the config.
         * Everything the screens draw comes off this cache; a screen reading
         * per row would be SLOT_BUSES x SPLIT_VOICES_MAX round trips at ~2.9 ms
         * each. Pinned by davebox/tests/js/test_modbus_tristate.mjs. */
        ModBus.modBusRefreshSplit(S.modBus, S.slot);
        ModBus.modBusRefreshConfig(S.modBus, S.slot);
        S.modBusIdx = 0;
        S.view = VIEW_MODBUS;
        /* From the module editor's Module page: Back at the bus list returns to
         * the editor, and the list draws as a full screen (the errand rule). */
        if (a.errand) ppErrandView = VIEW_MODBUS;
        S.dirty = true;
    }
    else if (a.t === 'view')    { S.view = a.view | 0; S.dirty = true; }
    else if (a.t === 'instrrow') {
        /* The sound menu on its INSTRUMENT row (the follow's landing from an
         * editor, Josh 2026-09-05). Rows rebuilt first: the track may have
         * changed kind since the picker last listed them. */
        S.view = VIEW_BLOCKS;
        buildPickRows();
        const i = S.pickRows.findIndex((r) => r.kind === 'trackto');
        S.pickRow = i >= 0 ? i : 0;
        S.dirty = true;
    }
    else if (a.t === 'open')    { S.pickFromMenu = !!a.menu; openBlock(a.comp); }
    else if (a.t === 'browse')  { S.pickFromMenu = !!a.menu; openBrowse(a.comp, a.prompt); }
    else if (a.t === 'instrpick') { S.pickFromMenu = !!a.menu; openInstrPicker(); }
    else if (a.t === 'load')    loadSelected();
    else if (a.t === 'listcycle')  cycleListFilter();
    else if (a.t === 'listmenu')   openListMenu(S.browseList[S.browseIdx], 'browse');
    else if (a.t === 'presets') openPresets();
    else if (a.t === 'usrlist') openUserPresets();
    else if (a.t === 'baked')   openBaked();
    else if (a.t === 'usrload') loadUserPreset();
    else if (a.t === 'usrdel')  { deleteUserPreset(); ppRefreshPresets(); }
    else if (a.t === 'updel')   { closeRecordedPresetDelete(); deleteRecordedPreset(); ppRefreshPresets(); }
    else if (a.t === 'usrsave') startSaveFlow();
    /* ⚠ REFRESH AFTER THE SAVE, like its siblings. Josh, 2026-09-02: "the name
     * of the current preset doesn't update after you do a save as." Save As is
     * the only preset action that lands via pendingAction (the keyboard defers
     * it), and it was the only one not followed by ppRefreshPresets — up_save
     * and up_delete both call it inline. saveUserPreset DOES set the record;
     * nothing rebuilt the trailing page that displays it. */
    else if (a.t === 'usrsavedo') { saveUserPreset(a.name); ppRefreshPresets(); }
    else if (a.t === 'bakedset') commitBaked();
    else if (a.t === 'menu') {
        openMenu();
        /* From the module editor's Module page: Back at the menu's top returns
         * to the grid you left (the errand crumb), not to the preset hub. */
        if (a.errand && S.view === VIEW_MENU) ppErrandView = VIEW_MENU;
    }
    else if (a.t === 'menuload') refreshMenuRows();
    else if (a.t === 'reflavour') {
        /* Re-enter the flavour the track's CURRENT route calls for. Same choice
         * tick's track-follow makes, for the case where the track did not
         * change but its destination did. */
        const _t = S.track;
        if (GS.trackRoute[_t] === 1) soundEnterMove(_t);
        else { clearBusContext(); soundRetarget(_t, slotIndex(_t)); }
        /* ...and the generator picked from the Instrument list loads into the
         * slot the track now has. One-shot, and cleared whether or not it
         * fires: a crumb that outlives its gesture loads a module nobody asked
         * for. */
        const _gen = S.genAfterReflavour;
        S.genAfterReflavour = null;
        if (_gen && GS.trackRoute[_t] === 0) { S.comp = 'synth'; requestModulePick(_gen); }
    }
    else if (a.t === 'slotcfg')  openSlotCfg(a.keep, a.which);
    else if (a.t === 'knobs')    openKnobEditor();
    else if (a.t === 'knobtarget') openKnobTargets();
    else if (a.t === 'gmacscope')  openGmacScope();
    else if (a.t === 'knobparam')  openKnobParams(a.target);
    else if (a.t === 'lfo')      openLfoEditor(a.lfo | 0);
    else if (a.t === 'lfotarget') openLfoTargets();
    else if (a.t === 'lfoparam')  openLfoParams(a.comp);
    else if (a.t === 'slotsave') engineSaveState();
    else if (a.t === 'patchlist')   openChainPatches();
    else if (a.t === 'patchload')   doChainPatchLoad(a.index, a.confirmed);
    else if (a.t === 'patchsave')   startPatchSave();
    else if (a.t === 'patchsaveas') startPatchSaveAs(S.patchCur || 'Chain');
    else if (a.t === 'patchsavedo') doChainPatchSave(a.name, a.overwrite);
    else if (a.t === 'patchdel')    doChainPatchDelete(a.index);
    else if (a.t === 'file')     openFileBrowser(S.menuRowsCache[a.idx]);
    else if (a.t === 'ppfile') {
        ppFileErrand = true;
        /* The grid dived here for a FILE param: open its browser. Back returns
         * to the grid through the ordinary dive-out crumb (ppDivedOut), the same
         * way every other dive does. */
        openFileBrowser({ key: a.bare, pkey: a.bare, cell: a.cell,
                          raw: engineGetChainParam(S.slot, a.fileKey) || '' });
    }
    else if (a.t === 'wavfile') {
        /* ⚠ The gesture and the open are a tick apart, so the screen may have
         * moved on — a Back in that window leaves the wave editor, and opening
         * a browser over whatever came next would be a screen nobody asked
         * for. The errand is only real if the waveform is still up. */
        if (S.view === VIEW_WAV) {
            wavErrand = true;
            ppSuppressOnce = false; ppDivedOut = true;
            openFileBrowser({ key: a.bare, pkey: a.bare, cell: a.cell,
                              raw: engineGetChainParam(S.slot, a.fileKey) || '' });
        }
    }
    else if (a.t === 'textedit') startTextEdit(a.idx);
    else if (a.t === 'pptext') startPpTextEdit(a);
    S.dirty = true;
}

/* The grid dived here for a STRING param (openParamEditor): the shared
 * keyboard on its current value. Confirm writes it; either way out goes back
 * to the grid page the click came from (ppRestorePage, recorded by the dive). */
function startPpTextEdit(a) {
    /* A tick later the editor may be on another component: open nothing. */
    if (a.slot !== S.slot || a.comp !== S.comp || S.view !== VIEW_EDIT) return;
    const backToGrid = () => {
        ppSuppressOnce = false; ppDivedOut = false;
        if (S.slot === a.slot && S.comp === a.comp) S.view = VIEW_EDIT;
        S.dirty = true; S.ledDirty = true;
    };
    openTextEntry({
        title: a.title.toUpperCase(),
        initialText: String(engineGetChainParam(S.slot, a.fullKey) || ''),
        onConfirm: (txt) => {
            if (S.slot === a.slot && S.comp === a.comp) queueWrite(a.bare, String(txt));
            backToGrid();
        },
        onCancel: backToGrid,
    });
    S.dirty = true; S.ledDirty = true;
}

function runDiscovery() {
    const id = moduleIdOf(engineLoadedModule(S.slot, S.comp));
    /* ⚠ A DIFFERENT MODULE IN THIS COMPONENT MEANS A DIFFERENT FILE, so the
     * wave editor's sticky zoom must not carry over: a 64x window onto a
     * two-second loop means something else entirely on the eight-bar sample
     * that replaced it. Zoom survives leaving the SCREEN (or you lose it every
     * time you glance at another param) but never a module swap. */
    if (id !== S.moduleId) { wavEditCloseIfOpen(); canvasCloseIfOpen(); chainCloseIfOpen(); wavForgetComponent(S.comp, S.slot); ppWidgetsForget(); }
    S.moduleId = id;
    /* A project from before Position: its "Notes to Seq" becomes Pre (one read). */
    fxPosMigrate();
    if (!id) { S.banks = []; S.banksDeferred = false; S.sections = []; S.hierarchyPublished = false; S.dirty = true; return; }
    /* The page grid will draw this module, so the flat banks -- davebox's own
     * editor, its FALLBACK -- are not built now (DR32's 32 pads made
     * them 1441 pages, most of the time it took to open the editor). A module
     * that declares host_canvas_ui still gets the full pass: hosting needs the
     * kit the full pass loads. */
    const defer = PP_EDITOR && S.active && S.slot >= 0 && !engineHostsOwnUi(S.comp, id);
    const res = discover(S.slot, S.comp, { skipBanks: defer });
    S.banks = res.banks;
    S.banksDeferred = !!res.banksDeferred;
    S.hosted = res.hostedOverlay || null;
    /* Stock's test for the grid: a hierarchy was published at all. */
    S.hierarchyPublished = !!(res.hierarchy && res.hierarchy.levels);
    hostedReset();
    S.presetSpec = res.presetSpec || null;
    S.levels = res.levels || null;
    S.rootKey = res.rootKey || null;
    S.modes = res.modes || null;
    S.modeParam = res.modeParam || '';
    S.cpMap = res.cpMap || null;
    /* ⚠ The HIERARCHY too: a sibling-shape module declares its press param
     * there as `focus_press_param`, not on any level. */
    S.livePress = livePressSpec(res.levels, res.hierarchy);
    if (S.livePress && S.livePress.noteParam) S.lastNoteParam = S.livePress.noteParam;
    S.padVouch = false;
    S.padWatchUntil = -1;
    S.padVouchTries = 0;
    S.pollCursor = -1;
    /* Seed the baseline here, where a get_param is legal — the first press
     * raises its vouch from the MIDI handler, where one is not. */
    S.padLastSeen = -1;
    if (S.livePress) readLiveSelection();
    /* Kit-described modules ship their own section rows; only derive when a
     * module didn't tell us how it wants to be grouped. */
    S.sections = res.kitSections || deriveSections(res.banks);
    S.bankIdx = 0;
    S.values = {};
    S.rawValues = {};
    log('discover: ' + id + ' (' + S.comp + ') -> ' + res.banks.length +
        ' banks, ' + res.paramCount + ' params, via ' + res.source +
        ' env=' + res.envCount + ' filt=' + res.filtCount);
    pollValues(true);
    /* Hand the screen to the grid NOW rather than on the next tick's ppSync:
     * the frame drawn in between would otherwise be davebox's own editor, with
     * no banks to draw. */
    if (S.banksDeferred) ppSync();
    S.dirty = true;
}

/* Build the flat banks discovery deferred, once davebox's own editor really is
 * the one on screen: the grid is off for this module, or declined the page.
 * Runs from soundTick -- it reads params, which a MIDI handler may not. */
function ensureBanks() {
    if (!S.banksDeferred) return;
    if (S.view !== VIEW_EDIT || (ppApplies() && !ppDeclinedDraw)) return;
    S.banksDeferred = false;
    const res = discover(S.slot, S.comp);
    S.banks = res.banks;
    S.sections = res.kitSections || deriveSections(res.banks);
    S.bankIdx = 0;
    S.values = {};
    S.rawValues = {};
    log('discover (deferred banks): ' + S.moduleId + ' (' + S.comp + ') -> ' + res.banks.length +
        ' banks, ' + res.paramCount + ' params, via ' + res.source);
    pollValues(true);
    S.dirty = true;
}

/* ---- module browser (per block) ---- */

/* ---- module lists, in DAVEBOX's browser ---------------------------------
 *
 * Upstream (#378) puts this on the host's chain editor and its swap picker.
 * dAVEBOx never opens either -- it picks through openBrowse/applyModulePick --
 * so the whole feature lives HERE instead. Only the MODEL is shared
 * (src/shared/module_lists.mjs, pure and node-tested); every surface below is
 * dAVEBOx's own.
 *
 * The file is shared with stock on purpose (Josh, 2026-09-09): one Favorites
 * list for both, at the path stock >= 1.1.0 already writes.
 */
const LIST_ROW_ID = '__list_filter__';
/* Move Up / Move Down, spliced under the loaded module (see browseMoveRows).
 * Controls like the filter row: never a module id, never a list member. */
const MOVE_ROW_ID = '__move_fx__';
const BROWSE_MOVE_INDENT = 12;          /* px: a few characters in the list font */
/* A module picker names the module already loaded in brackets. */
function loadedMark(loaded, name) { return loaded ? '[' + name + ']' : name; }
function browseControlRow(m) { return !!m && (m.id === LIST_ROW_ID || m.id === MOVE_ROW_ID); }

let mlState = null;        /* { version, lists } once loaded */
let mlReadOnly = false;    /* corrupt OR newer-than-us: never write */
let mlWhy = '';            /* why, for the announcement */
/* The active filter. Module-scoped so it PERSISTS across browses -- opening
 * the picker already on Favorites is the entire workflow win -- but not on
 * disk, because a filter you do not remember choosing is a trap next boot. */
let mlFilter = null;

function mlPath() { return ModuleLists.listsPathFor('/data/UserData/schwung'); }

const mlIo = {
    readFile: (f) => (typeof host_read_file === 'function' ? host_read_file(f) : null),
    writeFile: (f, body) => (typeof host_write_file === 'function' ? host_write_file(f, body) : false),
};

function mlLoad() {
    const r = ModuleLists.loadLists(mlIo, mlPath());
    mlState = r.state;
    /* Two different refusals, one "do not write". Kept apart in the message:
     * corrupt means the lists shown are NOT the user's (we seeded a default),
     * newer means they ARE and a newer Schwung owns the file. */
    mlReadOnly = !!(r.corrupt || r.newer);
    mlWhy = r.corrupt ? ' (file unreadable)' : (r.newer ? ' (newer Schwung owns it)' : '');
}

function mlEnsure() { if (!mlState) mlLoad(); }

function mlSave() {
    if (!mlState || mlReadOnly) return false;
    return ModuleLists.saveLists(mlIo, mlState, mlPath());
}

/* The real module ids among browse rows -- not `[ none ]` (empty id) and not
 * the filter row. Written once because both callers need the same answer. */
function mlRealIds(rows) {
    return (rows || [])
        .filter(m => m && m.id && !browseControlRow(m))
        .map(m => moduleIdOf(m.path || m.id));
}

/* Which lists this catalogue could usefully filter to. Lists are global, so
 * without this an FX browse could land on a synth-only list and draw a screen
 * with nothing on it. */
function mlEligible(rows) {
    mlEnsure();
    return ModuleLists.listsWithAnyOf(mlState, mlRealIds(rows));
}

/* A favorite wears a star (Josh, 2026-09-27: "Add a star next to modules in
 * the favorites list"), under every filter — the star says FAVORITE, not "in
 * the list you are looking at". It replaced a middle dot that marked the list
 * in play and never drew: the host font has no such glyph. */
const FAV_MARK = '\u2605 ';
function mlIsFavorite(mod) {
    if (!mod || !mod.id || browseControlRow(mod)) return false;
    mlEnsure();
    return ModuleLists.isMember(mlState, ModuleLists.FAVORITES, moduleIdOf(mod.path || mod.id));
}

/* `idx` retargets the block first. Shift+click arrives from the block PICKER,
 * where S.comp still names whichever block was last opened — browsing without
 * this would offer modules for the wrong component and load into it. */
function openBrowse(comp, prompt) {
    mfxDoorEnter(comp);
    if (comp) {
        S.comp = comp;
        const bi = BLOCKS.findIndex(b => b.comp === comp);
        if (bi >= 0) S.blockIdx = bi;
    }
    /* A bus component is `master_fx:fx2` etc; it browses the same audio-FX
     * catalogue as a chain FX block, so map it onto that spec.
     *
     * ⭑ A MODULE-BUS insert (`bus<N>:fx<K>`) is the third such shape and is NOT
     * covered by `S.bus`, which is a MIXER position and is null on a chain
     * track. Without this it browsed an empty catalogue — a picker that opens
     * on nothing, which reads as "there are no effects". */
    const spec = COMPONENTS[S.comp]
        || (S.bus || ModBus.modBusParseInsertKey(S.comp) ? COMPONENTS.fx1 : null);
    const found = spec ? engineListModules(specKeyFor(S.comp)) : [];

    /*
     * Drop a filter this catalogue cannot honour BEFORE using it. Lists are
     * global, so the Favorites you set browsing synths may hold no audio FX at
     * all -- and a sticky filter that opens an empty picker reads as "there
     * are no effects", which is the same wrong conclusion the module-bus bug
     * above produced.
     */
    if (mlFilter && mlEligible(found).indexOf(mlFilter) < 0) mlFilter = null;
    let catalogue = found;
    if (mlFilter) {
        mlEnsure();
        const kept = ModuleLists.filterIds(mlState, mlRealIds(found), mlFilter);
        /* null = the list vanished under us. Never the identity (see
         * filterIds) -- show everything, which is what All would show. */
        if (kept === null) { mlFilter = null; }
        else {
            const keep = Object.create(null);
            for (const id of kept) keep[id] = true;
            catalogue = found.filter(m => keep[moduleIdOf(m.path || m.id)]);
        }
    }

    /* [ none ] first, and the cursor never resting on it, are one decision —
     * see buildBrowseList, which owns both and is pinned by tests. */
    const loadedRaw = engineLoadedModule(S.slot, S.comp);
    const picked = buildBrowseList(catalogue, loadedRaw);
    /* The module ALREADY in this block is marked (drawn in brackets) — Josh,
     * 2026-09-22: "if a module is loaded in that slot already, it should have
     * brackets around it". Marked on a COPY: the catalogue's rows are shared. */
    const loadedId = moduleIdOf(loadedRaw);
    if (loadedId) picked.list = picked.list.map(m => (m && m.id && moduleIdOf(m.path || m.id) === loadedId)
        ? Object.assign({}, m, { loaded: true }) : m);
    /*
     * The filter row goes in at 0, AFTER buildBrowseList has placed its cursor,
     * so that function keeps owning [ none ] and the cursor rule and this only
     * shifts the result by one.
     *
     * ⚠ The cursor must then never REST here, for exactly the reason it never
     * rests on [ none ]: at index 0 with the cursor defaulting there, one click
     * would change the filter instead of choosing a module. Same shape of trap
     * that wiped two slots in phase-1 testing.
     */
    S.browseList = [{ id: LIST_ROW_ID, name: 'List: ' + (mlFilter || 'All') }].concat(picked.list);
    S.browseIdx = picked.idx + 1;
    if (S.browseIdx >= S.browseList.length) S.browseIdx = S.browseList.length - 1;
    if (S.browseIdx <= 0) S.browseIdx = Math.min(1, S.browseList.length - 1);
    browseMoveRows();
    S.browsePrompt = prompt || '';
    S.view = VIEW_BROWSE;
    S.dirty = true;
    log('browse: ' + found.length + ' modules for ' + S.comp);
}

/* The block being browsed, if it sits in a chain that can REORDER: a track's
 * fx1..fx4, or a master / send / Move bus insert. Null for everything else —
 * the generator, MIDI FX, and a MODULE-bus insert (`bus<N>:fx<K>`), whose
 * chain has no move verb. */
function browseMoveTarget() {
    if (!S.comp || ModBus.modBusParseInsertKey(S.comp)) return null;
    if (S.bus) {
        const p = S.bus.prefix;
        const m = p && S.comp.indexOf(p) === 0 && /^fx([1-4])$/.exec(S.comp.slice(p.length));
        if (!m) return null;
        return { pos: +m[1], compAt: (k) => p + 'fx' + k, move: (f, t) => busFxMove(p, f, t) };
    }
    const m = /^fx([1-4])$/.exec(S.comp);
    if (!m) return null;
    return { pos: +m[1], compAt: (k) => 'fx' + k, move: (f, t) => chainFxMove(S.track, S.slot, f, t) };
}

/*
 * ⭐ MOVE UP / MOVE DOWN, directly under the loaded module (Josh, 2026-09-22:
 * "look at how upstream does it. it's an option under the module in the module
 * list." Upstream's are Move Left / Right; dAVEBOx's block list is vertical).
 *
 * Offered only where they would DO something: toward a neighbour that HOLDS a
 * module. An empty neighbour is refused by the host anyway — the slot save
 * compacts, so an order with a hole in it does not survive a reload — and a
 * row that answers a click with "can't" is a row that should not be there.
 * The cursor stays on the loaded module; the rows sit below it.
 */
function browseMoveRows() {
    const mv = browseMoveTarget();
    if (!mv) return;
    const active = moduleIdOf(engineLoadedModule(S.slot, S.comp));
    const row = S.browseList[S.browseIdx];
    if (!active || !row || !row.id || browseControlRow(row) ||
        moduleIdOf(row.path || row.id) !== active) return;
    const holds = (k) => k >= 1 && k <= 4 && !!engineLoadedModule(S.slot, mv.compAt(k));
    const rows = [];
    /* Indented under the module they move, and marked with the direction
     * (Josh, 2026-09-22: "indented a few characters ... <Move up / >Move down"). */
    if (holds(mv.pos - 1)) rows.push({ id: MOVE_ROW_ID, name: '<Move up', dir: -1 });
    if (holds(mv.pos + 1)) rows.push({ id: MOVE_ROW_ID, name: '>Move down', dir: 1 });
    S.browseList.splice(S.browseIdx + 1, 0, ...rows);
}

/* Picking a Move row: the move, then the block list with the MOVED block
 * selected, where the new order is what you see — upstream re-selects the
 * moved component the same way. A refusal leaves you in the browser (the
 * move itself said why). */
function moveBrowsedBlock(dir) {
    const mv = browseMoveTarget();
    if (!mv) return;
    const to = mv.pos + dir;
    if (!mv.move(mv.pos, to)) return;
    S.comp = mv.compAt(to);
    const bi = BLOCKS.findIndex(b => b.comp === S.comp);
    if (bi >= 0) S.blockIdx = bi;
    S.banks = [];
    S.banksDeferred = false;
    S.view = VIEW_BLOCKS;
    refreshBlockNames();
    const r = S.pickRows.findIndex(p => p.kind === 'block' && p.comp === S.comp);
    if (r >= 0) S.pickRow = r;
    S.dirty = true;
}

function loadSelected() {
    const mod = S.browseList[S.browseIdx];
    if (!mod) return;
    /* The filter row is a CONTROL, not a module. Guarded here as well as at
     * the click site because the pick would otherwise write its synthetic id
     * into the slot as a module name. */
    if (mod.id === LIST_ROW_ID) return;
    /* A move is not a module change: nothing is stranded, so no gate. */
    if (mod.id === MOVE_ROW_ID) { moveBrowsedBlock(mod.dir); return; }
    /* ⚠ THE GATE, not the actor: this is the FX browser's commit -- Swap Module
     * lands here -- so it must ask before stranding that block's automation
     * exactly as the Instrument picker does. */
    requestModulePick(mod);
}

/* Click on the filter row: All -> each eligible list -> All.
 *
 * Re-opens the browse rather than editing S.browseList in place, so the
 * catalogue, the cursor rule and [ none ] all come from the one function that
 * owns them. The cursor is put BACK on the filter row afterwards: reopening
 * places it on a module for a fresh open, and moving the user off after one
 * click would mean jogging to the top for every step of the cycle. */
function cycleListFilter() {
    const spec = COMPONENTS[S.comp]
        || (S.bus || ModBus.modBusParseInsertKey(S.comp) ? COMPONENTS.fx1 : null);
    /* The UNFILTERED catalogue, deliberately: cycling from the filtered one
     * would shrink the eligible set at every step until only All remained. */
    const found = spec ? engineListModules(specKeyFor(S.comp)) : [];
    mlFilter = ModuleLists.nextFilter(mlFilter, mlEligible(found));
    openBrowse(null, S.browsePrompt);
    S.browseIdx = 0;
    S.dirty = true;
    log('browse: list filter -> ' + (mlFilter || 'All'));
}

/* ⓘ `toggleListMembership` lived here: the FX picker's Shift+click used to file
 * a module SILENTLY into the current list. It is gone — Shift+click now opens the
 * Lists MENU (Josh, 2026-09-12), whose first row is Add/Remove for that module,
 * so the behaviour survives with a name on it. Its two load-bearing parts were
 * carried across, not dropped: the +/- feedback (now showActionPopup, which works
 * on both pickers rather than only the browse prompt) and the REBUILD when you
 * remove the module you are looking at while filtered to that list, which
 * mlReopen() does by reopening the picker. */

/* Apply a module choice — including the `[ none ]` row, which is how a module is
 * REMOVED. Split out of loadSelected 2026-08-31 so the editor's "Remove Module"
 * row IS this path rather than a copy of it: stock makes the same point about
 * its own remove_module ("IS applyChainComponentPick's None path, not a copy").
 * Two copies of a module swap is two places to forget pendingDiscover, the bank
 * reset, or the livePress hand-off. */
/* ── a MODULE swap or clear strands its automation and macros ──────────────
 *
 * Josh, 2026-09-10: "changing or clearing an automated module leaves any
 * automation pointing to the prior module behind." Plus the macro half: "macro
 * knob setting showing the assignment of a removed module on the knob setup
 * menu despite the knob itself showing unassigned on touch."
 *
 * ⭐ THE TYPE AXIS WAS ALREADY COVERED and this is its twin on the other axis.
 * `requestInstrChange`/`typeChangeImpact`/`performTypeChange` do exactly this
 * when a TRACK changes kind; nothing did it when a MODULE changed inside a
 * slot, even though `applyModulePick` is both Swap Module and Remove Module.
 *
 * ⚠⚠ THE SEVERE FAILURE IS SILENT REBINDING, NOT THE DANGLING ROW. An
 * automation target is `<slot>:<comp>:<key>` and a macro leg is `<comp>:<key>`:
 * NEITHER CARRIES MODULE IDENTITY. So swapping in a module that reuses a key
 * name -- `cutoff`, `wave`, `level`, `tune`, all common -- does not leave a
 * lane pointing at nothing. It leaves it pointing at the NEW module's
 * parameter, driving something the user never mapped, with no popup and
 * nothing in the bank to show it changed meaning. A dangling row can be seen
 * and deleted; this one can only be heard.
 *
 * ⭑ SO THE RULE IS BY COMPONENT, NOT BY KEY. Everything targeting the
 * component being replaced goes, whether or not the incoming module happens to
 * have a parameter of the same name. Keeping the matches would be keeping
 * exactly the ones that silently rebind.
 */
export function moduleChangeImpact(track, slot, comp) {
    const legs = [];                                    /* [knobIdx, legIdx, owner] */
    /* A macro leg carries no slot: it is per TRACK, and the track's own slot
     * is the one it means. `comp` is what distinguishes synth from fx1..fx4
     * and the bus inserts. Both stores: a global leg names its track (-1 for
     * a session bus, so a Master / Send FX swap reaches it too). */
    forEachMacroLeg((leg, at) => {
        if (legOwnerTrack(leg, at) === track && leg && leg.kind === 'chain' && leg.comp === comp) legs.push([at.i, at.l, at.owner]);
    });
    const lanes = [];                                   /* [clip, target] */
    const prefix = slot + ':' + comp + ':';
    for (let c = 0; c < NUM_CLIPS; c++)
        for (const e of automationEntriesFor(track, c))
            if (e && typeof e.target === 'string' && e.target.indexOf(prefix) === 0)
                lanes.push([c, e.target]);
    return { legs, lanes, macros: legs.length, lanesN: lanes.length };
}

/* ⭐ MOVE an audio-FX block within a track's chain (Josh, 2026-09-22: reorder
 * insert effects; the door is Move Up / Move Down under the loaded module in
 * the FX browser, as upstream does it). One call, everything follows:
 *
 *   the CHAIN permutes its positions (host `fx:move`) — no module reloads, so a
 *     reverb keeps its tail — and re-aims its own knob maps / LFOs / mod targets;
 *   dAVEBOx's AUTOMATION follows (the DSP store renames "<slot>:fxK:" targets,
 *     the JS mirror the same — automationFxMoved);
 *   MACRO legs on this track follow (sidecar), and the on-screen assignments;
 *   the loaded-preset record follows (it is keyed by position);
 *   per-position caches are dropped (value metadata, canvases, SnapMorph).
 *
 * `from`/`to` are 1-based positions. The host REFUSES a move into or across an
 * empty position (the slot save compacts, so it would not survive a reload) or
 * while the chain is still rendering; a refusal changes nothing and says so. */
export function chainFxMove(track, slot, from, to) {
    if (!(slot >= 0)) return false;
    return insertFxMove({ slot, track, key: 'fx:move', scope: String(slot) }, from, to);
}
/* The same for a BUS insert chain: `busPrefix` is "master_fx:", "send_fx:a:" or
 * "move_fx:N:". A bus is shared, so macro legs on it follow on EVERY track. */
export function busFxMove(busPrefix, from, to) {
    return insertFxMove({ slot: 0, track: -1, key: busPrefix + 'fx:move', scope: busPrefix }, from, to);
}
function insertFxMove(c, from, to) {
    if (from === to) return false;
    const ok = !!shadow_set_param(c.slot, c.key, from + '>' + to);
    if (!ok) {
        showActionPopup("CAN'T MOVE", 'Move it next to an effect');
        return false;
    }
    insertFxFollow(c, from, to);
    return true;
}
/* A move the HOST made — a snapshot recall putting a reordered chain back in
 * the saved order (host_snapshot_recall's `moved`). The chain has already
 * permuted; everything of ours that names a position follows it exactly as it
 * follows a move made here. `scope` is the host's: "<slot>:" for a track chain
 * (slot N is track N's chain), or the bus prefix. */
export function insertFxMovedByHost(scope, from, to) {
    from |= 0; to |= 0;
    if (from < 1 || from > 4 || to < 1 || to > 4 || from === to) return;
    const m = /^(\d+):$/.exec(String(scope || ''));
    if (m) insertFxFollow({ slot: +m[1], track: +m[1], key: 'fx:move', scope: m[1] }, from | 0, to | 0);
    else if (/^(master_fx|send_fx:[ab]|move_fx:\d+):$/.test(String(scope || '')))
        insertFxFollow({ slot: 0, track: -1, key: scope + 'fx:move', scope }, from | 0, to | 0);
}
function insertFxFollow(c, from, to) {
    automationFxMoved(c.scope, from, to);
    const map = [0, 1, 2, 3, 4];
    map[from] = to;
    if (to > from) { for (let k = from + 1; k <= to; k++) map[k] = k - 1; }
    else           { for (let k = to; k < from; k++) map[k] = k + 1; }
    /* Which leg comps this move renames: the chain's bare "fxK" on ONE track,
     * or "<busprefix>fxK" on every track. */
    const isBus = c.track < 0;
    const legRe = isBus ? new RegExp('^' + c.scope.replace(/[.*+?^${}()|[\]\\]/g, '\\$&') + 'fx([1-4])$')
                        : /^fx([1-4])$/;
    /* Both stores (forEachMacroLeg's owners): a bus move renames every leg
     * on that bus, a chain move the legs on that ONE track — a global leg
     * by the track it names. */
    const owners = (isBus ? Array.from({ length: (GS.trackMacros || []).length }, (_, t) => t) : [c.track]).concat(['g']);
    let legsMoved = 0;
    for (const owner of owners) {
        const store = macroStoreOf(owner);
        if (!store) continue;
        for (let i = 0; i < store.length; i++) {
            const mp = store[i]; if (!mp || !mp.legs) continue;
            let changed = false;
            const legs = mp.legs.map((leg) => {
                if (owner === 'g' && !isBus && legOwnerTrack(leg, { owner }) !== c.track) return leg;
                const m = leg && leg.kind === 'chain' && typeof leg.comp === 'string' && legRe.exec(leg.comp);
                if (!m || map[+m[1]] === +m[1]) return leg;
                changed = true; legsMoved++;
                return Object.assign({}, leg, { comp: leg.comp.slice(0, -1) + map[+m[1]] });
            });
            if (changed) {
                macroUndoRetire(owner);
                store[i] = Object.assign({}, mp, { legs });
                if (owner === 'g') { if (S.gmac) { S.knobAsn[i] = asnFromMacro(macroLeg0(store[i])); S.macCells[i] = null; S.macLegCells[i] = null; } }
                else if (!S.gmac && S.track === owner) S.knobAsn[i] = asnFromMacro(macroLeg0(store[i]));
            }
        }
    }
    /* The loaded-preset record is keyed by POSITION (`<slot>:<comp>`, see
     * presetRecKey), so it moves with the module too — left behind, the
     * record's `mod` guard would drop it (another module sits there now) or,
     * with the same module on both sides, name the wrong preset. */
    const recComp = isBus ? c.scope + 'fx' : 'fx';
    const recs = [];
    for (let k = 1; k <= 4; k++) {
        const key = c.slot + ':' + recComp + k;
        recs[k] = GS.presetRec[key];
        delete GS.presetRec[key];
    }
    let recsMoved = 0;
    for (let k = 1; k <= 4; k++) {
        if (!recs[k]) continue;
        GS.presetRec[c.slot + ':' + recComp + map[k]] = recs[k];
        if (map[k] !== k) recsMoved++;
    }
    if (legsMoved || recsMoved) writeSidecar();
    engineCanvasForget();
    if (isBus) morphInvalidateBuses(); else morphInvalidate(c.slot);
    S.dirty = true;
    console.log('[sound] fx move ' + c.key + ' ' + from + '>' + to + ' (' + legsMoved +
                ' macro leg(s), ' + recsMoved + ' preset record(s) followed)');
}

/* Drop what the swap invalidates, then let the caller load. Same two halves,
 * same order and the same single sidecar write as performTypeChange. */
function pruneForModuleChange(track, impact, noMirror) {
    if (!impact) return;
    /* ⚠ The mirror matters as much as the store (dropMacroLegs re-mirrors a
     * track store on screen): a leg pruned only in JS would leave the ENGINE
     * still driving the old target. */
    if (dropMacroLegs(impact.legs, noMirror)) writeSidecar();
    for (const [clip, target] of impact.lanes) automationClearKey(track, clip, target);
    S.dirty = true;
}

/* Yes: prune, then do the pick that was held. */
export function performModuleChange(c) {
    if (!c) return;
    if (c.patch !== undefined) { S.pendingAction = { t: 'patchload', index: c.patch, confirmed: true }; S.dirty = true; return; }
    /* Recomputed rather than trusted: the dialog may have been up while a tick
     * moved something. Same reason performTypeChange recomputes its own. */
    pruneForModuleChange(c.track, moduleChangeImpact(c.track, c.slot, c.comp));
    applyModulePick(c.mod);
}

/* No: nothing changes, and the module that was there stays. */
export function cancelModuleChange() {
    S.dirty = true;
}

/* The entry every real caller uses -- the Instrument picker's commit, the FX
 * browser's commit, Swap Module and Remove Module all land here. Exported so a
 * test drives the GATE rather than the prune it guards. */
/* ⚠⚠ `ctx` IS NOT A CONVENIENCE -- it is the state a real pick HAPPENS IN.
 * This module keeps its OWN `S` (sound-mode state, `track: -1, slot: -1` until
 * sound mode opens); `GS` is the global one. A test that set the GLOBAL track
 * and slot and then called this would drive the gate against track -1, find
 * nothing to lose, and report a silent pass over working code. So the caller
 * states the context, exactly as opening sound mode on that slot would. */
export function soundRequestModulePickForTest(mod, ctx) {
    if (ctx) {
        if (ctx.track != null) S.track = ctx.track | 0;
        if (ctx.slot  != null) S.slot  = ctx.slot | 0;
        if (ctx.comp  != null) S.comp  = ctx.comp;
    }
    requestModulePick(mod);
}

function requestModulePick(mod) {
    if (!mod) return;
    /*
     * ⚠ THE GATE: a pick that would strand automation or macros ASKS FIRST.
     * Silent when there is nothing to lose, which is the common case -- an
     * empty slot, or a module nobody has automated.
     */
    const impact = moduleChangeImpact(S.track, S.slot, S.comp);
    if (impact.macros || impact.lanesN) {
        GS.confirmModuleChange = {
            mod, track: S.track, slot: S.slot, comp: S.comp,
            macros: impact.macros, lanes: impact.lanesN,
            name: String((mod && (mod.name || mod.id)) || '').toUpperCase(),
            removing: !(mod && mod.id),
        };
        GS.confirmModuleChangeSel = 1;                  /* opens on No */
        S.dirty = true;
        return;
    }
    applyModulePick(mod);
}

/* ⚠⚠ THE NAME IS LOAD-BEARING. `tests/host/test_default_fx_seed.sh` and
 * `test_default_buses_seed.sh` both pin that `host_seed_module_defaults` is
 * called from `function applyModulePick(` AND FROM NOWHERE ELSE -- because
 * default_fx/default_buses work here only by davebox picking through this
 * function, which is why they shipped dead for months. So the ACTOR keeps this
 * name and the gate above took a new one, mirroring requestInstrChange (gates)
 * and performTypeChange (acts) in this same file. */
function applyModulePick(mod, at) {
    if (!mod) return;
    /* `at`: the place asked for from the browser (remoteModulePick), which need
     * not be the one on this screen; else the screen's own. */
    const track = at ? at.track : S.track, slot = at ? at.slot : S.slot, comp = at ? at.comp : S.comp;
    const bus = at ? at.bus : !!S.bus;
    /* ⚠ A BUS component's `:module` takes a DSP PATH; a chain slot's takes a
     * module id. Same key, different currency — loading a bus by id silently
     * does nothing, which is the kind of failure you debug for an hour. */
    engineLoadModule(slot, comp, bus ? (mod.path || '') : mod.id);
    /* A MIDI FX on a Move or MIDI track works by borrowing the parked slot,
     * and a PRE one hands its output back on any track — switched on with the
     * effect, off with [ none ] (which also puts Position back to Post). */
    if (!bus && comp === 'midi_fx1') syncTrackMidiFx(track, !!mod.id);
    /* The slot's render-pool pin follows the module that just arrived (a
     * synth pick only; the pin is decided by the instrument). */
    if (!bus && comp === 'synth') reconcileParallelSlot(slot);
    /*
     * A module gets to bring its own chain and its own buses — `default_fx`
     * and `default_buses` in its module.json.
     *
     * ⚠⚠ THIS CALL IS WHY EITHER FEATURE WORKS AT ALL HERE. The host seeds
     * them from its OWN component picker, which this UI never uses: davebox
     * picks through this function. Verified on device 2026-09-08 —
     * `default_fx` had shipped in this fork for months and never logged a
     * single line, because nothing reached the hook. See the binding in
     * shadow_ui.js for why the mechanism stayed there rather than being
     * copied here.
     *
     * SYNTH POSITION ONLY, and not a bus insert: a module declaring a bus,
     * seeded while you are picking an insert FOR a bus, would build buses
     * underneath the one being edited. Both seedings also decline on their
     * own (a chain that is not empty, a slot that already has buses), so this
     * is the outer of two guards, not the only one.
     *
     * HERE rather than in engineLoadModule, which is a bare param write used
     * by reconstruction paths too — seeding from there would re-seed a chain
     * on every project load and silently rebuild what somebody had removed.
     */
    if (!bus && comp === 'synth' && mod.id) {
        host_seed_module_defaults(slot, mod.id);
    }
    /* A SnapMorph over this slot checked "same module?" when it seeded; the
     * answer just changed. Drop its cache so the next turn asks again rather
     * than driving the NEW module's same-named parameters (the silent-rebind
     * hazard Block 2 closed for lanes). */
    if (!bus) morphInvalidate(slot); else morphInvalidateBuses();
    GS.instrAbbrevAt = 0;                 /* the header's [instrument] re-reads next tick */
    if (at) {
        delete GS.presetRec[slot + ':' + comp];
        writeSidecar();
        remoteShow(at);
        return;
    }
    /* The chain host instantiates asynchronously — discovering immediately
     * returns null metadata and the module looks empty. */
    S.pendingDiscover = 6;
    S.banks = [];
    S.banksDeferred = false;
    S.livePress = null;                /* the outgoing module's, not the incoming one's */
    S.padVouch = false;
    const toMenu = !mod.id || S.pickFromMenu;
    S.pickFromMenu = false;
    S.view = toMenu ? VIEW_BLOCKS : VIEW_EDIT;
    refreshBlockNames();
    if (toMenu) {
        /* Back on the menu, on the row that was just filled. */
        const r = S.pickRows.findIndex(p => S.comp === 'synth' ? p.kind === 'trackto' : (p.kind === 'block' && p.comp === S.comp));
        if (r >= 0) S.pickRow = r;
    }
    /* A different module cannot be "on" the old module's preset. */
    setPresetRecord(null);
    S.dirty = true;
}

/* ── ASKED FOR FROM THE BROWSER (ui_remote_sound) ────────────────────────────
 * The same changes as the pickers here, for a track that need not be the one
 * on this screen: what would be lost is asked first, by the same count, and
 * Yes prunes and loads through the same functions. */

/* The screen, when it is on what just changed: an open editor of that very
 * component starts over from the track's card; a list reads its names again. */
function remoteShow(at) {
    if (!S.active || S.track !== at.track) return;
    const open = S.comp === at.comp && S.view !== VIEW_BLOCKS && S.view !== soundCardViewFor(GS.activeBank);
    if (open) S.pendingAction = { t: 'reflavour' };
    else if (!S.pendingAction) S.pendingAction = { t: 'names' };
    S.dirty = true;
}

/* Where component `comp` of a track lives: its chain slot, or its Move
 * instrument's bus ("move_fx:N:fxK"). null when the track has no such place. */
function remotePlace(track, comp) {
    const route = GS.trackRoute[track] | 0;
    if (comp === 'midi_fx1') return { track, slot: slotIndex(track), comp, bus: false };
    if (route === 1) {
        const pre = moveBusPrefix(moveBusForChannel(GS.trackChannel[track]));
        return comp.indexOf(pre) === 0 && /^fx[1-4]$/.test(comp.slice(pre.length)) ? { track, slot: 0, comp, bus: true } : null;
    }
    return route === 0 && /^(synth|fx[1-4])$/.test(comp) ? { track, slot: slotIndex(track), comp, bus: false } : null;
}

const NO_MODULE = { id: '', name: '[ none ]' };
function remoteModule(comp, id) {
    if (!id) return NO_MODULE;
    const gens = comp === 'synth' && genScanForTest;
    return (gens ? genScanForTest() : engineListModules(specKeyFor(comp))).find((m) => m.id === id) || null;
}

/* Component `comp` of `track` becomes module `id` ('' removes it).
 * { no: why } · { clears: {macros, lanes} }: asks first · { ok: true } */
export function remoteModulePick(track, comp, id, yes) {
    const at = remotePlace(track, comp);
    if (!at) return { no: 'This track has changed' };
    const mod = remoteModule(comp, id);
    if (!mod) return { no: 'That module is not installed' };
    const im = moduleChangeImpact(at.track, at.slot, at.comp);
    if ((im.macros || im.lanesN) && !yes) return { clears: { macros: im.macros, lanes: im.lanesN } };
    pruneForModuleChange(at.track, im);
    applyModulePick(mod, at);
    return { ok: true };
}

/* An effect one place along, with everything that follows it. */
export function remoteFxMove(track, comp, to) {
    const at = remotePlace(track, comp), m = /^(.*)fx([1-4])$/.exec(comp);
    if (!at || !m || comp === 'midi_fx1' || !(to >= 1 && to <= 4)) return { no: 'This track has changed' };
    const ok = at.bus ? busFxMove(m[1], +m[2], to) : chainFxMove(track, at.slot, +m[2], to);
    if (ok) remoteShow(at);
    return ok ? { ok: true } : { no: 'Move it next to an effect' };
}

/* The track plays a Schwung instrument (`id`, '' for none) or goes where the
 * picker's `v` says. Its type changes (Conductor, Audio, Slicer) are
 * ui_remote_sound's: they come here only once the track is leaving one. */
export function remoteInstrPick(track, v, id, yes) {
    const toSlot = v === INSTR_SCHWUNG || v === INSTR_NONE;
    const plain = GS.trackPadMode[track] !== PMC && !padSampled(GS.trackPadMode[track]);
    if (toSlot && plain && GS.trackRoute[track] === 0) {
        if (moduleIdOf(engineLoadedModule(slotIndex(track), 'synth')) === id) return { ok: true };
        return remoteModulePick(track, 'synth', id, yes);
    }
    const mod = toSlot ? remoteModule('synth', id) : null;
    if (toSlot && !mod) return { no: 'That module is not installed' };
    const route = routeForInstr(v), was = GS.trackRoute[track] | 0;
    if (route === 1) {
        if (GS.nativeMode) return { no: 'This project runs without Move' };
        const owner = moveInstrOwner(GS.trackRoute, GS.trackChannel, v | 0, track);
        if (owner >= 0) return { no: 'Track ' + (owner + 1) + ' has Move ' + ((v | 0) + 1) };
    }
    const wasBus = moveBusForChannel(GS.trackChannel[track]);
    const newMove = was === 1 && route === 1 && moveBusForChannel((v | 0) + 1) !== wasBus;
    const oldBus = newMove ? moveBusPrefix(wasBus) : '';
    const tc = route !== was || newMove ? typeChangeImpact(track, route, oldBus) : { macros: 0, lanesN: 0 };
    const at = { track, slot: slotIndex(track), comp: 'synth', bus: false };
    const mc = toSlot ? moduleChangeImpact(track, at.slot, 'synth') : { macros: 0, lanesN: 0 };
    const macros = tc.macros + mc.macros, lanes = tc.lanesN + mc.lanesN;
    if ((macros || lanes) && !yes) return { clears: { macros, lanes } };
    if (route !== was || newMove) performTypeChange({ track, v: toSlot ? INSTR_SCHWUNG : v, route, oldBus });
    else applyInstrChangeNow(track, toSlot ? INSTR_SCHWUNG : v);
    if (toSlot) {
        pruneForModuleChange(track, moduleChangeImpact(track, at.slot, 'synth'));
        applyModulePick(mod, at);
        if (S.active && S.track === track) S.pendingAction = { t: 'reflavour' };
    }
    return { ok: true };
}

/* ---- values ---- */

function pollValues(force) {
    const bank = S.banks[S.bankIdx];
    if (!bank) return;
    for (const cell of bank.cells) {
        if (!cell || !cell.key) continue;
        /* Never clobber a value whose write hasn't landed yet. The engine is
         * STALE for that key until the queue drains, so reading it back snaps
         * the knob to the old value — which is what "the knob resets after I
         * turn it" looks like.
         *
         * Keyed on the pending WRITE, not on which knob is held: writes drain
         * 2/tick, so turning a second knob leaves the first one's write queued
         * and unprotected the moment your finger moves on. Touch is still
         * honoured for the knob in hand, since its write may not be queued yet
         * when the poll runs. */
        if (!force && S.pendingWrites.some(w => w.key === cell.key &&
                                                w.comp === S.comp && w.slot === S.slot)) continue;
        /* In-flight = drained but unconfirmed. Shielded even on a FORCED poll:
         * the engine is allowed to be stale (or to have LOST the write — the
         * fire-and-forget mailbox) for these keys until the verifier settles
         * them; reading them back now is how the knob used to snap back. */
        if (inflightFor(S.slot, S.comp, cell.key)) continue;
        if (!force && S.touchedIdx >= 0 && bank.cells[S.touchedIdx] &&
            bank.cells[S.touchedIdx].key === cell.key) continue;
        const raw = engineGet(S.slot, S.comp, cell.key);
        inferGuessedMeta(cell, raw);       /* a guessed range learns from the value */
        S.rawValues[cell.key] = raw;
        S.values[cell.key] = parseValue(cell, raw);
    }
    /* The filter MODEL enum usually lives on the filter page only while
     * cutoff/resonance are re-listed elsewhere; without this those pages draw a
     * low-pass whatever the filter is set to. */
    const mk = bank.filt && bank.filt.modeKey;
    if (mk && !bank.cells.some(c => c && c.key === mk)) {
        const raw = engineGet(S.slot, S.comp, mk);
        if (raw != null) {
            const i = bank.filt.modeOptions.indexOf(String(raw).trim());
            S.values[mk] = (i >= 0) ? i : (parseFloat(raw) || 0);
        }
    }
    S.dirty = true;
}

/* A drained write enters the in-flight ledger; coalesced by address so a
 * fast sweep keeps ONE entry carrying the newest value. */
function trackInflight(slot, comp, key, val) {
    for (const w of S.inflight) {
        if (w.key === key && w.comp === comp && w.slot === slot) {
            w.val = val; w.tick = S.tickCount; w.tries = 0; return;
        }
    }
    S.inflight.push({ slot, comp, key, val, tick: S.tickCount, tries: 0 });
}

function inflightFor(slot, comp, key) {
    return S.inflight.find(w => w.key === key && w.comp === comp && w.slot === slot) || null;
}

/*
 * THE VALUE THAT WILL STAND for a key — the queue first, then the engine.
 *
 * ⚠⚠ THE ENGINE IS STALE UNTIL THE QUEUE DRAINS. A write sits in
 * `S.pendingWrites` (coalesced per key) for up to a tick, then in `S.inflight`
 * for INFLIGHT_CONFIRM_TICKS more before the readback confirms it. Anything
 * that computes its next value from a fresh `engineGet` in that window computes
 * it from the value BEFORE the last edit — so a fast knob sweep advances by
 * roughly one step per confirm cycle and the rest of the detents vanish into
 * the coalescer, and a screen that redraws from the engine snaps the cursor
 * back. That is the "the knob resets after I turn it" report.
 */
function settledValue(fullKeyOrBare, comp) {
    const c = comp || S.comp;
    const key = (typeof fullKeyOrBare === 'string' && fullKeyOrBare.startsWith(c + ':'))
        ? fullKeyOrBare.slice(c.length + 1) : fullKeyOrBare;
    for (const w of S.pendingWrites) {
        if (w.key === key && w.comp === c && w.slot === S.slot) return w.val;
    }
    const f = inflightFor(S.slot, c, key);
    if (f) return f.val;
    return engineGet(S.slot, c, key);
}

/* Does the engine's readback SAY the write landed? Tolerant on purpose:
 * floats come back reformatted ("0.9" -> "0.900000"), and an enum written as
 * an INDEX may echo as its option STRING (junologue-chorus mode: wrote "2",
 * read "II") — a re-quantizing engine must read as CONFIRMED, or the
 * verifier rewrites in a loop. */
function engineEcho(w, raw) {
    if (raw == null) return false;
    const rs = String(raw).trim(), ws = String(w.val).trim();
    if (rs === ws) return true;
    const rn = parseFloat(rs), wn = parseFloat(ws);
    if (isFinite(rn) && isFinite(wn) && /^[-+0-9.eE]+$/.test(rs))
        return Math.abs(rn - wn) <= Math.max(1e-3, Math.abs(wn) * 1e-3);
    if (isFinite(wn)) {
        /* index -> option string, via the cell if the bank still shows it */
        for (const b of S.banks) {
            for (const c of (b.cells || [])) {
                if (c && c.key === w.key && c.options && c.options.length) {
                    const opt = c.options[Math.round(wn)];
                    return opt != null && String(opt).trim() === rs;
                }
            }
        }
        /* ...else from the module's own metadata. The banks are davebox's own
         * editor and are not built while the page grid is on screen
         * (S.banksDeferred), but the grid's writes come through this ledger
         * too. authoritativeMeta resolves a per-instance key (`pad3_type`)
         * through its child level; the options live in chain_params. */
        if (w.comp === S.comp) {
            const m = authoritativeMeta(w.key, S.cpMap, S.levels);
            const opts = (m && m.options && m.options.length) ? m.options
                : (m && m.key && S.cpMap && S.cpMap[m.key] && S.cpMap[m.key].options) || null;
            if (opts && opts.length) {
                const opt = opts[Math.round(wn)];
                return opt != null && String(opt).trim() === rs;
            }
        }
    }
    return false;
}

/* One verification per tick, oldest first. Skips a key that has a NEWER write
 * still queued — verify the value that will actually stand. */
function verifyInflight() {
    if (!S.inflight.length) return;
    const w = S.inflight[0];
    if (S.tickCount - w.tick < INFLIGHT_CONFIRM_TICKS) return;
    if (S.pendingWrites.some(p => p.key === w.key && p.comp === w.comp && p.slot === w.slot))
        return;
    const raw = engineGet(w.slot, w.comp, w.key);
    if (engineEcho(w, raw)) { S.inflight.shift(); return; }
    if (++w.tries > INFLIGHT_TRIES) {
        log('write UNCONFIRMED after ' + INFLIGHT_TRIES + ' rewrites: ' +
            w.comp + ':' + w.key + '=' + w.val + ' engine=' + raw);
        S.inflight.shift();
        return;
    }
    engineSet(w.slot, w.comp, w.key, w.val);   /* the rewrite */
    w.tick = S.tickCount;
}

/* Drain a bounded number of queued writes. Each drained write enters the
 * in-flight ledger — it is not DONE until verifyInflight reads it back.
 *
 * ⭑ ONE OWNER, and that is the point of it being a function. The tick has two
 * paths through it now — davebox's own editor and the vendored one — and the
 * ledger has to drain on BOTH: the vendored editor writes THROUGH queueWrite
 * (see installPpCtx), so a path that skipped this would queue every edit and
 * land none of them. Copying the loop into the second path would have been two
 * owners of the same invariant, which is how the drain gets fixed in one place
 * and stays broken in the other. */
function drainAndVerifyWrites() {
    for (let n = 0; n < WRITES_PER_TICK && S.pendingWrites.length; n++) {
        const w = S.pendingWrites.shift();
        engineSet(w.slot, w.comp, w.key, w.val);
        trackInflight(w.slot, w.comp, w.key, w.val);
    }
    verifyInflight();
    drainSlotWrites();
}

/* Queue rather than write. Coalesces by key so a fast sweep costs one write per
 * key per drain instead of one per detent. */
/* `comp` defaults to the block being edited; the block PICKER passes one
 * explicitly, since there the cursor and S.comp are different things. */
function queueWrite(key, val, comp, slot) {
    /* ⚠ NOT the invalidation that matters — this only QUEUES, so the value has
     * not moved yet and the real drop happens at the write binding when the
     * drain lands it. Kept because the grid's own cache is updated at queue
     * time, so a gate read between here and the drain should not be answered
     * from a value this call has already superseded on screen. */
    ppCondReadsDrop();
    const c = comp || S.comp;
    const sl = slot === undefined ? S.slot : slot;
    for (const w of S.pendingWrites) {
        if (w.key === key && w.comp === c && w.slot === sl) { w.val = val; return; }
    }
    if (comp) { S.pendingWrites.push({ slot: sl, comp: c, key, val }); return; }
    /* The SLOT is captured here, not read at drain time. Sound mode can retarget
     * to another track mid-queue, and a write raised against one slot must never
     * land in the one that replaced it. */
    S.pendingWrites.push({ slot: S.slot, comp: S.comp, key, val });
}

/* ---- live pad focus ----
 *
 * A drum module wants the pad you HIT to become the pad you EDIT, without a
 * running pattern dragging the editor around. It cannot do that alone: the one
 * signal separating a finger from the sequencer is the host forwarding raw
 * hardware pad notes to an open CANVAS (MODULES.md, "Pad presses in a canvas
 * UI"), and in sound mode the module's canvas is not the thing on screen — we
 * harvested its bank structure and put its globals back. davebox holds the
 * pads, so davebox is the only party that still knows.
 *
 * We contribute exactly one bit: "a finger did that." Deliberately NOT which
 * pad — the note says which, and only the module owns the note->pad map. A
 * grid position is not a pad (davebox transposes the same grid note up 16 to
 * reach pads 17-32), so any attempt to derive one here is wrong twice over.
 *
 * Called from the LIVE pad press sites in ui_input_pads.mjs and nowhere else.
 * That is the whole guarantee: sequencer playback never passes through them, so
 * a playing pattern cannot move focus. External MIDI is excluded too — it
 * reaches liveSendNote by a different path, and an incoming drum loop should no
 * more steal focus than a sequenced one. */
/*
 * ⭑ `padNote` is the PHYSICAL pad (68..99) the finger landed on -- what the
 * hardware sent, not the note we emit. It is only ever used as a doorbell for a
 * dived canvas, which is the one consumer that wants to know a finger was
 * involved without being told a pad index. `note` remains what it always was:
 * the note we EMIT, which is the module's to map.
 */
export function soundVouchLivePress(track, note, padNote) {
    /* ⭑ In the bus VOICE picker a pad also MOVES THE CURSOR to the voice it
     * plays (Josh, 2026-09-24: "pad N should play the pad and jump to it in the
     * list but not toggle it. jog click always required for toggle"). The pad
     * has already sounded; this only points at it. The module says which notes
     * sound which voice (split_voices `notes`); a module that does not say
     * leaves the cursor where it is rather than guessing by position. */
    if (S.active && S.view === VIEW_MODBUS_VOICES && track === S.track) {
        const rows = ModBus.modBusVoiceRows(S.modBus, S.modBusGroup);
        const i = rows.findIndex((r) => r.notes && r.notes.indexOf(note) >= 0);
        if (i >= 0 && i !== S.modBusVoiceIdx) { S.modBusVoiceIdx = i; S.dirty = true; }
    }
    /* `livePress` comes from the hierarchy of the block CURRENTLY open, so it
     * is null unless the module being looked at is one that asked for this.
     * That self-gates the whole feature — no module-id test needed. */
    if (!S.active || !S.livePress || S.bus) return;
    if (track !== S.track) return;         /* editing some other track's chain */

    S.padWatchFrom = S.padLastSeen;        /* NOT a get_param: null from here */
    S.padWatchUntil = nowMs() + PAD_WATCH_MS;
    S.padWatchPhase = 0;
    S.padVouchTries = 0;

    /* ⭑ Tell a hosted canvas a pad was TAPPED.
     *
     * Its copy/paste gesture triggers on the tap, not on focus moving — so that
     * the source can be the pad already on screen, whose tap moves nothing. We
     * own the pad notes here and deliberately never forward them (replaying one
     * would make the kit vouch a SECOND time on top of the note we just wrote,
     * re-arming a press it had already resolved), so the tap has to be said out
     * loud instead. Ignored by the canvas unless a modifier is held, so this is
     * safe to call on every live press. */
    if (S.hosted && typeof S.hosted.padTap === 'function') {
        try { S.hosted.padTap(hostedCtx()); S.dirty = true; }
        catch (e) { /* a bad hook must not cost the user their pad press */ }
    }

    /*
     * ⭐ A DIVED CANVAS THAT ASKED FOR PADS IS TOLD, and it is told LAST.
     *
     * The rule this closes: if davebox cannot do what a module does on stock,
     * davebox changes. On stock a canvas declaring `wantsPads` follows the pad
     * you hit, so a sample browser fills the pad under your finger; without
     * this it did not, here.
     *
     * ⚠⚠ AFTER the note is named below -- read that block first. We own the pad
     * notes and used to forward NONE of them, because a module that receives
     * one vouches for it, and a vouch landing after we have already named the
     * note finds it consumed, ARMS FORWARD, and is then claimed by whatever
     * note arrives next: a sequenced one, dragging focus to a pad nobody
     * touched.
     *
     * What makes forwarding safe now is the module's half of the same
     * contract: it READS focus before it vouches, and stays quiet when focus
     * has already moved. Naming the note first is therefore not merely the
     * better answer (measured: the vouch missed 2 of 16 presses against a 58 ms
     * window) -- it is what suppresses the second claim.
     *
     * ⚠ So ORDER IS LOAD-BEARING. Forward before the naming and the canvas
     * reads a stale focus, vouches, and we are back to the arming hazard. The
     * forward therefore sits at the END of this function, after both return
     * paths below have had their say.
     */
    /* ⭑ NAME the pad when the module lets us. We EMIT this note, so unlike the
     * module's own canvas we know exactly which element it is — and saying so
     * is deterministic where vouching is a race. MEASURED (2026-07-30): the
     * vouch路 missed 2 of 16 presses, a hit->change latency of 55ms against a
     * 58ms correlation window. Naming the note has no window to miss.
     * The module maps note -> element; we never send an index. */
    if (S.livePress.noteParam && note >= 0) {
        engineSet(S.slot, S.comp, S.livePress.noteParam, String(note));
        canvasPadDoorbell(padNote);
        return;
    }

    /* ⚠⚠ Fallback: the VOUCH, sent synchronously, breaking this file's "every
     * write is queued and drained in tick()" rule. That rule keeps STREAMS of
     * knob writes off the MIDI handler; this is one bounded write per press,
     * and deferring it is not merely slower but WRONG — queued for the tick it
     * landed at 27/32/41ms (matched) and 59ms (MISSED) against a 58ms window.
     * NOT the coalescing footgun in CLAUDE.md: that is host_module_set_param
     * sharing a channel with shadow_send_midi_to_dsp; this is shadow_set_param,
     * the chain-param SHM mailbox. The tick retry covers a dropped write. */
    if (!S.livePress.pressParam) { canvasPadDoorbell(padNote); return; }
    S.padVouch = !engineSet(S.slot, S.comp, S.livePress.pressParam, '1');
    canvasPadDoorbell(padNote);
}

/*
 * Tell a dived canvas that a finger landed on a pad.
 *
 * ⚠⚠ CALLED LAST, ALWAYS, and the order is load-bearing. We name the note (or
 * vouch) FIRST so the module's focus has already moved by the time the canvas
 * hears about it -- because a canvas that hears about a press reads focus and,
 * finding it unmoved, vouches itself. That second vouch would land after ours
 * has consumed the note, ARM FORWARD, and be claimed by whatever note arrived
 * next: a sequenced one, dragging focus to a pad nobody touched. This is the
 * hazard the old "we deliberately never forward them" note described, and
 * ordering is what removes it -- with the module's half, which is to read focus
 * before vouching and stay quiet when it has already moved.
 *
 * The note is the PHYSICAL pad (68..99), exactly what stock's shim publishes
 * under `pad_observe`, so a module written against stock needs no branch.
 */
function canvasPadDoorbell(padNote) {
    if (S.view !== VIEW_CANVAS || !canvasEditActive() || !canvasEditWantsPads()) return;
    if (!(padNote >= TRACK_PAD_BASE && padNote < TRACK_PAD_BASE + 32)) return;
    canvasEditOnMidi(0x90, padNote, 100);
    if (canvasEditTakeClose()) closeCanvasScreen();
    S.dirty = true;
}

/* Drain a spread bank re-read. `pollCursor` < 0 means idle. Deliberately does
 * NOT skip cells with pending writes the way pollValues does: this runs because
 * every alias cell now addresses a DIFFERENT element, so the local value is not
 * "optimistic and ahead of the engine", it belongs to another pad entirely. */
function drainForcedPoll() {
    if (S.pollCursor < 0) return;
    const bank = S.banks[S.bankIdx];
    if (!bank) { S.pollCursor = -1; return; }
    let done = 0;
    while (S.pollCursor < bank.cells.length && done < POLL_PER_TICK) {
        const cell = bank.cells[S.pollCursor++];
        if (!cell || !cell.key) continue;
        const raw = engineGet(S.slot, S.comp, cell.key);
        inferGuessedMeta(cell, raw);       /* a guessed range learns from the value */
        S.rawValues[cell.key] = raw;
        S.values[cell.key] = parseValue(cell, raw);
        done++;
    }
    if (S.pollCursor >= bank.cells.length) S.pollCursor = -1;
    if (done) S.dirty = true;
}

/* Where the module currently has its focus, or -1 if it won't say. ONE
 * get_param — cheap enough to poll with, unlike a whole bank re-read. */
function readLiveSelection() {
    const spec = S.livePress;
    if (!spec || !spec.selectParam) return -1;
    /* The wire value is in the MODULE's numbering (child_index_base; pads are
     * 1..16); zero-based here, like the page engine's childIndexFromWire. */
    const raw = parseInt(engineGet(S.slot, S.comp, spec.selectParam), 10);
    const idx = isFinite(raw) ? raw - (spec.indexBase | 0) : -1;
    const ok = (idx >= 0 && idx < spec.count) ? idx : -1;
    /* Remembered because the vouch is raised from the MIDI handler, where a
     * get_param silently returns null — so the baseline for "did focus move?"
     * has to be something we already know rather than a fresh read. */
    if (ok >= 0) S.padLastSeen = ok;
    return ok;
}

/* Follow the module to `idx`.
 *
 * The EDIT pages usually need nothing structural — a drum module binds its
 * cells to an ALIAS key the DSP redirects at the focused element (DR32's
 * "pad_") so the page re-points itself — but their VALUES now describe a
 * different pad, so the bank must be re-read. The MENU is the case that
 * genuinely needs the index: it walks the hierarchy with real `<prefix><n>_`
 * keys and has no alias to ride on, so without this the two screens disagree
 * about which pad is current. */
function followLiveSelection(idx) {
    const spec = S.livePress;
    if (!spec) return;
    S.pollCursor = 0;                       /* alias cells now mean another pad */
    hostedFocusMoved(spec);
    if (idx >= 0 && S.menuChild !== idx && S.menuKey === spec.levelKey) {
        S.menuChild = idx;
        refreshMenuRows();
    }
    S.dirty = true;
}

/* A hosted canvas caches its own param reads, so when focus moves it must be
 * told — otherwise every `<prefix>_*` cell keeps drawing the PREVIOUS element's
 * values until the kit's periodic full flush comes round, which reads on device
 * as "the screen takes ages to catch up after tapping a pad". (It did. That was
 * this function not existing.)
 *
 * ⭑ We invalidate rather than REPLAY the pad note into the overlay, and the
 * difference matters. Forwarding the note would make the kit write the vouch /
 * note key a SECOND time, on top of davebox's own authoritative write — and a
 * vouch arriving after the note already resolved focus re-arms the module for a
 * press that is over, which a later SEQUENCED note can then claim and yank
 * focus with. davebox emits the note, so it owns that signal; the kit only
 * needs to know its cache is stale.
 *
 * Scoped to the prefix on purpose: `master`, `send*_` and `kit` are still
 * perfectly good, and each needless re-read is a ~2.6 ms blocking round-trip.
 *
 * ⚠⚠ THE SELECT PARAM IS NOT IN THE PREFIX FAMILY — it is the key that DECIDES
 * the family, and it is named on its own terms (`ui_current_pad`, not
 * `pad_something`). Invalidating only `<prefix>_*` therefore refreshes every
 * cell and the sample name while the canvas keeps drawing the OLD INDEX from
 * cache: "settings and pad name update immediately, but the pad number lags"
 * (Josh, on device). The kit's own padFocusSettle force-drops this key before
 * re-reading it; doing the job from outside means doing that part too. */
function hostedFocusMoved(spec) {
    if (!S.hosted || !S.hostedCtx) return;
    const inv = S.hostedCtx.invalidate;     /* installed by the kit on first draw */
    if (typeof inv !== 'function') return;
    try {
        if (!spec || !spec.prefix) { inv(true); return; }  /* correct, just costlier */
        const drop = [spec.prefix + '_*'];
        if (spec.selectParam) drop.push(spec.selectParam);
        inv(drop);
    } catch (e) { /* a hosted cache that won't flush is not worth a crash */ }
}

/* ---- input ---- */

function onKnobTurn(knobIdx, delta) {
    const bank = S.banks[S.bankIdx];
    if (!bank) return;
    const cell = bank.cells[knobIdx];
    if (!cell || !cell.key) return;

    /* Sensitivity CLASS, not davebox's run-length acceleration: a sweep moves
     * fast, a dropdown costs travel, a toggle resists a brush. */
    S.knobAccum[knobIdx] += delta;
    const sens = cell.sens || 2;
    let steps = 0;
    while (S.knobAccum[knobIdx] >= sens) { steps++; S.knobAccum[knobIdx] -= sens; }
    while (S.knobAccum[knobIdx] <= -sens) { steps--; S.knobAccum[knobIdx] += sens; }

    S.touchedIdx = knobIdx;
    S.touchedTick = nowMs();
    S.turnedSinceTouch = true;
    S.dirty = true;
    if (!steps) return;

    const next = stepValue(cell, S.values[cell.key], steps);
    if (next === S.values[cell.key]) return;
    S.values[cell.key] = next;                   /* optimistic, drawn now */
    if (cell.reload) {
        /* A param that changes the param SET (the effect selector). Write it
         * SYNCHRONOUSLY and re-discover, so the labels, knob count and rows
         * follow the new selection live rather than only on re-entry.
         * Pending optimistic writes were edits to the OUTGOING selection's
         * params — runDiscovery resets S.values anyway, so drop them for this
         * component instead of landing them on the wrong effect. */
        S.pendingWrites = S.pendingWrites.filter(
            w => !(w.slot === S.slot && w.comp === S.comp));
        engineSet(S.slot, S.comp, cell.key, commitString(cell, next));
        runDiscovery();
        return;
    }
    queueWrite(cell.key, commitString(cell, next));
}

/* The enum picker's move: a divider row is a real row (the grid stays a grid)
 * but never a stop — same contract as pickStep. Clamped at both ends. */
function enumStep(p, delta) {
    const opts = p.options, n = opts.length;
    if (!n) return 0;
    const dir = delta > 0 ? 1 : -1;
    let i = p.sel;
    for (let k = 0; k < n; k++) {
        const j = i + dir;
        if (j < 0 || j >= n) return i;
        i = j;
        if (!(opts[i] && (opts[i].divider || opts[i].note))) return i;   /* dividers and notes are stepped over */
    }
    return p.sel;
}

function listMove(len, idx, delta) {
    if (!len) return 0;
    return Math.max(0, Math.min(len - 1, idx + (delta > 0 ? 1 : -1)));
}

/* Returns TRUE when the event was consumed. davebox keeps everything we don't
 * take — pads, steps and transport stay with the sequencer throughout. */
/* Offer an event to a hosted module's own canvas FIRST, and let it DECLINE.
 *
 * The kit consumes only what means something to it (an open picker, a
 * drill-down) and declines at rest — the same consume-only-when-meaningful rule
 * as the host's contextual Back. So davebox keeps every shell gesture it had:
 * jog click still opens presets / the module menu, because the kit hands the
 * click back when it has no use for it.
 *
 * ⚠ Getting this backwards is the failure Josh flagged: `canvas_takes_click` in
 * the HOST is unconditional, so a module declaring it would eat every click and
 * the shell menu would never open. Here the RETURN VALUE decides, not the
 * declaration.
 * ⚠ A module's own CONFIG.onMidi can still swallow the click before the kit
 * sees it. That is the module author's call to get right, and another reason
 * hosting is opt-in.
 *
 * Shift (49) and Mute (88) are deliberately NOT offered: davebox tracks them
 * for its own gestures and they must keep flowing regardless. */
/* Hand a knob-touch NOTE to a hosted canvas. Deliberately fire-and-forget: the
 * return value is ignored, because davebox still wants its own touch state and
 * a hosted canvas cannot meaningfully decline a touch. */
function hostedNote(status, d1, d2) {
    if (!S.hosted || S.view !== VIEW_EDIT) return;
    if (typeof S.hosted.onMidi !== 'function') return;
    try {
        S.hosted.onMidi(hostedCtx(), { data: [status, d1, d2] });
        S.dirty = true;
    } catch (e) {
        S.hosted = null;                 /* same one-strike rule as renderHosted */
        try { console.log('davebox: hosted canvas onMidi failed, adopting instead: ' + e); }
        catch (e2) { /* best-effort */ }
    }
}

/*
 * ⭐ A MODULE'S SCREEN GETS ITS ENCODERS ONE DETENT PER MESSAGE.
 *
 * The same shape difference the generated editor already corrects for (see
 * "ONE DETENT PER CALL" in soundOnCC): under stock the shadow UI hands a
 * module's canvas one CC per detent; a TOOL gets one batched CC per knob per
 * frame carrying that frame's whole detent count. A canvas written against
 * stock counts MESSAGES — "one genre per 24 detents" is 24 messages — so the
 * batched stream made a geared-down knob look dead (a whole sweep is a handful
 * of frames), and every other knob slow and uneven.
 *
 * ⚠ ON A BUDGET, because the batch exists for a reason: a canvas may do real
 * work per detent (Beat Bank re-reads ~20 values on every pattern change, and
 * a read is a few ms), and five of those stacked in one handler is a stall
 * long enough to drop a button release. So detents are handed over until
 * CANVAS_DETENT_BUDGET_MS has gone by, and the rest wait for the next ticks
 * (soundTick drains them) — every detent still counts, and a heavy handler
 * is spread out the way stock's one-message-per-detent stream spreads it. A
 * cheap handler never reaches the budget and sees the whole frame at once.
 *
 *   - a REVERSAL drops what is still waiting the other way;
 *   - the wait is capped (CANVAS_DETENT_BACKLOG_MAX), so a long spin over a
 *     slow handler cannot keep running on for seconds after the hand stops;
 *   - leaving the screen drops it.
 *
 * Knobs 1-8 and the jog are relative encoders; everything else (a button's
 * 127 / 0) goes through as it came.
 */
const CANVAS_DETENT_BUDGET_MS = 6;
const CANVAS_DETENT_BACKLOG_MAX = 48;
const canvasBacklog = new Map();          /* CC -> detents still owed, signed */
let canvasClock = function () { return Date.now(); };
export function soundCanvasClockForTest(fn) { canvasClock = fn || function () { return Date.now(); }; }
export function soundCanvasBacklogForTest() { return Array.from(canvasBacklog.entries()); }

/* Where a module screen's input goes right now, or null when none is up. */
function canvasSink() {
    if (S.view === VIEW_CANVAS && canvasEditActive())
        return function (d1, v) { canvasEditOnMidi(0xB0, d1, v); return true; };
    if (S.hosted && S.view === VIEW_EDIT)
        return function (d1, v) { return hostedTakes(d1, v); };
    return null;
}

/* Hand over what is owed on CC d1, inside the budget. At least one detent
 * goes every call, so a handler slower than the budget still advances.
 * Returns true if the screen took any of it. */
function canvasDrain(d1, sink, t0) {
    let owed = canvasBacklog.get(d1) | 0, took = false;
    while (owed !== 0) {
        const dir = owed > 0 ? 1 : -1;
        if (sink(d1, dir > 0 ? 1 : 127)) took = true;
        owed -= dir;
        if (canvasClock() - t0 >= CANVAS_DETENT_BUDGET_MS) break;
    }
    if (owed === 0) canvasBacklog.delete(d1); else canvasBacklog.set(d1, owed);
    return took;
}

/* One CC for a module's screen. Returns true if the screen took it. */
function canvasSend(d1, d2, decodeDelta) {
    const sink = canvasSink();
    if (!sink) return false;
    const encoder = d1 === 14 || (d1 >= 71 && d1 <= 78);
    const n = encoder ? decodeDelta(d2) : 0;
    if (!encoder || n === 0) return sink(d1, d2);
    let owed = canvasBacklog.get(d1) | 0;
    if (owed !== 0 && (owed > 0) !== (n > 0)) owed = 0;          /* a reversal */
    owed = Math.max(-CANVAS_DETENT_BACKLOG_MAX, Math.min(CANVAS_DETENT_BACKLOG_MAX, owed + n));
    canvasBacklog.set(d1, owed);
    const took = canvasDrain(d1, sink, canvasClock());
    /* A hosted screen that DECLINED the knob gets no more of it: the CC is
     * dAVEBOx's own, whole, on this pass. */
    if (!took) canvasBacklog.delete(d1);
    return took;
}

/* Once per tick: more of what is owed, or nothing is owed any more because
 * the screen has gone. */
function canvasDrainTick() {
    if (!canvasBacklog.size) return;
    const sink = canvasSink();
    if (!sink) { canvasBacklog.clear(); return; }
    const t0 = canvasClock();
    for (const d1 of Array.from(canvasBacklog.keys())) {
        canvasDrain(d1, sink, t0);
        if (canvasClock() - t0 >= CANVAS_DETENT_BUDGET_MS) break;
    }
    S.dirty = true;
}

function hostedTakes(d1, d2) {
    if (!S.hosted || S.view !== VIEW_EDIT) return false;
    /* Shift, Mute — and the VOLUME knob (2026-09-04): Shift+Volume is the
     * active track's level EVERYWHERE, and a hosted canvas that answers true
     * to every CC would eat it in the editor alone. Pinned by
     * test_shift_volume_everywhere. */
    if (d1 === 49 || d1 === 88 || d1 === 79) return false;
    /* Note/Session (50) and Shift+Record (86) are davebox's from EVERYWHERE in
     * track view (Josh, 2026-09-05): the instrument shortcut and step record
     * must work from inside a hosted editor too. */
    if (d1 === 50 || (d1 === 86 && GS.shiftHeld)) return false;
    if (typeof S.hosted.onMidi !== 'function') return false;
    try {
        return S.hosted.onMidi(hostedCtx(), { data: [0xB0, d1, d2] }) === true;
    } catch (e) {
        S.hosted = null;                 /* same one-strike rule as renderHosted */
        try { console.log('davebox: hosted canvas onMidi failed, adopting instead: ' + e); }
        catch (e2) { /* best-effort */ }
        return false;
    }
}

/* Unassign all eight macros on a track. Mirrors knobLegRemove's teardown for
 * every knob — the store, the assignment mirror, the CHAIN store (knob_N_clear),
 * and every per-knob cache, because a stale cell would draw a macro that no
 * longer exists. Persisted once at the end rather than eight times. */
/* ⚠⚠ TWO SCOPES, AND THEY CAN DISAGREE. The store is addressed by the track the
 * confirm was OPENED on; the screen caches and the chain slot belong to whatever
 * is SHOWING NOW. Nothing stops the user pressing a track button while the
 * dialog is up, and the first cut of this mixed the two: it cleared track A's
 * store while sending the eight `knob_N_clear` writes to track B's slot — so B
 * lost its chain assignments and A's came BACK on the next merge, because the
 * chain store still held them and a chain-store assignment wins (macroMigrateTick).
 *
 * So: the store and the CHAIN writes use the captured track/slot, and the screen
 * caches are touched only when that track is still the one on screen.
 * ⚠ `slot < 0` means "was not chain-addressable when opened" (a bus, or a
 * non-Schwung route) — captured at OPEN time, because S.bus can change after. */
function macroClearAllForTrack(t, slot) {
    if (t < 0 || !GS.trackMacros[t]) return 0;
    const onScreen = (S.track === t);
    let n = 0;
    for (let i = 0; i < NUM_KNOBS; i++) {
        if (GS.trackMacros[t][i]) n++;
        GS.trackMacros[t][i] = null;
        if (slot >= 0) queueChainWrite('knob_' + (i + 1) + '_clear', '1', slot);
        if (onScreen) {
            S.knobAsn[i] = asnFromMacro(null);
            S.macCells[i] = null;    S.macVals[i] = null;
            S.macLegCells[i] = null; S.macLegVals[i] = null;
            S.knobAccum[i] = 0;      S.macLastDir[i] = 0;
        }
    }
    writeSidecar();
    S.dirty = true;
    return n;
}

/* OPEN the confirm. One owner, because the gesture arrives by TWO routes and the
 * capture has to be identical on both:
 *   · sound mode steering (the latched MACROS card) → soundOnCC's jog-click branch
 *   · the RESTING MACROS overview → ui_input_cc's Delete+jog arm, because there
 *     only the eight knobs reach sound mode; the jog click is davebox's.
 * The first cut only had the first route, so the gesture did nothing on the
 * overview — the more likely place to use it.
 * Returns false when there is no track to act on, so the caller can fall through. */
export function macroClearConfirmOpen() {
    /* The GLOBAL page: the same dialog, marked for the global store. No chain
     * slot — the global store is mirrored nowhere. */
    if (S.active && S.gmac) {
        GS.confirmMacroClear = true;
        GS.confirmMacroClearSel = 1;
        GS.confirmMacroClearGlobal = true;
        GS.confirmMacroClearTrack = -1;
        GS.confirmMacroClearSlot = -1;
        S.deleteHeld = false;      /* see below: the release will never reach us */
        S.dirty = true;
        return true;
    }
    if (!S.active || S.track < 0) return false;
    GS.confirmMacroClear = true;
    GS.confirmMacroClearSel = 1;   /* Cancel is the default — destructive */
    GS.confirmMacroClearTrack = S.track;
    /* Captured at OPEN, not at commit: S.bus and the route can change while the
     * dialog is up. -1 = not chain-addressable. */
    GS.confirmMacroClearSlot = (!S.bus && GS.trackRoute[S.track] === 0) ? S.slot : -1;
    /* ⚠⚠ RELEASE THE MODIFIER OURSELVES. ui_sound's `S.deleteHeld` is cleared only
     * by the RELEASE — which will never arrive, because the flag we just raised
     * makes `soundModeCovered()` true and ui.js stops routing CCs here. Left
     * latched, every later knob touch in sound mode would clear that parameter's
     * automation. The gesture is finished; drop it. */
    S.deleteHeld = false;
    S.dirty = true;
    return true;
}

/* The confirm's answer, owned here because the macro store is. Called from
 * ui_input_cc — see the banner at soundOnCC for why the handler cannot live in
 * this file's CC path. `ok` false is Cancel: clear the flags, touch nothing. */
export function macroClearConfirmAnswer(ok) {
    const t = GS.confirmMacroClearTrack, slot = GS.confirmMacroClearSlot;
    const global = !!GS.confirmMacroClearGlobal;
    macroClearConfirmReset();
    if (!ok) return;
    if (global) {
        /* Undoable the same way: a copy of the eight mappings is the whole
         * before-image (no chain mirror to re-point). */
        const before = GS.globalMacros.slice();
        const n = globalMacroClearAll();
        if (n) {
            markJsUndo('macros',
                function () { globalMacroRestore(before); },
                function () { globalMacroClearAll(); }, 'g');
        }
        showActionPopup('GLOBAL MACROS', n ? 'CLEARED' : 'NONE SET');
        return;
    }
    /* ⭐ UNDOABLE (Josh, 2026-09-13: "it should be undoable"). The store is the
     * OWNER — the chain slot's knob_N_* keys are a mirror of it (macroMirrorToChain)
     * — so the before-image is a copy of the eight mappings, and restoring means
     * putting them back and re-mirroring through the SAME path that writes them.
     * ⚠ A JS unit, not a DSP one: none of this is in a clip, so Undo must NOT send
     * `undo_restore` or it would revert an unrelated older edit. See markJsUndo. */
    const before = (GS.trackMacros[t] || []).slice();
    const n = macroClearAllForTrack(t, slot);
    if (n) {
        markJsUndo('macros',
            function () { macroRestoreForTrack(t, slot, before); },
            function () { macroClearAllForTrack(t, slot); }, t);
    }
    showActionPopup('MACROS', n ? 'CLEARED' : 'NONE SET');
}

/* Put a captured set of eight mappings back, and re-mirror each to the chain so the
 * next merge does not undo the undo (a chain-store assignment wins — macroMigrateTick).
 * The screen caches are refreshed only when that track is still the one showing, for
 * the same reason macroClearAllForTrack guards them. */
function macroRestoreForTrack(t, slot, before) {
    if (t < 0 || !before) return;
    if (!GS.trackMacros[t]) GS.trackMacros[t] = new Array(NUM_KNOBS).fill(null);
    const onScreen = (S.track === t);
    for (let i = 0; i < NUM_KNOBS; i++) {
        const mp = before[i] || null;
        GS.trackMacros[t][i] = mp;
        if (slot >= 0) {
            /* Re-point the chain store, or clear it for a knob that was unassigned
             * before the clear — mirroring null is what macroMirrorToChain does. */
            macroMirrorToChainFor(i, mp, slot);
        }
        if (onScreen) {
            S.knobAsn[i] = asnFromMacro(macroLeg0(mp));
            S.macCells[i] = null;    S.macVals[i] = null;
            S.macLegCells[i] = null; S.macLegVals[i] = null;
            S.knobAccum[i] = 0;      S.macLastDir[i] = 0;
        }
    }
    writeSidecar();
    S.dirty = true;
}

/* ⚠⚠ TEARDOWN. This flag draws OVER everything (soundModeCovered), so anything
 * that leaves the screen it belongs to must drop it or the dialog is painted on
 * top of an unrelated view with nothing able to dismiss it. ui_input_cc has
 * THREE parallel teardown lists plus soundExit — all four call this. */
/* The GLOBAL store's clear and its undo. The screen caches are dropped only
 * while the global page is the one showing, as macroClearAllForTrack guards a
 * track's. */
function globalMacroDropCaches() {
    if (!S.gmac) return;
    for (let i = 0; i < NUM_KNOBS; i++) {
        S.knobAsn[i] = asnFromMacro(macroLeg0(GS.globalMacros[i]));
        S.macCells[i] = null;    S.macVals[i] = null;
        S.macLegCells[i] = null; S.macLegVals[i] = null;
        S.knobAccum[i] = 0;      S.macLastDir[i] = 0;
    }
}
function globalMacroClearAll() {
    let n = 0;
    for (let i = 0; i < NUM_KNOBS; i++) { if (GS.globalMacros[i]) n++; GS.globalMacros[i] = null; }
    globalMacroDropCaches();
    writeSidecar();
    S.dirty = true;
    return n;
}
function globalMacroRestore(before) {
    if (!before) return;
    for (let i = 0; i < NUM_KNOBS; i++) GS.globalMacros[i] = before[i] || null;
    globalMacroDropCaches();
    writeSidecar();
    S.dirty = true;
}
export function macroClearConfirmReset() {
    GS.confirmMacroClear = false;
    GS.confirmMacroClearGlobal = false;
    GS.confirmMacroClearSel = 1;   /* Cancel is the default — destructive */
    GS.confirmMacroClearTrack = -1;
    GS.confirmMacroClearSlot = -1;
}

/* A MACRO's touch is an automation gesture, exactly as an editor knob's:
 * Delete + touch clears, Mute + touch switches off and on (and marks the Mute a
 * modifier), and the touch itself opens and closes the gesture the drain and
 * the override-resume ride on. A TRACK macro and a GLOBAL one alike: each leg
 * on its own track's playing clip.
 *
 * ⭑ EVERY LEG, not just the target: a mapped knob's automation IS its legs'
 * lanes (Josh's ruling A, 2026-09-05), and a gesture that reached only leg 0
 * would look like the clear had half-failed. One undo unit and one popup,
 * however many lanes and tracks it reached. */
function macroTouch(k, on) {
    const mp = macroMapping(k);
    const lanes = macroLanes(k, mp);
    const latch = S.pbShiftTurned;                     /* Shift + turn keeps the bend */
    S.pbShiftTurned = false;
    const had = on ? lanes.filter(l => automationStateFor(l.t, l.c, l.target)) : EMPTY_LEGS;
    if (had.length && S.deleteHeld) {
        automationCheckpointClips(had.map(l => [l.t, l.c]));
        for (const l of had) automationClearKey(l.t, l.c, l.target, false);
        showActionPopup('AUTOMATION', 'CLEARED');
    } else if (on && S.muteHeld && !S.deleteHeld) {
        GS.muteUsedAsModifier = true;
        /* One reading for the whole knob: any active lane makes it "off", and
         * only when none is does it turn them all back on. Toggling each would
         * swap legs that disagree. */
        const active = had.filter(l => automationStateFor(l.t, l.c, l.target).active);
        const turn = active.length ? active : had;
        if (turn.length) {
            automationCheckpointClips(turn.map(l => [l.t, l.c]));
            for (const l of turn) automationToggleActive(l.t, l.c, l.target, false);
            showActionPopup('AUTOMATION', active.length ? 'OFF' : 'ON');
        }
    }
    macroGrouped(k, mp, () => {
        for (const l of lanes) {
            const pb = l.leg.kind === 'midi' && l.leg.target === 'pb';
            if (pb && on) GS.pbSpring[l.t] = null;      /* the hand takes over */
            if (pb && !on && pbRelease(l.t, latch)) continue;   /* the spring ends the gesture */
            automationParamTouch(l.t, l.c, l.slot, l.fullKey, on);
        }
    });
    if (on) return;
    if (S.gLevelDirty) { S.gLevelDirty = false; host_autosave_kick(); }   /* as the Session mixer saves its strips */
    if (macroLegs(mp).some(l => l.kind === 'level')) flushLevelSave();
    if (S.midiValsDirty || S.macDirty) { S.midiValsDirty = false; S.macDirty = false; writeSidecar(); }
}

/* Shift, Mute and Delete, tracked HERE and not read off davebox's state: the
 * `S` in this file is sound mode's own object, so `S.muteHeld` was silently
 * undefined and the bypass gesture never fired. Never consumed: davebox keeps
 * its own copy for everything outside sound mode. Mute and Delete paint the
 * rings (what Mute / Delete + touch would act on), so the last one's release
 * hands them back.
 *
 * ⭑ ui.js calls this for a page AT REST too (soundResting): there only the
 * knobs and their touches are sound mode's, and without the modifiers a
 * Mute + touch or Delete + touch on a resting MACROS page did nothing. */
export function soundTrackModifier(d1, d2) {
    const held = d2 >= 64;
    if (d1 === 49) {
        if (held !== S.shiftHeld) { S.shiftHeld = held; S.dirty = true; }
        return true;
    }
    if (d1 === 88) {
        S.muteHeld = held;
        if (!S.muteHeld && !S.deleteHeld && S.autoLedPaint) { S.autoLedPaint = false; paramPagesRepaintKnobs(); }
        return true;
    }
    if (d1 === 119) { ppTrackDeleteLatch(held); return true; }
    return false;
}

export function soundOnCC(d1, d2, decodeDelta) {
    if (!S.active) return false;
    /* ⚠⚠ THE MACROS-CLEAR CONFIRM IS **NOT** HANDLED HERE, AND THAT IS THE WHOLE
     * POINT. It was, for one commit, and the result was a screen nothing on the
     * device could dismiss:
     *
     *   ui.js:655   const _soundSteers = soundActive() && !soundModeCovered() …
     *
     * The confirm is registered in `soundModeCovered()` so it can DRAW over this
     * bank — which is the same predicate that stops sound mode steering input. So
     * a handler placed in `soundOnCC` becomes unreachable at the exact moment its
     * flag goes up. Every sibling confirm (confirmXpose, confirmBake)
     * lives in ui_input_cc.mjs for this reason; ours is beside them now.
     *
     * ⚠ A JS test that calls `soundOnCC` DIRECTLY cannot see this, because it
     * bypasses the gate in ui.js. The test enters through onMidiMessageInternal.
     * → [[wired-is-not-reachable]] */

    /* A hosted module screen gets its encoders ONE DETENT PER MESSAGE, as under
     * stock, on a budget (canvasSend). */
    if (S.hosted && S.view === VIEW_EDIT && canvasSend(d1, d2, decodeDelta)) { S.dirty = true; return true; }

    /*
     * ⭐ A DIVED CANVAS OWNS THE INPUT, because it owns the screen.
     *
     * Unlike a HOSTED canvas -- which shares VIEW_EDIT with davebox's own bank
     * and must decline what it does not use -- this one is alone on the panel.
     * An unclaimed jog turn would walk davebox's bank cycle UNDERNEATH a screen
     * the user cannot see changing, and they would come back out somewhere else
     * entirely.
     *
     * ⚠ The global escapes stay davebox's, the same list hostedTakes keeps:
     * Shift (49), Mute (88), Volume (79) so Shift+Volume is the track level
     * EVERYWHERE, Note/Session (50) and Shift+Record (86). Back (51) is handled
     * below, because the MODULE gets first refusal on it.
     */
    /*
     * ⭐⭐ SHIFT+JOG IS THE ESCAPE HATCH, and it is never the module's.
     *
     * ⚠⚠ THE HOST'S COPY DOES NOT COVER US. Stock handles this in shadow_ui's
     * canvas steal block, gated on `view === VIEWS.CANVAS` -- the HIERARCHY
     * EDITOR's canvas. dAVEBOx's canvas is its own VIEW_CANVAS in this file, so
     * that branch never fires here and Shift+jog was simply forwarded to the
     * module like any other CC. Josh, from the device: "on dbxhost shift+wheel
     * doesn't exit the browser."
     *
     * Every other half of this contract was ported and this one was not,
     * because it is the only piece whose host implementation is keyed on a view
     * dAVEBOx does not use. A port that copies members will miss it; only using
     * the screen finds it.
     *
     * Closes and does NOT consume the turn: execution falls through to
     * davebox's own jog handling below, so the gesture that gets you out also
     * moves you on -- the same behaviour stock has.
     */
    /*
     * ⭐ A MODULE'S CHAIN SCREEN gets what stock gives it: every CC but Back.
     * dAVEBOx keeps the same few the canvas screen keeps — Volume, Note/
     * Session, Play, Record — because the sequencer is still running under
     * it. Shift and Mute go to the module AND on to dAVEBOx (Shift+Volume is
     * the track level everywhere; the module reads Mute for its own gestures).
     * Shift+jog leaves, as on the canvas.
     */
    if (S.view === VIEW_CHAIN && chainUiActive()) {
        if (d1 === 14 && GS.shiftHeld && d2 !== 0) {
            /* Closes and does NOT consume, as on the canvas: the turn goes on
             * to dAVEBOx, so the gesture that gets you out also moves you on. */
            closeChainScreen();
        } else if (d1 !== 79 && d1 !== 50 && d1 !== 51 && d1 !== 85 && d1 !== 86) {
            chainUiMidi(0xB0, d1, d2);
            chainAfterInput();
            if (d1 !== 49 && d1 !== 88) return true;
        }
    } else
    if (S.view === VIEW_CANVAS && canvasEditActive() &&
        d1 === 14 && GS.shiftHeld && d2 !== 0) {
        closeCanvasScreen();
        /* no return: the turn belongs to whatever is underneath now */
    } else
    /* ⚠ Play (85) and Record (86) are the TRANSPORT, and sound mode never
     * takes the transport (ui.js: sound mode claims knobs, jog and Back "and
     * nothing else"). dAVEBOx is overtake-mode, so a CC kept here never reaches
     * Move either: with a canvas up, Play and Record did nothing at all. */
    if (S.view === VIEW_CANVAS && canvasEditActive() &&
        d1 !== 49 && d1 !== 88 && d1 !== 79 && d1 !== 50 && d1 !== 51 &&
        d1 !== 85 && d1 !== 86) {
        canvasSend(d1, d2, decodeDelta);
        if (canvasEditTakeClose()) closeCanvasScreen();
        S.dirty = true;
        return true;
    }


    /* ⚠ AFTER the hosted check and BEFORE davebox's own handling, but the two
     * modifier CCs below are read FIRST and always fall through: the binding
     * asks davebox for Shift and Mute through ctx (precision mode, and
     * Mute+touch = reset to default), so swallowing them here would leave both
     * gestures dead inside the editor while davebox lost track of them too. */
    if (ppLaneLocked()) {
        /* no paging (under a hold the jog TURN is the hold's already —
         * heldStepJog, ahead of sound mode — but a pin has no hold), and no
         * click into the editor's menu */
        if (d1 === 14 || d1 === 3) return true;
        if (d1 >= 71 && d1 <= 78 && d1 - 71 !== ppFocusKnob) {          /* not the lane's knob */
            ppOnlyUntil = GS.clockMs + PP_ONLY_MS; S.dirty = true;
            return true;
        }
    }
    if (ppOn && d1 !== 49 && d1 !== 88) {
        /* ⭐⭐ ONE DETENT PER CALL — feed the editor what STOCK feeds it.
         *
         * ⚠⚠ THE SHAPES DIFFER, AND THAT IS THE WHOLE BUG. The shim hands the
         * shadow UI encoder CCs ONE DETENT AT A TIME. A TOOL gets one batched
         * message per knob per frame carrying that frame's WHOLE detent count —
         * davebox's own knob code says so in as many words, and the probe caught
         * a single message reading d2=46. Handing that straight to the shared
         * engine is giving stock's code an input shape stock never produces.
         *
         * So davebox expands the batch instead of the engine learning about it.
         * The engine then sees exactly the stream it sees under stock, and the
         * feel is identical BY CONSTRUCTION rather than by tuning — no second
         * knob law to keep in step, and nothing to re-tune when upstream
         * retunes theirs. (Josh: "why not just do it the way stock does it?")
         *
         * ⚠ Deliberately NOT fixed in knob_engine: making it scale by the
         * magnitude would look equivalent and is not. Its acceleration reads the
         * GAP BETWEEN CALLS, so one fat call and N thin ones are different
         * inputs to it however the amount is scaled — and the divisor
         * accumulator (int params, ENUM_DELTA_DIV) is written per detent too.
         *
         * ⚠ CAPPED. decodeDelta only spans ±63, and a runaway loop here is a
         * frozen UI on a device where that means no audio controls. */
        if (d1 >= 71 && d1 <= 78) {
            const n = decodeDelta(d2);
            if (n === 0) return false;
            const unit = n > 0 ? 1 : 127;            /* +1 / -1, re-encoded */
            const count = Math.min(Math.abs(n), 63);
            let took = false;
            for (let i = 0; i < count; i++) {
                if (handleParamPagesMidi([0xB0, d1, unit])) took = true;
            }
            if (took) { S.dirty = true; return true; }
            return false;
        }
        /* ⚠⚠ BACK IS SPLIT DELIBERATELY, and getting it wrong broke a shipped
         * gesture the first time I tried.
         *
         * The editor treats Back as one-layer-at-a-time: close the picker, then
         * step out of an entered menu, THEN leave the view. The first two are
         * its own layers and it must own them. The third is not its decision
         * here — davebox knows where leaving the editor goes, including the
         * gesture retrace ("a gesture-entered editor returns to where the
         * gesture was pressed"), which the editor's own exit would bypass by
         * going straight to chrome.returnView.
         *
         * So: hand Back to the editor ONLY while it has a layer to close. When
         * it has none, davebox's own Back runs, on the RELEASE, as it always
         * has. Anything else either loses the retrace or acts twice.
         *
         * ⚠ And Back is decided on opposite EDGES by the two — the editor on the
         * press, davebox on the release — so a press the editor took must have
         * its release swallowed, or one tap does both. */
        /* Smooth/Stepped LEFT the editor (spec §2, 2026-09-03): it is an
         * operation on the AUTOMATION bank's list now, so the knob-touch +
         * jog-click here is the editor's own click again. */
        if (d1 === 51) {
            if (d2 >= 64 && ppHasLayer()) {
                handleParamPagesMidi([0xB0, d1, d2]);
                ppAteBackPress = true;
                /* ...and the HOLD still counts (Josh, device pass 2026-09-30:
                 * hold Back "doesn't take you out from click-in menu pages and
                 * it should"). The editor steps out a layer on the press; held
                 * past the threshold, checkBackHold backs out to the overview,
                 * whose soundExit clears ppAteBackPress. */
                GS.backPressTick = nowMs();
                GS.backHoldFired = false;
                S.dirty = true;
                return true;
            }
            /* No layer: fall through to davebox's own Back below. */
        } else if (d1 === 50 || (d1 === 86 && GS.shiftHeld)) {
            /* Note/Session and Shift+Record stay davebox's inside the editor
             * (Josh, 2026-09-05: the shortcut and step record work from
             * everywhere in track view) — never offered to the binding. */
            return false;
        } else if (d1 === 14 && GS.shiftHeld && !S.busLevelEditing && !soundIsGlobal()) {
            /* ⭑ Shift+jog in the EDITOR = SWITCH TRACK, the editor following
             * (Josh, 2026-09-05: "shift + scroll in a module editor doesn't
             * change tracks and land on the next track's instrument editor
             * like it should"). The grid used to take this chord for its own
             * section jump; declining it here hands it to davebox's jog
             * handler, whose switch FOLLOWS into the new track's editor (item
             * 20). Sections stay reachable by the plain jog's page walk. */
            return false;
        } else if (d1 === 56 || d1 === 60 || d1 === 119) {
            /* The edit trio: the module's while its claim holds (see
             * ppEditRoute), else they fall out of this chain to davebox's own
             * handling -- Delete's modifier tracking below, Undo and Copy in
             * ui_input_cc. Never the generic forward: the binding would take
             * them for an unclaiming module too. */
            if (ppEditRoute(d1, d2)) {
                /* ⚠ The module's page took Delete for its pad-clear gesture,
                 * but Delete + knob touch is still davebox's AUTOMATION clear
                 * (a user report: on DR32 the touch said "pick a target" and
                 * cleared nothing). Both readings live on one hold, so sound
                 * mode's OWN latch follows the button either way — davebox's
                 * (GS) does not, or a pad pick would also hit its Delete+pad. */
                if (d1 === 119) ppTrackDeleteLatch(d2 >= 64);
                S.dirty = true;
                return true;
            }
        } else if (handleParamPagesMidi([0xB0, d1, d2])) {
            S.dirty = true;
            return true;
        }
    }

    if (soundTrackModifier(d1, d2)) return false;      /* davebox also tracks it */

    if (d1 === 79) {                                   /* master knob */
        /* SHIFT+volume only (2026-08-24): plain turns never arrive — ui.js
         * drops them and Move's native main output acts. In the TRACK flavour
         * the screen's level IS the active track's volume (chain slot level,
         * or a Move bus's strip Volume — volTarget decides), so consuming here
         * keeps the on-screen rows, the readout and the save flush in step.
         * A GLOBAL bus screen (Master/Send FX) has no track on it: decline,
         * and the track-volume handler in ui_input_cc acts on the active
         * track exactly as it does outside sound mode. */
        if (!S.shiftHeld) return false;
        if (soundIsGlobal() || S.gmac) return false;     /* no track level on a session screen */
        const delta = decodeDelta(d2);
        if (delta) onVolumeTurn(delta);
        return true;
    }

    if (d1 >= 71 && d1 <= 78) {                        /* knobs 1-8 */
        /* ⚠⚠ THE WAVE EDITOR OWNS ALL EIGHT KNOBS, and it must — falling through
         * does NOT hand the knob back to the module.
         *
         * By the time this screen is up, `openParamEditor` has already called
         * exitParamPages() and cleared ppOn, so the module's own knob row is
         * TORN DOWN. What is actually underneath is `levelsActive()`, which is
         * true on any view that is not VIEW_EDIT — so an unclaimed encoder went
         * to `onLevelTurn` and moved the TRACK'S CHAIN LEVEL, silently, on a
         * screen showing a waveform. A single-marker module (no view_group,
         * exactly the shape docs/MODULES.md documents) has no claimed knobs at
         * all, so that was every one of K1-K7 on the commonest declaration.
         *
         * `wavEditOnKnob` still returns false for an unclaimed knob — the role
         * table is the right place to decide what a knob DOES — but the view
         * decides who the event belongs to, and it belongs here. */
        if (S.view === VIEW_WAV) {
            const delta = decodeDelta(d2);
            if (delta) wavEditOnKnob(d1 - 71, delta, S.shiftHeld);
            S.dirty = true;
            return true;
        }
        if (S.view === VIEW_EDIT) {
            const delta = decodeDelta(d2);
            if (delta) onKnobTurn(d1 - 71, delta);
            return true;
        }
        /* Help is a page to READ: the knobs do nothing. Unclaimed they would
         * fall to levelsActive() and move the track's level unseen (the trap
         * the wave editor's note above describes). */
        if (S.view === VIEW_HELP) return true;
        /* On the MACROS page (and its assign screens) the knobs are THE
         * MACROS (spec §2); on every other non-editor screen of a track they
         * are THE LEVELS. The two predicates are exclusive by construction
         * (levelsActive excludes macrosActive). K6-K8 on the levels, and an
         * unassigned macro, are swallowed. */
        if (macrosActive()) {
            const delta = decodeDelta(d2);
            if (delta) macroTurn(d1 - 71, delta);
            return true;
        }
        if (midiMixActive()) {
            const delta = decodeDelta(d2);
            if (delta) onMidiMixTurn(d1 - 71, delta);
            return true;
        }
        if (levelsActive()) {
            const delta = decodeDelta(d2);
            const li = levelIdxForKnob(d1 - 71);
            if (delta && li >= 0 && levelPageSpec(li)) onLevelTurn(li, delta);
            return true;
        }
        return true;
    }

    if (d1 === 14 && S.view === VIEW_WAV) {            /* jog moves the marker */
        const delta = decodeDelta(d2);
        if (wavEditOnJog(delta, S.shiftHeld)) { S.dirty = true; return true; }
        return true;
    }

    if (d1 === 14) {                                   /* jog turn */
        /* ⭑⭑ THE PROMPT IS A BANK, so the jog WALKS (Josh, 2026-08-28). Sound
         * mode is fully active here — it owns the knobs and the HUD — but it
         * must DECLINE the turn, or the one bank you can never leave by turning
         * the jog is the bank whose whole job is being a door. Declining hands
         * the CC back to davebox's own handler, which walks the cycle and, with
         * Shift, switches track — both without a second copy here.
         * ⚠ The block below ends in an unconditional `return true`, so without
         * this the prompt would swallow every turn. */
        /* ...except MIX, whose two pages the jog turns (the levels, the
         * channel strip — Josh, 2026-11-15: "second page of mix"); Shift + jog
         * still switches track. */
        if (!S.shiftHeld && soundMixJog(decodeDelta(d2))) return true;
        if (isCardView(S.view)) return false;
        /* ---- Shift+jog = SWITCH TRACK, in the menu only ----
         *
         * Declining the CC is the whole implementation: davebox's own jog
         * handler already steps the active track on Shift+jog, and tick already
         * follows a track change across flavours (ui_tick: Schwung retargets,
         * Move re-enters the bus flavour, EXT closes). So the gesture means the
         * same thing here as everywhere else without a second copy of either.
         *
         * The global menu does exactly this — `S.globalMenuOpen && !S.shiftHeld`
         * — so it too falls through to the track switch and rebuilds for the new
         * track. Same shape, so the two screens cannot drift apart.
         *
         * (Since 2026-09-05 the EDITOR declines it too — see the pp branch
         * above — so Shift+jog switches tracks from the grid as well, the
         * editor following. Level editing is still excluded: mid-edit the jog
         * belongs to the value in hand.)
         *
         * ⚠ And not on a GLOBAL bus (Master/Send FX): those are entered from the
         * session FX list, not from a track, so there is no track to step. That
         * is also why tick's follow is gated on !soundIsGlobal(). */
        if (S.shiftHeld && (S.view === VIEW_BLOCKS || S.view === VIEW_EDIT || S.view === VIEW_NOEDITOR) &&
                !S.busLevelEditing && !soundIsGlobal()) {
            return false;                              /* davebox steps the track (the editor too, 2026-09-05) */
        }
        if (S.view === VIEW_NOEDITOR) return true;     /* nothing to scroll on the message */
        const delta = decodeDelta(d2);
        if (!delta) return true;
        if (S.view === VIEW_BUSES) {
            /* This list is also the session's FX BANK — the one past the last
             * mixer mode on the jog. So a left turn that cannot move the cursor
             * any further up leaves it the way it was entered: back onto the
             * mixer, exactly as the track flavour's top row steps back onto the
             * clip banks. Only the LIST does this; inside a bus the top edge
             * stays a clamp, same as inside a module's editor. */
            const _nextBus = listMove(FX_BUSES.length, S.busIdx, delta);
            if (_nextBus === S.busIdx && delta < 0 && S.enterSession) {
                soundExit();
                forceRedraw();
                return true;
            }
            S.busIdx = _nextBus;
            /* Each turn re-opens the display window, as a mixer mode change
             * does — without this the list would fall back to the overview
             * mid-scroll, 2s after entry, with the cursor still moving. */
            if (S.enterSession) armBankDisplay();
        } else if (S.view === VIEW_BLOCKS && S.cfgRowEditing) {
            cfgRowStep(delta);
        } else if (S.view === VIEW_BLOCKS && S.busLevelEditing) {
            busLevelStep(delta);
        } else if (S.view === VIEW_BLOCKS && S.instrEditing) {
            const opts = instrOptions(GS.trackRoute, S.track, GS.nativeMode);
            const cur = opts.indexOf(S.instrSel);
            /* Clamp, never wrap (Josh, 2026-08-23) — the Instrument list is a
             * settings value like any other. */
            S.instrSel = opts[Math.max(0, Math.min(opts.length - 1, cur + (delta > 0 ? 1 : -1)))];
        } else if (S.view === VIEW_BLOCKS) {
            const next = pickStep(delta);
            /* ⚠ THE TOP EDGE IS A CLAMP NOW (Josh, 2026-09-01: "when in
             * sound+config MENU, scrolling past the top should no longer jump
             * to the previous card. that menu is now exited by pressing back,
             * which lands you on the sound+config card"). The 08-26 top-edge
             * walk-out — soundExit({landOn: origin}) + re-arming the window +
             * re-opening the picker — is retired with the picker itself: the
             * jog walks banks directly OUTSIDE the menu, and Back is the one
             * way out of it (VIEW_BLOCKS -> VIEW_PROMPT, the card). */
            S.pickRow = next;
            /* Each turn re-opens the display window, as a bank change does on
             * the clip banks — without this the screen would fall back mid-
             * scroll, 2s after entry, while the cursor is still moving. */
            if (!soundIsGlobal() && !S.enterSession) armBankDisplay();
        } else if (S.view === VIEW_MODBUS) {
            /* Drawn from the cache, so moving the cursor costs no round trip.
             * listMove is the shared clamp every other list here uses. */
            const n = ModBus.modBusRows(S.modBus, engineModuleAbbrev).length;
            if (n > 0) S.modBusIdx = listMove(n, S.modBusIdx, delta);
        } else if (S.view === VIEW_MODBUS_GROUP) {
            const row = modBusCurRow();
            if (S.modBusConfirm) {
                S.modBusConfirmIdx = Math.max(0, Math.min(1, S.modBusConfirmIdx + delta));
            } else if (S.modBusEditing && row) {
                /* A send rides the jog in place. SEND_LEVEL_STEP, not 1: a
                 * detent per unit makes a full sweep 127 turns, which is the
                 * step the model already chose for exactly this row. */
                const items = ModBus.modBusActionItems(row);
                const it = items[S.modBusActIdx];
                if (it && it.type === 'int') {
                    const cur = ModBus.modBusSendValueForRow(row, it.id);
                    ModBus.modBusSetSend(S.modBus, S.slot, S.modBusGroup,
                                         it.id === 'send2' ? 2 : 1,
                                         cur + delta * ModBus.SEND_LEVEL_STEP);
                    /* Optimistic, so the row moves on the first detent rather
                     * than a round trip later — the engine is the authority and
                     * the next refresh reconciles. */
                    const b = modBusCur();
                    if (b && b.sends) {
                        const at = it.id === 'send2' ? 1 : 0;
                        b.sends[at] = Math.max(0, Math.min(ModBus.SEND_LEVEL_MAX,
                            cur + delta * ModBus.SEND_LEVEL_STEP));
                    }
                }
            } else if (row) {
                S.modBusActIdx = listMove(ModBus.modBusActionItems(row).length,
                                          S.modBusActIdx, delta);
            }
        } else if (S.view === VIEW_MODBUS_VOICES) {
            const n = ModBus.modBusVoiceRows(S.modBus, S.modBusGroup).length;
            if (n > 0) S.modBusVoiceIdx = listMove(n, S.modBusVoiceIdx, delta);
        } else if (S.view === VIEW_MODBUS_CHAIN) {
            const n = ModBus.modBusChainRows(S.modBus, S.modBusGroup).length;
            if (n > 0) S.modBusChainIdx = listMove(n, S.modBusChainIdx, delta);
        } else if (S.view === VIEW_SLOTCFG) {
            slotCfgStep(delta);
        } else if (S.view === VIEW_KNOBS) {
            S.knobIdx = listMove(NUM_KNOBS, S.knobIdx, delta);
        } else if (S.view === VIEW_KNOBLEGS) {
            const rows = knobLegRows();
            /* While a Lo/Hi row is being EDITED the jog is the value, not the
             * cursor — the slot-settings idiom, so nothing new to learn. */
            if (S.knobLegEditing && rows[S.knobLegRow] && rows[S.knobLegRow].kind === 'travel') {
                if (delta) knobLegTravelToggle(rows[S.knobLegRow]);
            }
            else if (S.knobLegEditing) knobLegRangeTurn(rows[S.knobLegRow], delta);
            else S.knobLegRow = listMove(rows.length, S.knobLegRow, delta);
        } else if (S.view === VIEW_GMAC_SCOPE) {
            S.gmScopeIdx = listMove(S.gmScopeRows.length, S.gmScopeIdx, delta);
        } else if (S.view === VIEW_KNOB_TARGET) {
            S.knobTargetIdx = listMove(S.knobTargets.length, S.knobTargetIdx, delta);
        } else if (S.view === VIEW_ENUM) {
            if (S.enumPick) S.enumPick.sel = enumStep(S.enumPick, delta);
        } else if (S.view === VIEW_KNOB_PARAM) {
            S.knobParamIdx = listMove(S.knobParams.length, S.knobParamIdx, delta);
        } else if (S.view === VIEW_LFO) {
            const items = lfoItems();
            if (S.lfoEditing) lfoAdjust(items[S.lfoIdx], delta);
            else S.lfoIdx = listMove(items.length, S.lfoIdx, delta);
        } else if (S.view === VIEW_LFO_TARGET) {
            S.lfoCompIdx = listMove(S.lfoComps.length, S.lfoCompIdx, delta);
        } else if (S.view === VIEW_LFO_PARAM) {
            S.lfoParamIdx = listMove(S.lfoParams.length, S.lfoParamIdx, delta);
        } else if (S.view === VIEW_PATCHES) {
            if (S.patchConfirm) {
                S.patchConfirmIdx = listMove(2, S.patchConfirmIdx, delta);
            } else {
                S.patchIdx = listMove(S.patchNames.length + 2, S.patchIdx, delta);
                S.patchMsg = '';
            }
        } else if (S.view === VIEW_BROWSE) {
            S.browseIdx = listMove(S.browseList.length, S.browseIdx, delta);
        } else if (S.view === VIEW_PRESET_SRC) {
            S.presetSrcIdx = listMove(S.srcRows.length, S.presetSrcIdx, delta);
        } else if (S.view === VIEW_PRESET_LIST) {
            if (S.confirmDel) {
                S.confirmIdx = listMove(2, S.confirmIdx, delta);
            } else {
                const next = listMove(S.userPresets.length + 1, S.userIdx, delta);
                if (next !== S.userIdx) {
                    S.userIdx = next;
                    /* Audition the highlighted row after a beat. The save row
                     * has no sound of its own, so landing there puts the
                     * original back rather than leaving the last preview up. */
                    S.previewIdx = (next === SAVE_ROW) ? -1 : next;
                    S.previewAt = nowMs() + PREVIEW_DELAY_MS;
                    S.presetMsg = '';
                }
            }
        } else if (S.view === VIEW_MENU) {
            menuStep(delta);
        } else if (S.view === VIEW_HELP) {
            helpJog(delta);
        } else if (S.view === VIEW_FILE) {
            moveFilepathBrowserSelection(S.fileState, delta > 0 ? 1 : -1);
            armFilepathPreview(S.fileState);
        } else if (S.view === VIEW_PRESET_BAKED) {
            if (S.bakedScan < 0) {
                const next = listMove(S.bakedCount, S.bakedIdx, delta);
                if (next !== S.bakedIdx) {
                    S.bakedIdx = next;
                    S.previewIdx = next;
                    S.previewAt = nowMs() + PREVIEW_DELAY_MS;
                    S.presetMsg = '';
                }
            }
        } else if (S.banks.length) {
            if (S.shiftHeld && S.sections.length > 1) {
                const cur = activeSection(S.sections, S.bankIdx);
                const next = listMove(S.sections.length, cur, delta);
                S.bankIdx = S.sections[next].bank;
            } else {
                S.bankIdx = listMove(S.banks.length, S.bankIdx, delta);
            }
            S.touchedIdx = -1;
            /* A bank change re-reads up to 8 params. Cheap next tick, not from
             * here — a fast jog spin would otherwise fire a burst of blocking
             * SHM round-trips straight through the sequencer's MIDI path. */
            S.needsPoll = true;
        }
        S.dirty = true;
        return true;
    }

    if (d1 === 3 && d2 >= 64) {                        /* jog click */
        /* ⭐ DELETE + CLICK = RESET THIS BANK'S PARAMS (Josh's 2026-09-12 model,
         * slice 3). ⚠ The distinction that matters, and I had it wrong once:
         * *"sound mode isn't a bank. SOUND + CONFIG IS. i never specd resetting
         * the sound menu params. this was only ever about bank params."*
         *
         * So the gesture fires exactly where the eight knobs ARE this bank's —
         * which is what `levelsActive()` already means (every sound-mode screen
         * except the module editor). Inside the EDITOR the knobs belong to the
         * module, not the bank, so it must not fire there; the same click keeps
         * its existing meaning.
         *
         * dAVEBOx's own Delete+jog arm cannot do this: `resetBankParams` returns
         * null for banks 11/13 because their params live here. Consuming the CC
         * (return true) is what keeps the two from both acting.
         *
         * ⓘ NOT a MIDI track's SOUND + CONFIG card. Its params (MIDI_MIX_SPECS —
         * Expression/Pan/Mod/Sustain, Program, Bank MSB/LSB) declare NO default
         * values, so there is nothing to reset them TO. `levelsActive()` already
         * excludes a MIDI track; stated so the omission reads as a reason.
         * ⓘ MACROS (bank 13) is not here yet — a macro's default is its LEG's
         * default, and the four leg kinds (level/bank/chain/midi) do not all
         * declare one. See the implementation plan. */
        /* ⭐ MACROS bank: Delete + click CLEARS EVERY MACRO ASSIGNMENT on the
         * track, after asking (Josh, 2026-09-13).
         * ⚠⚠ This REPLACES the 2026-09-12 model's row for MACROS — which said
         * "values → defaults, assignments unchanged". It is now the opposite, and
         * only the assignments. The old reading is gone, not layered under this.
         * ⚠ The values are NOT reset and the targets' AUTOMATION is left alone: a
         * macro IS its target, so those lanes belong to parameters that still
         * exist and are still reachable without the macro. */
        if (S.deleteHeld && macrosActive() && macroClearConfirmOpen()) return true;
        /* ⚠ DELETE + CLICK IN THE MENU (or any list opened from it) DOES
         * NOTHING — consumed here (Josh, 2026-10-01: *"if you delete+click
         * anywhere in the track menu it falls down to the bank and resets it."*).
         * The reset below is the BANK's, so it fires only on the bank's own card;
         * in a list the click is "open this row", which Delete does not mean, and
         * declining it let dAVEBOx's Delete+jog reset the bank underneath. The
         * module EDITOR keeps its click (its knobs are the module's). Either
         * Delete latch counts: a Delete pressed before sound mode took the
         * surface is only in davebox's. */
        if ((S.deleteHeld || GS.deleteHeld) && S.view !== VIEW_EDIT && !isCardView(S.view)) {
            S.dirty = true;
            return true;
        }
        if (S.deleteHeld && levelsActive()) {
            const _t = S.track, _c = effectiveClip(_t);
            let _cleared = false;
            /* ⭐ UNDOABLE (Josh, 2026-09-13). The level VALUES live in the audio
             * engine — no clip snapshot reaches them — so they are restored by
             * replaying them through the same cache + pending-bit path the knob uses.
             * ⚠ WHICH MECHANISM depends on what this gesture did: clearing automation
             * books a DSP checkpoint, so then the values must ride it as a PATCH (a
             * pure JS unit would short-circuit and the automation would never come
             * back). With nothing automated there is no DSP unit, so a pure JS unit
             * is both necessary and sufficient. Hence the branch after the loop. */
            const _lvlBefore = S.levelVals.slice();
            const _lvlSlot = S.slot;
            /* the levels ON THE PAGE on screen (MIX page 1: the four; page 2:
             * the channel strip) — a bank reset resets the bank you are on */
            const _onPage = (i) => { const m = levelPageSpec(i); return (m && (m.page | 0) === mixPageNow()) ? m : null; };
            for (let i = 0; i < LEVEL_KNOB_SPECS.length; i++) {
                const m = _onPage(i);
                if (!m) continue;
                if (S.levelVals[i] !== m.def) {
                    /* Same bookkeeping as onLevelTurn: the cache, the pending
                     * bit the tick flushes to the engine, and the save. What it
                     * deliberately does NOT do is call automationParamEdit —
                     * a reset must CLEAR the lane, not record a move into it. */
                    S.levelVals[i] = m.def;
                    S.levelPending |= (1 << i);
                    S.levelDirtySave = true;
                }
                /* ⚠⚠ ONE UNDO CHECKPOINT FOR THE WHOLE GESTURE. `automationClearKey`
                 * queues its own unless told not to, so the loop was booking up to
                 * FOUR — the user would press Undo four times to get their
                 * automation back, through states nobody created. Only the first
                 * clear takes one; the rest ride it. (The CLIP arm's
                 * automationClearBanksQueued already books none.) */
                if (automationClearKey(_t, _c, S.slot + ':' + levelFullKey(i), !_cleared)) _cleared = true;
            }
            /* ⚠ Same stranded-snapshot bug as the AUTOMATION bank: automationClearKey
             * books exactly one checkpoint for the gesture, but nothing raised the
             * undo flag, so Undo said "NOTHING TO UNDO". Only when a lane was really
             * cleared — otherwise Undo would revert an unrelated older edit.
             * ⓘ This makes the AUTOMATION half undoable. The level VALUES live in the
             * engine, outside any snapshot, and are a separate piece of work. */
            const _restoreLevels = function () { levelApplyValues(_lvlSlot, _lvlBefore); };
            const _resetLevels = function () {
                const after = _lvlBefore.slice();
                for (let i = 0; i < LEVEL_KNOB_SPECS.length; i++) {
                    const m = _onPage(i);
                    if (m) after[i] = m.def;
                }
                levelApplyValues(_lvlSlot, after);
            };
            /* ⚠ Only claim an undo unit if something actually MOVED. A second reset
             * on an already-default bank changes nothing, and claiming a unit for it
             * would discard a previous, real one and offer "UNDO" for a no-op. */
            let _lvlMoved = false;
            for (let i = 0; i < LEVEL_KNOB_SPECS.length; i++)
                if (_onPage(i) && S.levelVals[i] !== _lvlBefore[i]) _lvlMoved = true;
            if (_cleared) {
                /* A DSP checkpoint exists (the automation clear booked it), so the
                 * values ride it rather than replacing it. noteUndoUnit FIRST — it
                 * clears any pending patch. */
                noteUndoUnit();
                markJsUndoPatch('sound', _restoreLevels, _resetLevels);
            } else if (_lvlMoved) {
                markJsUndo('sound', _restoreLevels, _resetLevels);
            }
            showActionPopup(BANKS[BANK_SOUND].name, 'RESET');
            if (_cleared) S.macDirty = true;
            S.dirty = true;
            return true;
        }
        /* Mute + click = bypass the focused block, the same gesture the host's
         * chain editor uses, so the reflex carries over. Works from the picker
         * (the block under the cursor) and from inside a block's editor (the
         * one you're in). Toggled optimistically and queued, because this runs
         * in the MIDI handler. */
        if (S.muteHeld && S.view === VIEW_BLOCKS) {
            /* ⚠⚠ Tell DAVEBOX the Mute was a MODIFIER, on its own state object.
             * Swallowing the click here is not enough: davebox acts on the Mute
             * RELEASE (`d1 === MoveMute && d2 === 0`), and that handler fires
             * unless muteUsedAsModifier is set. So Mute+click bypassed the block
             * AND muted the track — Josh, 2026-08-26: "falls through to track
             * mute instead of only bypassing the focused effect."
             *
             * ⚠ It must be GS, not S. The `S` in this file is sound mode's own
             * object; setting the flag on it would be silently inert, which is
             * the exact mistake that broke this same gesture once before (see the
             * muteHeld tracking note above). Set OUTSIDE the row check: the
             * modifier was used the moment the gesture was claimed, even if the
             * row was empty and nothing was bypassed — otherwise a click on a
             * blank row still mutes the track. */
            GS.muteUsedAsModifier = true;
            const r = S.pickRows[S.pickRow];
            if (r && r.kind === 'block' && r.name) {   /* empty = nothing to bypass */
                r.bypassed = r.bypassed ? 0 : 1;
                queueWrite('bypassed', String(r.bypassed), r.comp, rowSlot(r.comp));
                S.presetMsg = r.bypassed ? 'BYPASSED' : 'ACTIVE';
                S.dirty = true;
            }
            return true;
        }
        /* MIX has no door since 2026-09-26 (Josh: "take the click to enter the
         * menu off of sound+config"), except under a touched Send A / Send B
         * knob: that send's effects (Josh, 2026-10-01). */
        if (soundCardClick()) return true;
        if (S.view === VIEW_NOEDITOR) { soundShowMenu(); return true; }   /* the click means what Back means here */
        /* ⭑ SHIFT+CLICK OPENS THE FILE BROWSER for the sample this marker is a
         * position IN — the route this screen took away. Before it existed, a
         * click on a marker dived to the bank editor, which is where the
         * browser lives; pointing that dive at a waveform removed the only way
         * to CHANGE the sample ("no way to browse kits or samples", from the
         * device). Same grammar as the Instrument row: click enters, Shift+click
         * picks. */
        if (S.view === VIEW_WAV && S.shiftHeld) {
            const fileKey = wavEditFileKey();
            const bare = fileKey ? (ppBare(fileKey) || fileKey) : null;
            /* ⚠ The browser wants a davebox CELL (label, fileRoot, fileFilter,
             * fileStartPath), not the raw chain_param — makeCell is what turns
             * one into the other, and the names differ on both sides
             * (`root` -> `fileRoot`). Handing it the raw declaration would open
             * a browser rooted at undefined. */
            /* ⚠⚠ NOT `S.cpMap[bare]`. cpMap holds chain_params ONLY, and a
             * module is free to declare its file inline on a level instead —
             * DR32 does, so its file key is not in cpMap and never was, and
             * this branch fell through to the silent return below. Shift+click
             * did nothing on the one module the gesture was written for.
             * `authoritativeMeta` is the lookup the menu already uses: cpMap
             * first, then the levels, then the repeated-element template. */
            const decl = bare ? authoritativeMeta(bare, S.cpMap, S.levels) : null;
            const cell = decl ? makeCell(bare, decl) : null;
            if (bare && cell && cell.kind === 'file') {
                /*
                 * ⚠⚠ DEFERRED TO TICK, and this is the doctrine the rest of
                 * this file already follows (openChainPatches' comment states
                 * it, and davebox's OWN file row queues `{t:'file'}` rather
                 * than opening inline). Opening here would run a BLOCKING
                 * engine read AND a `readdir` inside the MIDI CC handler. A
                 * blocked tick tail-drops the 64-slot input ring, and the
                 * event most likely to be lost is a note RELEASE — which
                 * sticks forever, in Move and in the slot synth both.
                 *
                 * What stays here is only the decision, which is pure: the
                 * lookup and makeCell read state we already hold and touch no
                 * device.
                 */
                S.pendingAction = { t: 'wavfile', bare, cell, fileKey };
                S.dirty = true;
                return true;
            }
            /* No linked file to browse: say nothing and stay put rather than
             * dropping the user somewhere they did not ask for. */
            return true;
        }
        /* Click leaves too, as the host's does: on this screen there is nothing
         * to confirm — every edit already landed — so the two exits are the
         * same exit rather than one of them being a commit. */
        if (S.view === VIEW_WAV) {
            wavEditClose();
            wavErrand = false;
            ppSuppressOnce = false; ppDivedOut = false;
            S.view = VIEW_EDIT; S.dirty = true;
            return true;
        }
        if (S.view === VIEW_ENUM) {
            /* Shift+click FILES the generator under the cursor into the list
             * in play, instead of choosing it. Same split the block picker
             * makes -- the modifier buys the rarer, structural action -- and it
             * keeps the whole feature on the ONE screen a user picks an
             * instrument in, with no second screen to find.
             *
             * Only the instrument picker carries generator rows, so a shift
             * click in any other enum picker falls through to the ordinary
             * commit rather than doing nothing. */
            if (S.shiftHeld && instrPickerToggleList()) return true;
            /*
             * The filter row cycles IN PLACE and must not go through
             * closeEnumPicker.
             *
             * ⚠ Ordering, not preference: closeEnumPicker calls commit(sel)
             * and THEN sets S.enumPick = null. A cycle handled inside the
             * commit reopens the picker, and that trailing null tears the
             * fresh one down -- the screen just closes. Caught by
             * test_instr_lists.mjs driving the real click; every source pin
             * was green. Same shape as text_entry calling onConfirm and then
             * closeTextEntry() unconditionally.
             */
            if (instrPickerCycleList()) return true;
            /*
             * The Lists MENU's rows act in place too, and for the same reason:
             * they reopen the Instrument picker, and closeEnumPicker's trailing
             * `S.enumPick = null` would tear the fresh one down. Handled here,
             * ahead of the close, exactly as the filter row is.
             */
            if (listMembershipClick()) return true;
            if (confirmOverlayClick()) return true;
            if (listMenuClick()) return true;
            closeEnumPicker(true); return true;
        }
        if (S.view === VIEW_SLOTCFG) {
            const row = S.slotRows[S.slotCfgIdx];
            if (row && row.sub) {
                /* Native sub-editor. Opening reads params — tick only. */
                S.pendingAction = { t: row.sub, lfo: row.lfo | 0 };
            } else if (row && soundEnumPickable(row.opts)) {
                /* ⭑ An enum of more than two opens the PICKER (the spec's law).
                 * `fmt` is what the row's own value column shows, so the list
                 * reads exactly like the value it is replacing — Keys / Drums /
                 * Conduct, not 0 / 1 / 2.
                 * ⚠ `commitOnClick` rows (Mode CONVERTS the track) are safe
                 * here: the commit runs on the picker's click, once, which is
                 * the same edge the old flow committed on. */
                const idx = row.opts.indexOf(S.slotCfgVals[S.slotCfgIdx]);
                openEnumPicker(row.label, row.opts.map(v => String(row.fmt(v))),
                               idx < 0 ? 0 : idx,
                               (i) => {
                                   S.slotCfgVals[S.slotCfgIdx] = row.opts[i];
                                   if (row.set) row.set(row.opts[i]);
                                   S.slotCfgDirty = true;
                               });
            } else if (row && row.commitOnClick && S.slotCfgEditing) {
                /* Closing the edit IS the commit. */
                S.slotCfgEditing = false;
                if (row.set) row.set(S.slotCfgVals[S.slotCfgIdx]);
            } else {
                S.slotCfgEditing = !S.slotCfgEditing;
            }
        }
        else if (S.view === VIEW_KNOBS) {
            /* ⭑ THE DOOR RULE, Josh's own from 09-04 (the Instrument row): a
             * knob with a choice already made is ENTERED — its legs and their
             * ranges — while an empty one goes straight to choosing, which
             * keeps first assignment exactly as long as it has always been. */
            if (macroLegs(macroMapping(S.knobIdx)).length) openKnobLegs();
            else { S.knobLegIdx = -1; S.pendingAction = { t: 'knobtarget' }; }   /* probes components — tick only */
        }
        else if (S.view === VIEW_KNOBLEGS) {
            const rows = knobLegRows(), row = rows[S.knobLegRow];
            if (!row) { /* nothing */ }
            else if (row.kind === 'add') { S.knobLegIdx = -1; if (S.gmac) queueGmacScope(VIEW_KNOBLEGS); else S.pendingAction = { t: 'knobtarget' }; }
            else if (row.kind === 'leg') {
                /* Shift+click REMOVES the leg; a plain click re-points it,
                 * keeping its range (a range belongs to the knob's shape, not
                 * to whichever parameter is on the other end of it). */
                if (S.shiftHeld) knobLegRemove(row.leg);
                else { S.knobLegIdx = row.leg; if (S.gmac) queueGmacScope(VIEW_KNOBLEGS); else S.pendingAction = { t: 'knobtarget' }; }
            }
            else if (row && row.kind === 'travel') knobLegTravelToggle(row);
            else S.knobLegEditing = !S.knobLegEditing;
        }
        else if (S.view === VIEW_GMAC_SCOPE) gmacScopeClick();
        else if (S.view === VIEW_KNOB_TARGET) {
            const t = S.knobTargets[S.knobTargetIdx];
            if (t && !t.id) commitKnobAssignment('', '');      /* (None) = clear */
            else if (t) S.pendingAction = { t: 'knobparam', target: t.id };
        }
        else if (S.view === VIEW_KNOB_PARAM) {
            const p = S.knobParams[S.knobParamIdx];
            if (p && S.knobPickFor) commitAutoLane(S.knobTarget, p.key);
            else if (p) commitKnobAssignment(S.knobTarget, p.key);
        }
        else if (S.view === VIEW_LFO) {
            const item = lfoItems()[S.lfoIdx];
            if (item && item.type === 'action') S.pendingAction = { t: 'lfotarget' };
            else if (item && item.type === 'enum' && soundEnumPickable(item.options)) {
                /* Shape and the sync divisions are the long lists here; Enabled,
                 * Mode, Sync and Retrigger are two-state and keep the toggle. */
                const cur = lfoRawIndex(item);
                openEnumPicker(item.label, item.options.slice(), cur,
                               (i) => lfoSetIndex(item, i));
            }
            else S.lfoEditing = !S.lfoEditing;
        }
        else if (S.view === VIEW_LFO_TARGET) {
            const c = S.lfoComps[S.lfoCompIdx];
            if (c && c.key === '__clear__') commitLfoTarget('', '');
            else if (c && (c.key === 'lfo1' || c.key === 'lfo2')) openLfoParams(c.key);
            else if (c) S.pendingAction = { t: 'lfoparam', comp: c.key };
        }
        else if (S.view === VIEW_LFO_PARAM) {
            const c = S.lfoComps[S.lfoCompIdx];
            const p = S.lfoParams[S.lfoParamIdx];
            if (c && p) commitLfoTarget(c.key, p.key);
        }
        else if (S.view === VIEW_BUSES) {
            S.pendingAction = { t: 'bus', bus: FX_BUSES[S.busIdx], door: { kind: 'session' } };
        }
        else if (S.view === VIEW_BLOCKS && S.pickRows[S.pickRow] &&
                 S.pickRows[S.pickRow].kind === 'trackto') {
            if (!S.instrEditing) {
                /* ⭐ A CONDUCTOR IS NOT A DEAD END ANY MORE (2026-09-19). This row
                 * used to decline every gesture on a Conductor, because it named
                 * only a DESTINATION and a Conductor has none. It names the TYPE
                 * too now — which makes it the only way BACK OUT of Conductor, so
                 * refusing to open the picker would strand the track.
                 * ⚠ Shift+click opens the picker (choose something else); a plain
                 * click has nothing to enter, since a Conductor plays nothing. */
                if (GS.trackPadMode[S.track] === PMC) {
                    if (GS.shiftHeld || S.shiftHeld) { S.pickFromMenu = true; openInstrPicker(); }
                    S.dirty = true;
                }
                /* AUDIO: the click enters WAVE, the sample's editor (as a
                 * click enters an instrument's); Shift+click picks something else. */
                else if (padSampled(GS.trackPadMode[S.track])) {
                    if (GS.shiftHeld || S.shiftHeld) { S.pickFromMenu = true; openInstrPicker(); }
                    else { const _at = S.track; soundExit(); openWave(_at); }
                    S.dirty = true;
                }
                else {
                    /* ⭑ THE DOOR (Josh, 2026-09-04): once an instrument is
                     * chosen, a click ENTERS it — a Schwung generator's editor,
                     * Move's own editor through co-run — and Shift+click opens
                     * the PICKER to change it. The Generator row used to carry
                     * exactly this grammar; the Instrument row inherits it with
                     * the row. A MIDI channel or a followed track has nothing to
                     * enter, so the plain click is a NO-OP there (Josh: "for
                     * consistency" — click never picks once a choice is made).
                     * The exceptions are a Schwung track with no generator yet
                     * and a track set to None: nothing is chosen, so the click
                     * is the picker (Josh, 2026-09-26: None "Open the picker" —
                     * its hint band already said CLK EDIT while the click did
                     * nothing). */
                    const route = GS.trackRoute[S.track];
                    const gen = route === 0 ? (S.pickRows[S.pickRow].gen || '') : '';
                    if (S.shiftHeld || (route === 0 && !gen)) { S.pickFromMenu = true; openInstrPicker(); }
                    else if (route === 0) S.pendingAction = { t: 'open', comp: 'synth' };
                    else if (route === 1) S.coRunRequest = S.bus ? S.bus.track : S.track;
                    /* route 2: nothing to enter, nothing happens */
                }
            } else {
                S.instrEditing = false;
                commitInstrChoice();
            }
            S.dirty = true;
            return true;
        }
        else if (S.view === VIEW_BLOCKS && S.pickRows[S.pickRow] &&
                 S.pickRows[S.pickRow].kind === 'buslevel') {
            const _r = S.pickRows[S.pickRow];
            /* ⭐ SHIFT+CLICK A SEND = ITS FX MENU (Josh, 2026-09-10). The row
             * sets how much of THIS track goes to that send; Shift+click walks
             * to what the send DOES with it. Plain click still edits the level,
             * so the gesture adds a door without spending one.
             * ⚠ Only the sends: Volume/Pan/Mute/Solo have nothing behind them,
             * and a bus this track cannot address (no send buses on this host)
             * has no row here at all — capSends gates the row itself. */
            const _sendBus = (_r.spec.key === 'send_a' || _r.spec.key === 'send_b')
                ? FX_BUSES.find(b => b.id === (_r.spec.key === 'send_a' ? 'sendA' : 'sendB'))
                : null;
            if (S.shiftHeld && _sendBus) {
                S.pendingAction = { t: 'bus', bus: _sendBus,
                                    door: { kind: 'track', slot: S.slot, bus: S.bus,
                                            block: S.blockIdx, row: S.pickRow } };
            } else if (_r.spec.toggle) {
                /* A 0/1 value has nothing to scrub, so the click IS the edit.
                 * Written as an int: the host parses these with atoi, and a
                 * "1.000" in the set's meta file would read as a level. */
                _r.val = _r.val ? 0 : 1;
                S.busLevelDirty = true;
                if (_r.spec.slot) queueSlotCfgWrite(_r.spec.key, _r.val, true);
                else queueWrite(_r.spec.key, String(_r.val), _r.spec.comp);
                /* Solo is shared host-side (one group across slots and buses),
                 * so other rows' cached state may be stale — re-read on the
                 * tick, where the readback traffic belongs. */
                if (_r.spec.key === 'soloed') S.pendingAction = { t: 'names' };
            } else {
                S.busLevelEditing = !S.busLevelEditing;
            }
        }
        else if (S.view === VIEW_BLOCKS && S.pickRows[S.pickRow] &&
                 S.pickRows[S.pickRow].kind === 'settings') {
            S.pendingAction = { t: 'slotcfg', which: 'sound' };  /* reads the slot — tick only */
        }
        else if (S.view === VIEW_BLOCKS && S.pickRows[S.pickRow] &&
                 S.pickRows[S.pickRow].kind === 'cfg') {
            /* Click takes the jog, click gives it back — the same two-state
             * grammar a bus level row has, and what these rows had on the
             * settings screen they came from. */
            const spec = S.pickRows[S.pickRow].spec;
            if (spec.action) {
                /* A one-shot row (Export to MIDI): the click runs it and the
                 * row never takes the jog. It only ARMS — get_param answers
                 * null in here; the tick does the work. */
                spec.action();
            } else if (cfgRowLive()) {
                const preview = S.cfgRowPreview;
                S.cfgRowEditing = false;
                S.cfgRowPreview = null;
                S.cfgRowKey = null;
                /* ⭐ THE COMMIT. Only here does a commit-on-click row apply, and
                 * only if it actually moved — `Mode` raises a conversion confirm,
                 * so clicking a row you scrolled back to its starting value must
                 * ask nothing. */
                if (spec.commitOnClick && preview !== null && preview !== spec.get()) spec.set(preview);
            } else {
                S.cfgRowEditing = true;
                S.cfgRowKey = spec.key;
                S.cfgRowPreview = spec.commitOnClick ? spec.get() : null;
            }
            S.dirty = true;
        }
        else if (S.view === VIEW_BLOCKS && S.pickRows[S.pickRow] &&
                 S.pickRows[S.pickRow].kind === 'patches') {
            S.pendingAction = { t: 'patchlist' };   /* store listing — tick only */
        }
        else if (S.view === VIEW_MODBUS) {
            const rows = ModBus.modBusRows(S.modBus, engineModuleAbbrev);
            const r = rows[S.modBusIdx];
            if (r && r.kind === 'new') {
                /* Create, then re-read: the engine assigns the index (the
                 * lowest FREE one, which is a hole before it is the tail), so
                 * believing a local guess would name the wrong bus on the very
                 * next screen. Write and refresh are both tick work. */
                S.pendingAction = { t: 'modbuscreate' };
            } else if (r && r.kind === 'bus') {
                S.modBusGroup = r.index;
                S.modBusActIdx = 0;
                S.modBusEditing = false;
                S.modBusConfirm = null;
                S.view = VIEW_MODBUS_GROUP;
                S.dirty = true;
            }
        }
        else if (S.view === VIEW_MODBUS_GROUP) {
            const row = modBusCurRow();
            if (S.modBusConfirm) {
                const del = S.modBusConfirmIdx === 1;
                S.modBusConfirm = null;
                if (del) S.pendingAction = { t: 'modbusdelete', group: S.modBusGroup };
                else S.dirty = true;
            } else if (row) {
                const it = ModBus.modBusActionItems(row)[S.modBusActIdx];
                if (!it) { /* nothing */ }
                else if (it.type === 'int') S.modBusEditing = !S.modBusEditing;
                else if (it.id === 'voices') {
                    S.modBusVoiceIdx = 0;
                    S.view = VIEW_MODBUS_VOICES; S.dirty = true;
                }
                else if (it.id === 'rename') {
                    openTextEntry({
                        title: 'RENAME',
                        initialText: row.name,
                        onConfirm: (txt) => {
                            ModBus.modBusRename(S.modBus, S.slot, S.modBusGroup, txt);
                            const b = modBusCur();
                            if (b) b.name = String(txt);
                            S.dirty = true;
                        },
                        onCancel: () => { S.dirty = true; },
                    });
                }
                else if (it.id === 'delete') {
                    S.modBusConfirm = { t: 'delete' };
                    S.modBusConfirmIdx = 0;
                    S.dirty = true;
                }
                else if (it.id === 'chain') {
                    S.modBusChainIdx = 0;
                    S.view = VIEW_MODBUS_CHAIN; S.dirty = true;
                }
            }
        }
        else if (S.view === VIEW_MODBUS_CHAIN) {
            const rows = ModBus.modBusChainRows(S.modBus, S.modBusGroup);
            const c = rows[S.modBusChainIdx];
            if (c) {
                const key = ModBus.modBusInsertKey(S.modBusGroup,
                    c.kind === 'add' ? rows.length - 1 : c.index);
                /* The key IS the DSP prefix, so the ordinary block path serves a
                 * bus insert unchanged: openBlock reads `<key>:module` and the
                 * editor reads `<key>:ui_hierarchy`, both of which chain_bus.c
                 * answers. Queued — discovery reads, so it is tick work. */
                if (!key) { /* out of range: do nothing rather than guess */ }
                else if (c.kind === 'add' || !c.module) {
                    S.pendingAction = { t: 'modbusadd', comp: key };
                } else if (S.shiftHeld) {
                    S.pendingAction = { t: 'modbusadd', comp: key };   /* change */
                } else {
                    S.pendingAction = { t: 'open', comp: key };
                }
            }
        }
        else if (S.view === VIEW_MODBUS_VOICES) {
            const rows = ModBus.modBusVoiceRows(S.modBus, S.modBusGroup);
            const r = rows[S.modBusVoiceIdx];
            /* The write is 1 or 2 round trips (the old owner gives the voice up
             * first), then a re-read: the orphan count and every row's owner
             * are derived, so guessing them locally would drift. */
            if (r) S.pendingAction = { t: 'modbusvoice', group: S.modBusGroup, id: r.id };
        }
        else if (S.view === VIEW_BLOCKS && S.pickRows[S.pickRow] &&
                 S.pickRows[S.pickRow].kind === 'modbus') {
            /* Reads the slot's bus config — TICK ONLY. A get_param from an
             * input callback silently returns null (davebox/CLAUDE.md), and a
             * null here is indistinguishable from "this slot has no buses". */
            S.pendingAction = { t: 'modbus' };
        }
        else if (S.view === VIEW_PATCHES) {
            if (S.patchConfirm) {
                const c = S.patchConfirm;
                S.patchConfirm = null;
                if (S.patchConfirmIdx === 1) {
                    S.pendingAction = (c.t === 'delete')
                        ? { t: 'patchdel', index: c.index }
                        : { t: 'patchsavedo', name: c.name, overwrite: c.index };
                }
            } else if (S.patchIdx === 0) {
                S.pendingAction = { t: 'patchsave' };
            } else if (S.patchIdx === 1) {
                S.pendingAction = { t: 'patchsaveas' };
            } else {
                const index = S.patchIdx - 2;
                if (S.patchNames[index] !== undefined) {
                    if (S.shiftHeld) {
                        /* Shift+click deletes — same modifier grammar as the
                         * user-preset list. */
                        S.patchConfirm = { t: 'delete', index, name: S.patchNames[index] };
                        S.patchConfirmIdx = 0;
                    } else {
                        S.pendingAction = { t: 'patchload', index };
                    }
                }
            }
        }
        else if (S.view === VIEW_BLOCKS && S.pickRows[S.pickRow] &&
                 S.pickRows[S.pickRow].kind === 'bus') {
            S.pendingAction = { t: 'bus', bus: S.pickRows[S.pickRow].bus };
        }
        else if (S.view === VIEW_BLOCKS) {
            /* Shift+click SWAPS the module; plain click opens it. Changing what
             * a block IS is rarer and more destructive than editing it, so it
             * costs the modifier and lives only here, at the chain overview
             * where "what is in this block" is the question being asked. */
            S.pendingAction = { t: S.shiftHeld ? 'browse' : 'open', comp: S.pickRows[S.pickRow].comp, menu: true };
        }
        else if (S.view === VIEW_BROWSE) {
            const row = S.browseList[S.browseIdx];
            if (row && row.id === LIST_ROW_ID) S.pendingAction = { t: 'listcycle' };
            /* A Move row is not a module: Shift+click has no list to file it in. */
            else if (row && row.id === MOVE_ROW_ID) S.pendingAction = { t: 'load' };
            /* Shift+click opens the LISTS MENU for the module under the cursor;
             * plain click loads it.
             *
             * ⚠ It used to file the module SILENTLY into the current list. Josh,
             * 2026-09-12: *"shift+click on a module in the fx picker doesn't open
             * the list menu for it, either on regular or bus inserts"* — the
             * asymmetry with the Instrument picker, which opens the menu. Nothing
             * is lost by the change: the menu's FIRST row is Add/Remove for this
             * module, so the one-gesture file becomes click-click, and creating a
             * list or filing into several at once stops being reachable from the
             * generator picker alone. Same reason the Instrument picker moved off
             * a blind toggle: everything the feature can do is a VISIBLE row. */
            else if (S.shiftHeld)                 S.pendingAction = { t: 'listmenu' };
            else                                  S.pendingAction = { t: 'load' };
        }
        /* An EMPTY block has no presets to offer, and its editor's whole job is
         * "pick something" — so click there still means the module browser. */
        else if (S.view === VIEW_EDIT)
            S.pendingAction = S.moduleId ? { t: 'presets' } : { t: 'browse' };
        else if (S.view === VIEW_PRESET_SRC) {
            const row = S.srcRows[S.presetSrcIdx];
            if (!row) { /* nothing */ }
            else if (row.kind === 'baked') S.pendingAction = { t: 'baked' };
            else if (row.kind === 'menu')  S.pendingAction = { t: 'menu' };
            /* Carries the CURRENT comp explicitly, exactly as the block-picker
             * route does — openBrowse falls back to fx1 on a bus when handed
             * nothing, which would silently browse the wrong block. */
            else if (row.kind === 'swap')  S.pendingAction = { t: 'browse', comp: S.comp };
            else                           S.pendingAction = { t: 'usrlist' };
        }
        else if (S.view === VIEW_PRESET_LIST) {
            if (S.confirmDel && S.confirmDelPage) {
                if (S.confirmIdx === 1) S.pendingAction = { t: 'updel' };
                else closeRecordedPresetDelete();
            } else if (S.confirmDel) {
                if (S.confirmIdx === 1) S.pendingAction = { t: 'usrdel' };
                else { S.confirmDel = false; }
            } else if (S.userIdx === SAVE_ROW) {
                S.pendingAction = { t: 'usrsave' };
            } else if (S.shiftHeld) {
                /* Delete hides behind Shift. Loading is the common act and now
                 * costs one click; putting a Load/Delete menu in front of it
                 * made you choose "the obvious one" every single time, and put
                 * the destructive option one careless click from the safe one.
                 * The named confirm below is what actually guards it. */
                S.confirmDel = true;
                S.confirmIdx = 0;
            } else {
                S.pendingAction = { t: 'usrload' };
            }
        }
        else if (S.view === VIEW_PRESET_BAKED) S.pendingAction = { t: 'bakedset' };
        else if (S.view === VIEW_MENU) menuEnter();
        else if (S.view === VIEW_HELP) helpClick();
        else if (S.view === VIEW_FILE) fileActivate();
        S.dirty = true;
        return true;
    }

    /* Back PRESS only starts the clock. Long-press = suspend the module is a
     * davebox-wide gesture, and sound mode was swallowing the press so it was
     * the one place you couldn't do it. Hand the press to davebox's global
     * tracker — checkBackHold() runs in tick, fires past the threshold, and
     * calls soundExit() itself — and move sound mode's own navigation to the
     * RELEASE, which is where a tap is decided anyway. */
    if (d1 === 51 && d2 >= 64) {
        GS.backPressTick = nowMs();
        GS.backHoldFired = false;
        return true;
    }

    /* ⚠⚠ THE EDITOR AND davebox DISAGREED ABOUT WHICH EDGE BACK IS, AND BOTH
     * ACTED. The module editor decides on the PRESS (page_input: BACK_CC with
     * d2 > 0); davebox moved its own navigation to the RELEASE deliberately,
     * because that is where a tap is told apart from the long-press suspend. So
     * one tap did BOTH — the editor stepped out of an entered menu, and then
     * davebox's navigation left module edit underneath it.
     *
     * Josh, from the device: "when the preset list is active and being
     * scrolled, pressing back kicks you out of module edit. it should just send
     * you back to the bank."
     *
     * ⭑ ONE OWNER PER TAP. If the editor took the press, davebox swallows the
     * matching release and does nothing else with it — including when the
     * editor's answer was to leave the editor, which it does itself. */
    if (ppAteBackPress && d1 === 51 && d2 < 64) {
        ppAteBackPress = false;
        GS.backPressTick = -1;
        GS.backHoldFired = false;
        return true;
    }

    if (d1 === 51 && d2 < 64) {                        /* back RELEASE = tap */
        const wasHold = GS.backHoldFired;
        const sawPress = GS.backPressTick >= 0;
        GS.backPressTick = -1;
        GS.backHoldFired = false;
        if (wasHold) return true;                      /* the hold already suspended */
        /* ⚠⚠ A RELEASE WHOSE PRESS NEVER CAME HERE IS NOT A TAP. On the device
         * the on-screen keyboard is ONE instance shared with the host, and the
         * host feeds it first: a Back that cancels the keyboard is consumed
         * there on the press and this module never sees it — only the release
         * arrives, with the keyboard already gone. Read as a tap it backed out
         * of the editor: cancel Save As and you were on the bank you came from
         * (device, 2026-10-07). The latch in soundOnMidiRaw cannot catch it —
         * it also needs the press — and no test without the host can either.
         * Every press this module does see stamps backPressTick (the general
         * press above, and the editor-layer press), so an unstamped release is
         * exactly a press somebody else owned. */
        if (!sawPress) return true;
        /* A hosted canvas gets first refusal on a Back TAP, so its own modal can
         * cancel instead of Back closing the screen out from under an open
         * field. It consumes only when something is open and declines at rest,
         * so davebox's navigation below is untouched the rest of the time.
         * ⚠ Deliberately the tap only — the long-press suspend above stays
         * unclaimable, the same failsafe shape as the host's Shift+Back. */
        if (hostedBack()) return true;
        /* ⭑ THE WAVE EDITOR RETURNS TO THE GRID IT WAS OPENED FROM — the same
         * contract every other dive-out has. It commits nothing on the way out
         * because it has committed every detent already (through the ledger),
         * so there is no cancel here and none is implied. */
        /* ⭑ THE BROWSER THE WAVE EDITOR OPENED BACKS INTO THE WAVE EDITOR.
         * Above the VIEW_WAV branch and above davebox's per-view tree, for the
         * same reason ppErrandView is: the tree below steps up davebox's OWN
         * screens, which is not the path you walked to get here. Nothing is
         * committed or reverted — an un-picked browse simply leaves the value
         * alone. */
        /* The grid's own browse returns to the GRID — the same rule as the
         * wave editor's, one screen up. */
        if (S.view === VIEW_FILE && ppFileErrand) {
            ppFileErrand = false;
            ppSuppressOnce = false;   /* let ppSync re-enter the grid at once */
            ppDivedOut = false;
            S.view = VIEW_EDIT;
            S.dirty = true;
            return true;
        }
        if (S.view === VIEW_FILE && wavErrand) {
            wavErrand = false;
            /* ⚠ Only if the editor is STILL THERE. Belt to the braces above:
             * a screen with no state behind it renders nothing and leaves the
             * previous frame on the panel, which reads as a freeze. */
            if (wavEditActive()) { S.view = VIEW_WAV; S.dirty = true; return true; }
        }
        if (S.view === VIEW_WAV) {
            wavEditClose();
            wavErrand = false;
            ppSuppressOnce = false;   /* let ppSync re-enter the grid at once */
            ppDivedOut = false;
            S.view = VIEW_EDIT;
            S.dirty = true;
            return true;
        }
        /*
         * ⭐ ON A CANVAS, BACK IS THE MODULE'S FIRST.
         *
         *   handleBack() === true   "I went up a level"     -> stay
         *   anything else           "I am at my top level"  -> we leave
         *
         * So a module writes a way UP and never a way OUT, and a file browser's
         * Back walks back up the folders instead of throwing the whole screen
         * away. Same contract as stock, so one script behaves the same on both.
         */
        if (S.view === VIEW_CANVAS) {
            if (canvasEditBack()) { S.dirty = true; return true; }
            closeCanvasScreen();
            return true;
        }
        /* The module's chain screen climbs its own levels first, as on stock. */
        if (S.view === VIEW_CHAIN) {
            if (chainUiBack()) { chainAfterInput(); return true; }
            closeChainScreen();
            return true;
        }
        /* ⭐ ANY SCREEN THE EDITOR OPENED BACKS INTO THE EDITOR. Ahead of the
         * per-view branches below, because those step up davebox's OWN tree —
         * which is not the tree you walked when you arrived from a module page.
         * Cleanup still belongs to the view: leaving a preset browser
         * un-committed undoes the audition, exactly as it does on davebox's own
         * path. */
        if (ppErrandView !== null && S.view === ppErrandView) {
            /* ⚠ The module's menu has depth of its own: Back closes an edit or a
             * confirm, then climbs the tree one level at a time — and only at
             * its TOP returns to the grid. */
            if (S.view === VIEW_MENU) {
                if (S.confirmItem) { S.confirmItem = null; S.dirty = true; return true; }
                if (menuBack()) { S.dirty = true; return true; }
            }
            /* Help climbs its own topics first; at the top it lands on the
             * Module page like every errand (one frame deep, upstream's rule). */
            if (S.view === VIEW_HELP) {
                if (helpBack()) { S.dirty = true; return true; }
                S.help = null;
            }
            if (S.view === VIEW_PRESET_LIST || S.view === VIEW_PRESET_BAKED) revertOriginal();
            S.confirmDel = false; S.confirmDelPage = false;   /* (Back from a page Delete's DELETE?: kept) */
            ppErrandView = null;
            S.view = VIEW_EDIT;
            S.dirty = true;
            return true;
        }
        /* ⭑ A DIVE-OUT COMES BACK. An un-turnable param (filepath, string, a
         * long option list) hands the whole component to davebox's own editor,
         * exactly as stock hands it to the hierarchy list editor. Back from
         * there means "done with that param", so it returns to the GRID you
         * dived from — not out of module edit, which is where davebox's own
         * Back would take you and which reads as losing your place.
         * Josh: "same thing happens after you click to enter the hierarchy menu
         * editor." */
        if (ppDivedOut && S.view === VIEW_EDIT) {
            ppDivedOut = false;
            ppSuppressOnce = false;      /* let the reconcile re-enter the grid */
            S.dirty = true;
            return true;
        }
        if (isCardView(S.view) && soundLaneJumpReturn()) {
            /* Reached by a LANE JUMP from the AUTOMATION menu: back there. */
            S.dirty = true;
            return true;
        }
        if (isCardView(S.view)) {
            /* THE CARDS (MACROS, SOUND + CONFIG): Back is out of BANK MODE and
             * nothing else — "Back never changes which bank you are on" (the
             * manual; Josh 2026-09-03: leaving these banks put the knobs on a
             * different bank). The mode stays open, RESTING: the overview
             * shows, the knobs are still the macros / the levels, a touch
             * peeks the card. (Before: soundExit handed the bank to its
             * origin crumb, which read as the knobs changing mode.) */
            GS.bankCardLatched = false;
            standDownBankDisplay(true);
            S.touchedIdx = -1;
            S.presetMsg = '';
            S.dirty = true;
            return true;
        }
        if (S.view === VIEW_NOEDITOR) {
            /* "Press back for track sound & config" — the menu of the track you
             * arrived on (its bus menu for a Move track, Instrument (+ Config)
             * for MIDI / NONE). */
            soundShowMenu();
            return true;
        }
        /* ⭐ A ROW TAKING THE JOG IS BACKED OUT OF FIRST — two stages, the same
         * shape the slot-settings and module-bus screens have: cancel the VALUE
         * edit, and only a second Back leaves the menu.
         * ⚠⚠ MUST SIT ABOVE the VIEW_BLOCKS branch below, which handles the menu
         * and RETURNS. Placed after it (where the sibling `instrEditing` check
         * still sits) it is DEAD CODE that reads as working — which is exactly
         * how it was written the first time, and the test caught it.
         * ⚠ A commit-on-click preview is DISCARDED here. That is the point of
         * previewing: Back must not convert a track. */
        if (S.view === VIEW_BLOCKS && S.cfgRowEditing) {
            S.cfgRowEditing = false; S.cfgRowPreview = null; S.cfgRowKey = null;
            S.dirty = true;
            return true;
        }
        if (S.view === VIEW_BLOCKS) {
            /* ⚠ A SESSION BUS FIRST. The prompt below is the TRACK door — a
             * session bus has no track, and walking a Master FX Back into it
             * rendered "CLICK TO ENTER TRACK 0 SOUND & CONFIG" (S.track is -1
             * there; Josh, on device, 2026-09-01, minutes after the gateway
             * shipped). Master/Send Backs into the session FX list through
             * leaveBus — the one door. ⚠ A MOVE bus does NOT take this branch:
             * it is a TRACK's menu wearing the bus dress, so it follows the
             * track rule below. Routing it through leaveBus (whose move branch
             * is soundExit) threw a Move track out of sound AND bank mode at
             * the menu top while a Schwung track stepped to the card — the
             * Move-track divergence (Josh, 2026-09-01). */
            if (S.bus && S.bus.kind !== 'move') {
                leaveBus();
                S.dirty = true;
                return true;
            }
            /* ⭐ THE BACK LAW (Josh, 2026-09-01): in a gateway-entered menu,
             * Back steps the menu structure level by level, and the TOP step —
             * this one — lands on the GATEWAY CARD, never the overview. Bank
             * mode only, because the card exists only there (THE ONE LAW): a
             * menu opened outside bank mode (the Shift+Note destination
             * gesture) has no card above it, so its top step leaves sound mode
             * for the resting overview — parking the invisible prompt there
             * instead would hold soundActive() true behind the overview and
             * re-arm the click-falls-through bug.
             * ⚠ THIS BELONGS TO BACK. It was first written against an anchor
             * that appears in BOTH the click and Back handlers and landed in
             * the CLICK path, so opening a block from the menu went to the
             * prompt instead. */
            /* ⭑ Since 2026-09-24: Back goes to the screen under the menu, which is the
             * TRACK'S BANK — its card on SOUND+CFG / MACROS, otherwise sound mode
             * closes onto that bank (its card if latched). The bank never moves,
             * and a SOUND+CFG card never appears over a track that is not on it. */
            if (S.bus && isSoundBank(GS.activeBank)) {
                /* Move flavour: the card keeps its bus context — same
                 * level-edit flush leaveBus does on the way up. */
                S.busLevelEditing = false;
                if (S.busLevelDirty) { S.busLevelDirty = false; S.pendingAction = { t: 'slotsave' }; }
            }
            soundBackToBank();
            if (!GS.bankCardLatched) standDownBankDisplay(true);
            S.dirty = true;
            return true;
        }
        if (S.view === VIEW_ENUM) {
            /* Back ABANDONS. Committing on the way out would make an accidental
             * Back a silent edit, and the row you came from still shows the old
             * value — you would not see what you had changed. */
            closeEnumPicker(false);
            S.dirty = true;
            return true;
        }
        if (S.view === VIEW_BLOCKS && S.instrEditing) {
            S.instrEditing = false;                 /* abandon, do not apply */
            S.dirty = true;
            return true;
        }
        if (S.view === VIEW_MODBUS_GROUP) {
            /* Two stages, the same shape slot settings has: close the modal or
             * the send edit first, and only then leave the screen. */
            if (S.modBusConfirm) S.modBusConfirm = null;
            else if (S.modBusEditing) S.modBusEditing = false;
            else { S.view = VIEW_MODBUS; S.dirty = true; }
        } else if (S.view === VIEW_MODBUS_VOICES) {
            S.view = VIEW_MODBUS_GROUP; S.dirty = true;
        } else if (S.view === VIEW_SLOTCFG) {
            if (S.slotCfgEditing) S.slotCfgEditing = false;   /* leave edit first */
            else closeSlotCfg();
        } else if (S.view === VIEW_KNOB_TARGET && S.knobPickFor) {
            /* Choosing a new lane's target: Back from the top of the picker
             * returns to the AUTOMATION list it was opened from, adding nothing. */
            S.knobPickFor = null;
            if (!soundGestureReturn()) S.view = VIEW_MACROS;
        } else if (S.view === VIEW_KNOB_PARAM && S.knobTarget === MORPH_TARGET) {
            /* The SnapMorph list commits on every pick and stays open; Back
             * is how you leave it, and it lands where a commit lands. */
            leaveMorphPicker();
        } else if (S.view === VIEW_KNOBLEGS) {
            /* Leave the range edit first, then the leg list — the same
             * two-stage Back slot settings has. */
            if (S.knobLegEditing) S.knobLegEditing = false;
            else S.view = VIEW_MACROS;      /* the card: the K-list has no door now */
        } else if (S.view === VIEW_GMAC_SCOPE) {
            /* Back lands where the scope list was opened from: the page, or
             * the knob's leg list (+ Add target, a re-point). */
            S.knobLegIdx = -1;
            S.view = S.gmScopeFrom === VIEW_KNOBLEGS && macroLegs(macroMapping(S.knobIdx)).length ? VIEW_KNOBLEGS : VIEW_MACROS;
        } else if (S.view === VIEW_KNOBS) {
            /* The list floats over the MACROS page; Back returns to it. The
             * store was written at each commit (sidecar), nothing to flush. */
            S.view = VIEW_MACROS;
        } else if (S.view === VIEW_LFO) {
            if (S.lfoEditing) S.lfoEditing = false;
            else S.pendingAction = { t: 'slotcfg', keep: true };
        } else if (VIEW_TREE[S.view] && VIEW_TREE[S.view].backPure) {
            /* The pure step-ups, from VIEW_TREE. These were four branches doing
             * exactly `S.view = <my parent>`; the table is now the one place
             * that says so, and the breadcrumb reads the same edges.
             * ⚠ Below VIEW_LFO deliberately: LFO has an edit state to close
             * before it steps anywhere, so it is not a pure step-up. */
            S.view = treeParent(S.view);
        } else if (S.view === VIEW_PATCHES) {
            if (S.patchConfirm) S.patchConfirm = null;
            else { S.view = VIEW_BLOCKS; S.patchMsg = ''; }
        } else if (S.view === VIEW_FILE) {
            S.view = VIEW_MENU;
        } else if (S.view === VIEW_MENU && S.confirmItem) {
            S.confirmItem = null;
        } else if (S.view === VIEW_MENU) {
            if (!menuBack()) S.view = VIEW_PRESET_SRC;
        } else if (S.view === VIEW_PRESET_LIST && S.confirmDel) {
            S.confirmDel = false;
        } else if (S.view === VIEW_PRESET_LIST || S.view === VIEW_PRESET_BAKED) {
            /* Leaving the browser un-committed undoes the audition: you came in
             * with a sound and you leave with it. Load is what makes a preview
             * permanent (it drops origState). */
            revertOriginal();
            /* Reached from davebox's own source menu, this steps back up to it.
             * Reached from the module editor, the branch near the top of Back
             * has already returned you there. */
            S.view = VIEW_PRESET_SRC;
        } else if (S.view === VIEW_PRESET_SRC) {
            S.view = VIEW_EDIT;
        } else if (S.view === VIEW_EDIT || S.view === VIEW_BROWSE) {
            /* A GESTURE-entered editor retraces the gesture instead of stepping
             * up to the picker — but only at the editor's TOP level, which is
             * here. Deeper screens (preset lists, the module menu, LFO/knob
             * pages) are handled above and still step up ONE level each, or you
             * could not back out of a preset list without being thrown all the
             * way out of sound mode. */
            if (!soundGestureReturn()) {
                S.view = VIEW_BLOCKS;
                S.pendingAction = { t: 'names' };
            }
        } else if (S.busLevelEditing) {
            S.busLevelEditing = false;
        } else if (S.bus && S.view !== VIEW_PROMPT && S.view !== VIEW_CFGCARD) {
            /* One level up is wherever the bus was entered FROM — the track's
             * picker, or the session-wide bus list. leaveBus knows which.
             * ⚠ NOT the prompt: a MOVE flavour stands at the gateway card WITH
             * its bus context set, and this catch-all swallowed its Back into
             * leaveBus's soundExit — sound mode closed but bank mode stayed
             * latched, so a Move track's card could not Back to the overview
             * while a Schwung one (bus-less prompt) could. The final else is
             * the card's one exit, both flavours. */
            S.pendingAction = { t: 'leavebus' };
        } else if (S.view === VIEW_BUSES) {
            soundExit();                /* the Session overview */
        } else {
            /* The prompt (and any stray top-level screen): Back is OUT — of
             * sound mode AND of bank mode (Josh, 2026-09-01: "pressing back
             * from any of those banks exits bank mode"). The jog's walk-off
             * keeps the mode; only Back ends it. */
            soundExit();
            GS.bankCardLatched = false;
            standDownBankDisplay(true);
        }
        S.presetMsg = '';
        S.dirty = true;
        return true;
    }
    return false;
}

/* External MIDI for the fullscreen canvas that is up, if any (stock's
 * dispatchCanvasMidi(data, "external")). Forwarded, never consumed: ui.js plays
 * and records the same bytes into the track as it always does.
 *
 * ⭐ dAVEBOx's ROUTING FIRST. ui.js calls this only for a message its MIDI In
 * channel filter passed, with the track the message is routed to; the canvas
 * hears it only if that is the track its module sits on. A session bus (Master
 * FX, a Send) belongs to no track, so its canvas hears no keyboard. Stock hands
 * every canvas everything, raw — on a host with one surface that is the same
 * thing; here it let a canvas react to notes the project ignores, and a canvas
 * off the playing track react to that track's notes. */
export function soundCanvasExternalMidi(data, track) {
    if (!S.active || S.view !== VIEW_CANVAS || !canvasEditActive()) return false;
    if (soundIsGlobal() || S.track < 0 || S.track !== track) return false;
    canvasEditOnExternalMidi(data);
    if (canvasEditTakeClose()) closeCanvasScreen();
    S.dirty = true;
    return true;
}

/* Capacitive knob touch (notes 0-7). Touch HIGHLIGHTS; a turn within that touch
 * is what reveals the zoom/picker. */
export function soundOnNote(status, d1, d2) {
    if (!S.active) return false;
    if (status !== 0x90 && status !== 0x80) return false;

    /* ⭐ A MODULE'S SCREEN GETS THE TOUCHES STOCK GIVES IT: the knob touches
     * (0-7) and the JOG touch (9), as the notes they are — stock's shim
     * forwards both and its canvas / chain-UI dispatch hands them on whole.
     * Note 8 stays out, on both hosts: it is the master knob's.
     *
     * The jog touch is CONSUMED here: the jog is the screen's, and dAVEBOx's
     * own meaning for it (the bank overview) would draw over a screen that
     * owns all 64 rows. A knob touch is FORWARDED, not consumed, like every
     * other touch below — dAVEBOx's own touch bookkeeping still runs. */
    if (d1 <= 9 && d1 !== 8) {
        if (S.view === VIEW_CANVAS && canvasEditActive()) {
            canvasEditOnMidi(status, d1, d2);
            if (canvasEditTakeClose()) closeCanvasScreen();
            S.dirty = true;
            if (d1 === 9) return true;
        } else if (d1 === 9 && S.view === VIEW_CHAIN && chainUiActive()) {
            chainUiMidi(status, d1, d2);
            chainAfterInput();
            return true;
        }
    }

    /* Note 8 (volume-knob touch) never arrives: ui.js drops it
     * unconditionally since the claim moved onto the Shift key (2026-08-24).
     * The save flush that used to ride the touch RELEASE rides the Shift
     * release instead — soundVolGestureEnd, called by the MoveShift handler. */
    if (d1 > 7) return false;

    /* ⭑ ON THE WAVE EDITOR A TOUCH SELECTS THAT MARKER, without moving it: the
     * fastest way to put the cursor on another marker is to lay a finger on its
     * encoder. Every other knob on that screen swallows the touch, for the same
     * reason it swallows the turn. */
    if (S.view === VIEW_WAV && status === 0x90 && d2 > 0) {
        if (wavEditOnKnobTouch(d1)) { S.dirty = true; return true; }
    }

    /* Knob touch is a NOTE, and hostedTakes() only forwards CCs — so a hosted
     * canvas never saw touch at all. Two symptoms on device, one cause: touching
     * a knob did not highlight it (the press note never arrived), and the
     * highlight STUCK after a turn (the release note never arrived either, so
     * nothing ever cleared what the turn had set).
     *
     * Forwarded but NOT consumed: davebox keeps its own touch bookkeeping below
     * — it drives the write-flush on release — and only the kit renders while
     * hosting, so the two cannot disagree on screen.
     *
     * ⚠ Notes 0-7 ONLY. Pad notes are deliberately never replayed into a hosted
     * canvas: the kit would write the vouch a second time on top of davebox's
     * own, re-arming a press the note already resolved. */
    hostedNote(status, d1, d2);
    /* A chain screen takes knob touch as stock delivers it: the note itself.
     * Forwarded, not consumed, like the two above and below. */
    if (S.view === VIEW_CHAIN && chainUiActive()) { chainUiMidi(status, d1, d2); chainAfterInput(); }

    /* The stock editor takes knob touch as the NOTE it is — page_input decodes
     * 0x90/0x80 on notes 0-7 into onKnobTouch, and that press is what claims
     * the header (a resting finger names the param before any turn). Without
     * this forward only the TURN path ever claimed it, so labels highlighted
     * on turn but not on touch (Josh, 2026-08-31; pre-1.0 behaviour restored).
     * Forwarded, not consumed — davebox's own touch bookkeeping below still
     * runs, the same doctrine as hostedNote above. */
    if (ppOn) handleParamPagesMidi([status, d1, d2]);

    const on = (status === 0x90 && d2 >= 64);

    /* Touch ORIENTS, and that is all it does on MACROS.
     *
     * ⚠ Shift+touch quick-assign is RETIRED (Josh, 2026-09-05: "i don't think
     * we need shift + knob gesture at all anymore since macro assignment is
     * more easily available from macro bank"). The assignment list — jog-click
     * on the page — is the ONE route to a knob's target, and it is where legs,
     * ranges and labels will live. Shift is free on a macro touch again; do
     * not re-hang an assign flow on it. (Shift + TURN on a pitch-bend macro
     * still LATCHES the bend: that is a VALUE gesture, not an assign one.) */
    if (macrosActive()) {
        macroTouch(d1, on);
        S.dirty = true;
    }
    /* A LEVEL knob's touch is an automation gesture, exactly as an editor
     * knob's (spec §3): Delete+touch clears its automation in the clip,
     * Mute+touch deactivates/reactivates (and marks the Mute a modifier on
     * davebox's state object, so the release does not mute the track), and
     * the touch itself opens/closes the gesture the drain and the override-
     * resume ride on. The release also persists what the hand changed. */
    /* A MIDI card's CC knob: the same automation gestures as a macro's. */
    if (midiMixActive() && MIDI_MIX_SPECS[d1] && MIDI_MIX_SPECS[d1].target) {
        const t = S.track, c = effectiveClip(t), target = MIDI_MIX_SPECS[d1].target;
        if (on) {
            if (S.deleteHeld) {
                if (automationClearKey(t, c, target)) showActionPopup('AUTOMATION', 'CLEARED');
            } else if (S.muteHeld) {
                GS.muteUsedAsModifier = true;
                const r = automationToggleActive(t, c, target);
                if (r !== null) showActionPopup('AUTOMATION', r ? 'ON' : 'OFF');
            }
        } else if (S.midiValsDirty) { S.midiValsDirty = false; writeSidecar(); }
        automationParamTouch(t, c, 'midi', target, on);
        S.dirty = true;
    }
    const _li = levelsActive() ? levelIdxForKnob(d1) : -1;
    if (_li >= 0 && levelPageSpec(_li)) {
        const t = S.track, c = effectiveClip(t), target = S.slot + ':' + levelFullKey(_li);
        if (on) {
            if (S.deleteHeld) {
                if (automationClearKey(t, c, target)) showActionPopup('AUTOMATION', 'CLEARED');
            } else if (S.muteHeld) {
                GS.muteUsedAsModifier = true;
                const r = automationToggleActive(t, c, target);
                if (r !== null) showActionPopup('AUTOMATION', r ? 'ON' : 'OFF');
            }
        } else {
            flushLevelSave();
        }
        automationParamTouch(t, c, S.slot, levelFullKey(_li), on);
        /* an EQ knob in hand: the curve card (released: it lingers briefly) */
        if (LEVEL_KNOB_SPECS[_li].strip && isStripEqKey(LEVEL_KNOB_SPECS[_li].key)) {
            S.stripTurnAt = nowMs();
            S.stripTurnKey = LEVEL_KNOB_SPECS[_li].key;
        }
        S.dirty = true;
    }

    const next = on ? d1 : -1;
    if (next !== S.touchedIdx) {
        S.touchedIdx = next;
        S.touchedTick = nowMs();
        S.touchHeld = on;
        S.turnedSinceTouch = false;
        S.dirty = true;
    }
    return true;
}

/* ---- tick: this is where every engine call happens ---- */

/* ── the edit-CC claim, while WE are the one showing a module's canvas ──────
 *
 * Undo (56) / Copy (60) / Delete (119) reach a module only while something
 * claims them; otherwise Move firmware keeps them. shadow_ui raises the claim
 * for its OWN screens, but its entry-condition table is keyed on VIEW — CANVAS,
 * HIERARCHY_EDITOR, COMPONENT_EDIT, COMPONENT_PARAMS — and while davebox hosts a
 * module canvas the view is davebox's overtake view. The host cannot know a tool
 * is showing a module's UI, so nobody claims them and a hold-Copy + tap-pad
 * gesture silently does nothing (measured exactly that on device: the gesture
 * fired correctly from an INJECTED CC 60, which bypasses the shim, and never
 * from the physical button, which does not).
 *
 * ⭑⭑ Re-DERIVED from what is on screen right now, in ONE place, never bookkept
 * at the sites that change the flags — the same rule the host's own version
 * follows, and the lesson rounds 24-26 paid for. A new screen wanting these
 * buttons changes the condition HERE.
 *
 * ⚠⚠ Releasing matters more than claiming. While the claim is up Move does NOT
 * see these three buttons, so a claim left stranded steals the user's native
 * Undo — which is exactly why the host's first unconditional attempt (PR #154)
 * was reverted (PR #175). Hence: re-checked every tick, and forced OFF in
 * soundExit, which is the one path the tick cannot cover because it stops. */
function editCcClaimWanted() {
    return !!(S.active && S.view === VIEW_EDIT && (S.hosted || ppOn) &&
              engineClaimsEditCcs(S.comp, S.moduleId));
}

/* Undo / Copy / Delete on the KNOB GRID of a module that claimed them: the
 * instance copy/clear gesture (hold Copy or Delete, then pick a pad; Undo puts
 * the last one back -- upstream #429, page_controller.onEditCc). davebox
 * receives every CC as the tool, so the claim is checked HERE before the
 * button is offered: a module that declared nothing keeps davebox's own Undo,
 * Copy and the Delete modifier exactly as before. Shift+Copy / Shift+Delete
 * stay davebox's snapshot store/recall over any module (the same rule the
 * shim applies for the shadow UI's own screens).
 *
 * ⚠ Press/release are LATCHED per button, as the shim does: the release goes
 * to whoever took the press. A release handed to the binding after davebox
 * saw the press would leave copyHeld/deleteHeld set forever; a release kept
 * from the binding would leave its gesture armed. */
const ppEditLatched = new Set();
function ppEditRoute(d1, d2) {
    const down = d2 >= 64;
    if (!down) {
        if (!ppEditLatched.delete(d1)) return false;
        handleParamPagesMidi([0xB0, d1, d2]);
        return true;
    }
    if (GS.shiftHeld) return false;
    if (!engineClaimsEditCcs(S.comp, S.moduleId)) return false;
    if (!handleParamPagesMidi([0xB0, d1, d2])) return false;
    ppEditLatched.add(d1);
    return true;
}

/* Sound mode's Delete latch, set from either route (module-claimed or not). */
function ppTrackDeleteLatch(held) {
    S.deleteHeld = held;
    if (!S.deleteHeld && !S.muteHeld && S.autoLedPaint) { S.autoLedPaint = false; paramPagesRepaintKnobs(); }
}

/* A Delete + knob touch that cleared automation has said what this hold
 * means: end the module's pad-clear gesture (and its "PICK A TARGET" line),
 * so a pad picked later in the same hold is not wiped as well. The press stays
 * latched to the binding; its real release then finds no gesture, harmlessly. */
function ppEndModuleClearGesture() {
    if (ppEditLatched.has(119)) handleParamPagesMidi([0xB0, 119, 0]);
}

function reconcileEditCcClaim(force) {
    const want = force ? false : editCcClaimWanted();
    if (want === S.editCcClaimed) return;
    S.editCcClaimed = want;
    host_edit_cc_block(want ? 1 : 0);
}

export function soundTick() {
    /* A list name the keyboard rejected, re-offered now that the
     * unconditional closeTextEntry() after onConfirm has run. Guarded on the
     * keyboard being DOWN inside the helper: serving it while one is up would
     * close a live edit and reopen it on stale text. */
    soundTickListNamePending();
    soundTickCanvasTextAnswer();
    /* Encoder detents a module's screen is still owed (canvasSend). Above
     * every early return, like the rest of this block. */
    canvasDrainTick();
    /* ⚠⚠ ABOVE EVERY EARLY RETURN, and that is the whole point. Placed after the
     * `S.active` and text-entry guards, "lives exactly one tick" was false: the
     * memo survived a whole Save-As keyboard session and every period sound mode
     * was inactive, and a MIDI event arriving between `closeTextEntry` and the
     * next tick would re-plan against values minutes old. Gate evaluation runs
     * in MIDI-callback context, not only in the tick, so the gap is reachable.
     * `test_gate_memo_lifetime.sh` asserts the POSITION, not merely the call. */
    ppCondReadsDrop();
    /* ⚠ The modulation cache is NOT dropped here — see ppModReads. Only the
     * slow sweep, so a routing the module changed on its own cannot stay
     * invisible forever. */
    if ((S.tickCount % PP_MOD_SWEEP_TICKS) === 0) ppModReadsDrop();

    /* Ahead of the S.active gate: leaving sound mode with the claim up would
     * strand it, and this is the cheap belt to soundExit's braces. */
    reconcileEditCcClaim(!S.active);
    if (!S.active) return;
    S.tickCount++;

    /* The keyboard changes with no input (a transcript lands, the dictation's
     * seconds count, a notice expires), so its tick result must repaint. */
    if (isTextEntryActive()) { if (tickTextEntry()) S.dirty = true; return; }

    /* ⭑ PUMP THE WAVE PEAKS, and ONLY while that screen is up.
     *
     * ⚠⚠ This is the whole reason davebox does not read the file the way the
     * host does. `wavEditTick` advances a BOUNDED job — two blocks, capped at
     * 2 MB total — so a long sample fills in over a few frames instead of
     * stalling one. The host sweeps the entire file inside its DRAW call; a
     * blocked tick here overflows the input ring and drops note-offs, and a
     * dropped note-off is a stuck note in Move AND in the slot synth. */
    if (S.view === VIEW_WAV) wavEditTick();

    /* ⭑ Only a canvas that ANIMATES is redrawn per tick. A static one (a
     * browser, a menu) redraws on input like every other screen, so it costs
     * nothing to leave open. */
    /* The chain screen draws in its own tick, which stock calls every frame
     * from the draw path: so it is redrawn every frame here too. */
    if (S.view === VIEW_CHAIN && chainUiActive()) { chainAfterInput(); S.dirty = true; }

    if (S.view === VIEW_CANVAS && canvasEditActive()) {
        /* onValues is an event and may close(); a delivery redraws even a
         * canvas with no tick hook of its own. */
        const _fresh = canvasEditTick();
        if (canvasEditTakeClose()) closeCanvasScreen();
        else if (_fresh || canvasEditAnimates()) S.dirty = true;
    }

    /* ⭑ THE BROWSER'S AUDITION, and its close.
     *
     * The debounce is why this is a tick and not a jog handler: the parameter
     * is only written once the highlight has RESTED, so scrolling a folder of
     * 200 samples does not write 200 times.
     *
     * ⭐ And the close is here because VIEW_FILE has five doors — a pick, two
     * errand returns, davebox's own Back, and a module swapped underneath it.
     * Asking "is the browser still on screen" sees every one of them, including
     * a door added later; a guard bolted to each exit sees only the ones
     * somebody remembered. ⚠ A retarget is the exception and is handled at its
     * own site: by the time it reaches here `S.slot` has already moved, so the
     * restore would land on a track the user never opened. */
    if (S.view === VIEW_FILE) tickFilepathPreview(S.fileState, FILE_BROWSER_PARAM_IO);
    else if (S.fileState) leaveFileBrowser();

    /* ⭑ THE OPEN BUS'S INSERT NAMES — several effects can share one binary, so
     * the module abbreviation is not the effect's name. See ui_modbus.mjs.
     *
     * ⭐ Asked HERE, by the same "ask the screen, not the door" rule the browser
     * close above is written to: the chain screen has three ways in — its menu
     * row, Back from an insert's editor, and Back from the picker after a swap
     * — and THE LAST TWO ARE EXACTLY WHEN THE NAME CHANGED. A guard bolted to
     * the menu row would see only the door somebody remembered, and the label
     * would stay on the effect the user just replaced.
     *
     * The latch is (slot, bus), and leaving the screen drops it, so this is
     * <= BUS_FX_SLOTS reads on ENTRY and ZERO per tick while it sits open. */
    if (S.view === VIEW_MODBUS_CHAIN) {
        if (!ModBus.modBusNamesFresh(S.modBus, S.slot, S.modBusGroup)) {
            ModBus.modBusRefreshInsertNames(S.modBus, S.slot, S.modBusGroup);
            S.dirty = true;
        }
    } else {
        ModBus.modBusInvalidateNames(S.modBus);
    }

    /* A module's own screen coming back from a row's errand — AHEAD of ppSync,
     * which would otherwise put dAVEBOx's grid on it for a frame. */
    chainReturnSync();
    /* ⭑ AHEAD of discovery: when the editor is on, davebox's own bank model is
     * not what is being drawn, and running both would pay for two contracts. */
    ppSync();
    ensureBanks();
    /* Right behind the grid's own reconcile, so the frame that first draws the
     * editor already has the module's widgets when the reads are settled. */
    ppWidgetsTick();
    /* Hold-Mute / Delete paint on the LEVEL knobs (spec §2) — on the bank card
     * and every non-editor screen, so it lives OUTSIDE the editor's ppOn block:
     * the five that exist here, unlit where nothing is automated; K6-K8 unlit.
     * On release the rings go back to unlit — nothing else paints them on
     * these screens (the editor's own repaint runs in its block below). */
    if ((S.muteHeld || S.deleteHeld) && (levelsActive() || macrosActive() || midiMixActive())) {
        S.autoLedPaint = true;
        for (let k = 0; k < 8; k++) {
            const mark = pageKnobAuto(k);
            setButtonLED(MoveKnob1 + k, mark ? (mark === 'auto' ? Red : White) : 0, true);
        }
    } else if (S.autoLedPaint && !ppOn) {
        S.autoLedPaint = false;
        for (let k = 0; k < 8; k++) setButtonLED(MoveKnob1 + k, 0, true);
    }
    /* Shift+Volume's write, BEFORE the editor's early return below (Josh,
     * 2026-09-02: "shift+volume doesn't change the level in the module editor
     * — overlay shows and works"): it lived after the return, so in VIEW_EDIT
     * the overlay moved and the level never reached the engine — the fourth
     * queue stranded by that return [[schwung-tick-early-return-strands-deferred-work]]. */
    if (S.volPending) {
        S.volPending = false;
        writeVolLevel(S.slot, S.volLevel);
        /* Keep the on-screen VOLUME row in step — on a Move bus the knob and the
         * row are two controls on ONE value, and a stale row is a lie you can
         * see. (refreshBlockNames only re-reads on entry.) */
        const _vr = S.pickRows.find(r => r.kind === 'buslevel' && r.spec.key === 'volume');
        if (_vr) _vr.val = S.volLevel;
    }
    if (ppOn) {
        tickParamPages();
        ppTickPresetMark();
        /* Holding Mute — or Delete (Josh, 2026-09-02: you should see what a
         * Delete+touch would clear) — paints the rings with automation status
         * (spec §3): unlit = none, red = active, white = deactivated. Every
         * tick while held — the engine's own change-only writes would
         * otherwise win back a ring the moment its value moved. Handed back
         * on release. */
        if ((S.muteHeld || S.deleteHeld) && S.view === VIEW_EDIT) {
            S.autoLedPaint = true;
            const t = S.track, c = effectiveClip(t);
            for (let k = 0; k < 8; k++) {
                const fk = paramPagesFullKeyAt(k);
                const st = fk ? automationStateFor(t, c, S.slot + ':' + fk) : null;
                setButtonLED(MoveKnob1 + k, st ? (st.active ? Red : White) : 0, true);
            }
        } else if (S.autoLedPaint) {
            S.autoLedPaint = false;
            paramPagesRepaintKnobs();
        }
        /* ⚠ AND THE PRESET WALK STILL STEPS. It runs from this tick and nowhere
         * else, so without this the Presets page would arm a scan that never
         * advanced — a list that stays empty forever with nothing logged. */
        if (S.bakedScan >= 0) stepBakedScan();
        /* ⚠⚠ THE LEDGER STILL DRAINS. davebox's bank model is not what is on
         * screen, but its WRITE PATH is: the vendored editor's setParam goes
         * through queueWrite, so returning before this would queue every edit
         * the grid makes and land none of them — writes that look accepted, a
         * screen that shows them, and nothing reaching the DSP. Caught by
         * test_sound_write_verify, which failed the moment the flag went on. */
        drainAndVerifyWrites();
        /* ⚠⚠ AND SO DOES pendingAction — the third thing this early return
         * stranded. Josh, from the device: "user presets don't seem to be
         * saving." startSaveFlow() queues {t:'usrsavedo'} and the keyboard
         * returns to the GRID, so the drain below was never reached: the name
         * was accepted, the keyboard closed, and nothing happened — no file and
         * no error, because the failing step never ran to report one.
         * ⚠ Not a bus bug. The grid has owned track FX since it shipped, so
         * Save As has been silently inert there too.
         * Same `!pendingWrites.length` guard as the drain below, for the same
         * reason: an action stacked on a write drain doubles the tick's SHM
         * cost exactly when the sequencer can least absorb it. */
        if (S.pendingAction && !S.pendingWrites.length) {
            const a = S.pendingAction;
            S.pendingAction = null;
            runAction(a);
            if (!S.pendingAction) S.followDest = null;   /* the follow has landed */
        }
        /* ⚠⚠ AND DISCOVERY — the FOURTH thing this early return stranded, and
         * the only one that writes something WRONG rather than doing nothing.
         * A module swapped from inside the grid (applyModulePick sets
         * pendingDiscover, then returns to VIEW_EDIT, and ppSync re-enters the
         * grid on the next tick) never re-scanned, so S.moduleId kept naming
         * the module that LEFT — and saveUserPreset builds its directory from
         * S.moduleId, so Save As filed the new module's state under the old
         * module's name and folder. Silent, and only visible much later.
         *
         * ⭑ Then DROP THE EDITOR: the plan on screen belongs to the module that
         * left. There is no re-plan entry point on the binding, and the
         * controller only re-plans on an `is_loading` falling edge — which a
         * module that does not implement it never gives. Exiting hands the job
         * to ppSync, which re-enters next tick against the NEW module (or does
         * not, if it turned out to be `hosted` — S.hosted is discovery's answer
         * too, and it was equally stale). */
        if (S.pendingDiscover > 0 && --S.pendingDiscover === 0) {
            runDiscovery();
            if (ppOn) { exitParamPages(); ppOn = false; ppEditLatched.clear(); S.dirty = true; }
        }
        return;
    }

    if (S.pendingDiscover > 0 && --S.pendingDiscover === 0) runDiscovery();

    /* Prescan owns the tick while it runs: it is already at the SHM budget, and
     * letting a preview interleave would fight it for the same index param. */
    if (S.bakedScan >= 0) { stepBakedScan(); return; }

    /* Debounced audition — fires once its deadline passes; a row with no
     * sound of its own (the save row) lets the deadline lapse and falls to the
     * restore branch on the next tick. */
    if (S.previewAt >= 0 && GS.clockMs >= S.previewAt) {
        S.previewAt = -1;
        if (S.previewIdx >= 0) {
            if (S.view === VIEW_PRESET_BAKED) applyBaked(S.previewIdx);
            else if (S.view === VIEW_PRESET_LIST) applyUserPreset(S.previewIdx);
            S.dirty = true;
        }
    } else if (S.previewAt < 0 && S.previewIdx === -1 &&
               S.view === VIEW_PRESET_LIST && S.userIdx === SAVE_ROW &&
               S.origState !== null) {
        /* Parked on the save row: make sure what you hear is the sound that
         * will actually be saved, not the last thing auditioned. */
        engineSetState(S.slot, S.comp, S.origState);
        S.previewIdx = -2;   /* done; -1 would re-fire every tick */
    }

    /* The pad vouch goes FIRST and unbudgeted. The module matches it against a
     * note it has already seen, inside a window of a few render blocks, so a
     * vouch that waits its turn behind a knob sweep arrives after the window has
     * closed and the press is simply lost. It is one write, it coalesces to at
     * most one per tick, and it only exists at all while a module that asked for
     * it is open. */
    /* RETRY only — the vouch itself is sent from soundVouchLivePress, whose
     * header explains why it cannot wait for this tick. We arrive here solely
     * when that write was DROPPED (mailbox busy: a pad press is also when
     * davebox is busiest on the param channel, with lane select + step sync +
     * bank refresh all firing from the same handler). A retry is already late
     * against the module's window, so it is a long shot rather than the
     * mechanism — but it costs one write and beats losing the press outright. */
    if (S.padVouch && S.livePress) {
        if (engineSet(S.slot, S.comp, S.livePress.pressParam, '1') ||
                ++S.padVouchTries >= VOUCH_MAX_TRIES) {
            S.padVouch = false;
            S.padVouchTries = 0;
        }
    } else if (S.padWatchUntil >= 0) {
        /* WATCH for the change; never read once at a fixed delay. The note and
         * the vouch reach the module by different paths with different
         * latencies, so there is no tick at which the answer is reliably ready
         * — a single early read gets the OLD index and there is no second
         * chance, leaving the screen stale until the ~250ms idle poll. That is
         * exactly the "a tap does nothing, holding works" report: holding just
         * kept you looking long enough for the idle poll to land.
         *
         * Every OTHER tick: a few ms of granularity is imperceptible and halves
         * the cost of a drum roll, which re-arms this on every hit. The window
         * itself is a millisecond deadline (PAD_WATCH_MS). */
        const expired = GS.clockMs >= S.padWatchUntil;
        S.padWatchPhase ^= 1;
        /* A module may vouch without publishing a selection (press declared,
         * select not). There is then nothing to watch, so fall back to one
         * refresh late enough for the module to have acted — the pages ride the
         * alias, so re-reading their values is all they need. */
        if (!S.livePress.selectParam) {
            if (expired) { S.padWatchUntil = -1; followLiveSelection(-1); }
        } else {
            if (S.padWatchPhase === 0) {
                const now = readLiveSelection();
                if (now >= 0 && now !== S.padWatchFrom) {
                    S.padWatchUntil = -1;
                    followLiveSelection(now);
                }
            }
            if (expired && S.padWatchUntil >= 0) S.padWatchUntil = -1;
        }
    }

    /* The macros' seed and turn law: queue their writes BEFORE the drain, so a
     * turn reaches the engine in the tick it arrived — the same latency as a
     * level knob. */
    macroTick();
    pbSpringTick();
    drainAndVerifyWrites();
    drainForcedPoll();

    levelSeedIfNeeded();
    drainLevelWrites();
    levelPollTick();
    stripTick();

    /* One heavy job per tick, and never on top of pending writes: a discovery
     * pass or a browser scan is the most expensive thing this module does, and
     * stacking it on a write drain doubles the tick's SHM cost at exactly the
     * moment the sequencer is least able to absorb it. Waiting also means a
     * discovery reads back values the edits ahead of it have already landed.
     * The queue coalesces by key, so the wait is bounded by the eight knobs. */
    if (S.pendingAction && !S.pendingWrites.length) {
        const a = S.pendingAction;
        S.pendingAction = null;
        runAction(a);
        if (!S.pendingAction) S.followDest = null;       /* the follow has landed */
    }

    tickChainPatches();

    /* After the write drain, so a read never overtakes the turn it is reading
     * back. (The seed and the turn law ran BEFORE the drain — macroTick — so a
     * turn's write lands in the same tick, as a level's does.) */
    macroPollTick();

    if (S.needsPoll && !S.pendingWrites.length) {
        S.needsPoll = false;
        pollValues(true);
    }

    if (S.touchedIdx >= 0 && !S.touchHeld &&
        GS.clockMs - S.touchedTick > TOUCH_HOLD_MS) {
        S.touchedIdx = -1;
        S.dirty = true;
    }

    /* Idle refresh, and only while nothing is queued — a poll mid-sweep would
     * read back stale values and fight the optimistic local ones.
     *
     * ⭑ Skipped entirely while HOSTING: the module's own kit engine reads what
     * it draws, through its own cache, so polling into S.values here would be a
     * second set of ~2.6 ms round-trips for numbers nothing renders. Param
     * reads — not draw CPU — are the expensive half of a hosted frame. */
    if (S.view === VIEW_EDIT && !S.hosted && S.banks.length && !S.pendingWrites.length &&
        (GS.clockMs - S.lastIdlePollMs) >= POLL_IDLE_MS) {
        S.lastIdlePollMs = GS.clockMs;
        pollValues(false);
    }
}

/* ---- render ---- */

/* Turn-to-reveal index: which knob has been physically touched AND then turned.
 *
 * It gates the option-list picker overlay — a bare orienting touch must not
 * cover three neighbouring cells; only an actual turn should.
 *
 * The value ZOOM used to ride this too and is gone (Josh, 2026-07-28: the
 * header already names the param and the cell already shows the value, so the
 * zoom bought legibility by hiding half the page). Removed rather than left
 * behind a disabled flag: while it was gated off, this function returned -1
 * unconditionally, which silently took the option-list picker down with it. */
function overlayIdx() {
    return (S.touchedIdx >= 0 && S.turnedSinceTouch) ? S.touchedIdx : -1;
}

function centreText(y, text) {
    mvPrint(Math.max(0, Math.round((128 - mvWidth(text)) / 2)), y, text, 1);
}

/* The bank's own screen: what this bank is, and how to open it.
 *
 * ⚠ It is NOT empty of function. The knobs are live here — the whole reason the
 * bank still activates sound mode — and the knob HUD draws over this on touch,
 * so a knob you turn still says what it is doing. The prompt is what fills the
 * screen the rest of the time.
 *
 * The track number comes from S.track, not the active track: on this screen
 * they are the same, but the sound mode's own notion is the one every other row
 * on the way in uses. */
/* The MIX card while sound mode is CLOSED (the one-tick gap before a queued
 * entry, a knob peek at rest): the header and the footer, no values yet — the
 * reads are sound mode's. */
export function renderTrackGatewayCard(track) {
    clear_screen();
    kitUseLayout('bank');
    drawKitBankHeader(BANKS[BANK_SOUND].name, 'audio', bankHeaderRight(false));
    drawKitHintRow(MV_FOOTER_Y, withBack(cardJogHints(GS.knobTouched >= 0)));
}
/* The CONFIG card in the same gap: the header, the brackets, the rows only if
 * sound mode last built them for this track. */
export function renderConfigCardPeek(track) {
    if (S.active && S.track === track) { renderConfigCard(); return; }
    clear_screen();
    kitUseLayout('bank');
    drawKitBankHeader(TRACK_MENU_TITLE, null, bankHeaderRight(false));
    drawBrackets(0, CFG_LIST_TOP - 1, 128, MV_FOOTER_Y - CFG_LIST_TOP);
    drawKitHintRow(MV_FOOTER_Y, [['CLK', 'MENU'], ['BACK', 'OUT']]);
}
/* The track's menu is TRACK CONFIG (2026-09-25). */
const TRACK_MENU_TITLE = 'TRACK CONFIG';

function renderPrompt() {
    /* The MIX card is a knob page (spec §2): the levels and the automation
     * circles. */
    clear_screen();
    kitUseLayout('bank');
    if (midiTrack()) {
        /* A MIDI track: the standard controllers and the clip's Program /
         * Bank; the door is the footer's CLK MENU (spec §2b). */
        const mc = midiMixCells();
        drawKitBankPage(mc, {
            headerText: BANKS[BANK_SOUND].name, headerGlyph: 'audio', headerRight: bankHeaderRight(false),
            touchedIdx: S.touchedIdx, focusIdx: mc.focusIdx,
            footer: levelCardHints(),
        });
        return;
    }
    const lc = levelCells();
    drawKitBankPage(lc, {
        /* page 2 is the channel strip (comp, EQ) */
        headerText: BANKS[BANK_SOUND].name, headerGlyph: 'audio', headerRight: mixHeaderRight(),
        touchedIdx: S.touchedIdx, focusIdx: lc.focusIdx,
        footer: levelCardHints(),
    });
    /* an EQ knob in hand: the curve over the page */
    const _ek = stripCardKey();
    if (_ek) {
        const _k = STRIP_SPECS.findIndex((x) => x.key === _ek);
        drawStripEqCard(stripVals(), lc[_k], _ek);
    }
    /* The bottom row stays empty: MIX is no longer a door (2026-09-26) — the
     * menu is the CONFIG bank's. */
}

/* The NO INSTRUMENT EDITOR screen: the bank header (track + instrument, like
 * every card), two centred lines, and a footer that names the one way on (the
 * old "PRESS BACK FOR / TRACK CONFIG" lines repeated it and were trimmed). */
function renderNoEditor() {
    clear_screen();
    kitUseLayout('bank');
    drawKitBankHeader(TRACK_MENU_TITLE, null, bankHeaderRight(false));
    kitHudTap('Message', { big: '', lines: ['No instrument editor', 'for ' + noEditorWords(S.track)] });
    centreText(MV_ROW1_Y - 8, 'NO INSTRUMENT EDITOR');
    centreText(MV_ROW1_Y + 2, 'FOR ' + noEditorWords(S.track).toUpperCase());
    fill_rect(0, MV_FOOTER_Y - 3, 128, 64 - (MV_FOOTER_Y - 3), 0);
    drawKitHintRow(MV_FOOTER_Y, [['CLK', 'MENU'], ['BACK', 'OUT']]);
}

/* One menu row as drawKitList draws it — the live menu (renderBlocks) and the
 * CONFIG bank's resting card (renderConfigCard) draw the SAME rows.
 * ⚠⚠ This builds a NEW object per row, so anything set on the pickRow has to
 * be forwarded EXPLICITLY. */
function pickRowCell(r, idx) {
    if (r.kind === 'buslevel') {
        /* `fmt` where the spec carries one — a bus VOLUME is a gain and
         * reads as one (GAIN_FMT), the same notation the slot's Volume row
         * and the knob read-out use. Sends and returns are 0..1 proportions
         * and stay a percentage, which is the default here. */
        return { label: r.label, hdr: true,
                 value: r.spec.toggle ? (r.val ? 'ON' : 'OFF')
                      : r.spec.fmt   ? r.spec.fmt(r.val || 0)
                                      : (Math.round((r.val || 0) * 100) + '%'),
                 editing: idx === S.pickRow && S.busLevelEditing };
    }
    if (r.kind === 'trackto') {
        const v = S.instrEditing ? S.instrSel : instrValueFor(S.track);
        const route = GS.trackRoute[S.track];
        /* A Schwung track names its GENERATOR (the door it opens); a Move
         * track its Move instrument; MIDI its channel or track. The ` >`
         * rides in the value like the old Move Generator row's did —
         * chevron and value are exclusive in drawKitList. */
        /* ⚠ A Conductor used to show '-' here because the row named a
         * DESTINATION and a Conductor has none. It names the TYPE too now,
         * and fmtInstr answers 'Conductor' — via instrValueFor, which tests
         * pad mode first. */
        let txt = GS.trackPadMode[S.track] === PMC ? fmtInstr(INSTR_CONDUCT)
                : padSampled(GS.trackPadMode[S.track]) ? fmtInstr(GS.trackPadMode[S.track] === PMS ? INSTR_SLICER : INSTR_AUDIO) + ' >'
                /* No generator yet reads as NOTHING, not "Schwung": the
                 * route is bookkeeping the user never chose (Josh,
                 * 2026-09-04) — what they have is no instrument. */
                : (route === 0 && !S.instrEditing) ? (r.gen ? fitRowModuleName(engineModuleDisplayName(r.gen), ' >') + ' >' : '--')
                : (route === 1 && !S.instrEditing) ? fmtInstr(v) + ' >'
                : fmtInstr(v);
        return { label: r.label, hdr: true,
                 value: S.instrEditing ? '[' + txt + ']' : txt };
    }
    if (r.kind === 'div') return { divider: true };
    if (r.kind === 'cfg') {
        /* Read LIVE through the row's own getter rather than from a cache
         * kept beside the list: these rows are rebuilt whenever the menu is,
         * and an index-aligned value array is exactly what goes stale when
         * the row set changes under it (which it does — pad mode and route
         * both add and remove rows here).
         * ⚠ While a commit-on-click row is being scrubbed the PREVIEW shows,
         * not the committed value — otherwise the screen would say Keys while
         * the cursor sits on Drums. */
        const editing = (idx === S.pickRow) && S.cfgRowEditing && S.cfgRowKey === r.spec.key;
        const v = (editing && S.cfgRowPreview !== null) ? S.cfgRowPreview : r.spec.get();
        return { label: r.label, hdr: true,
                 value: r.spec.fmt ? r.spec.fmt(v) : String(v),
                 editing };
    }
    /* Doors get the chevron drawKitList draws for a sub-row. They used to
     * fall through to the bare branch below, which sets neither value nor
     * chevron, so nothing on screen said they opened anything.
     * ⚠ `chevron` and `value` are mutually exclusive there (chevron wins),
     * which is why the Move Generator row carries its marker in the value
     * string instead — it has to show WHICH instrument it opens. */
    if (r.kind === 'settings' || r.kind === 'config' || r.kind === 'patches' || r.kind === 'modbus')
        return { label: r.label, hdr: true, chevron: true };
    if (r.kind !== 'block') return { label: r.label, hdr: true };
    /* A bypassed block still says what it holds — you need to know WHAT is
     * switched out — so the state rides as a prefix. Matches the host's 'B'. */
    const pre = r.bypassed ? 'B ' : '';
    return { label: r.label, hdr: true,
             value: pre + (r.name ? fitRowModuleName(engineModuleDisplayName(r.name), pre) : '-') };
}
/* A module's NAME as a list row's value (Josh, 2026-11-09: full names,
 * "shortened to fit whatever space there is"): drawKitList gives the value
 * the width it asks for and shrinks the LABEL, so the name self-limits to the
 * same cap the bus inserts use, `extra` (a mark beside it) included. */
function fitRowModuleName(name, extra) {
    const room = MOD_BUS_INSERT_VALUE_MAX_W - (extra ? mvWidth(String(extra)) : 0);
    let t = String(name || '').toUpperCase();
    if (mvWidth(t) <= room) return t;
    while (t.length > 1 && mvWidth(t) > room) t = t.slice(0, -1);
    return t.replace(/[^A-Z0-9]+$/, '') || t;
}

/* ⭑ THE CONFIG BANK's CARD (Josh, 2026-09-26: "it literally shows the menu
 * with the "click to enter" corner brackets and clicking allows you to navigate
 * and use the menu"): the menu's own header and rows, at rest — no cursor, the
 * door's corner brackets round the list, the AUTOMATION card's shape. A click
 * makes it live (VIEW_BLOCKS); Back from the live menu's top comes back here.
 * The bank has no knobs, so there are no cells. */
const CFG_LIST_TOP = 11;               /* the kit list's own default */
function renderConfigCard() {
    clear_screen();
    kitUseLayout('bank');
    drawKitBankHeader(TRACK_MENU_TITLE, null, bankHeaderRight(false));
    lastMenuHeader = { name: TRACK_MENU_TITLE, glyph: null, right: bankHeaderRight(false) };
    drawKitList(S.pickRows.map(pickRowCell), -1, { h: MV_FOOTER_Y - CFG_LIST_TOP });
    drawBrackets(0, CFG_LIST_TOP - 1, 128, MV_FOOTER_Y - CFG_LIST_TOP);
    drawKitHintRow(MV_FOOTER_Y, heldStepHints() || [['CLK', 'MENU'], ['BACK', 'OUT']]);
}
export function soundConfigCardForTest() {
    return { view: S.view, card: S.view === VIEW_CFGCARD, rows: S.pickRows.map((r) => r.kind) };
}

/* What renderBlocks last drew as its header — for tests; the kit's drawers
 * cannot be intercepted through an ES import. */
let lastMenuHeader = null;
export function soundMenuHeaderForTest() { return lastMenuHeader; }

function renderBlocks() {
    clear_screen();
    /* ⚠ BANK's map, explicitly. This screen is the last segment of the jog's
     * BANK cycle and wears the filled header, not sound mode's split one — and
     * since 2026-08-31 the two maps put the bar on different rows (7 vs 8), so
     * the clear below cleared the wrong row whenever the param editor had drawn
     * last. Selecting is not optional on any surface that reads a binding. */
    kitUseLayout('bank');
    /* A Move bus IS a track's screen, so it takes the track header too — the
     * Generator row already says which Move instrument. Only the GLOBAL buses
     * (Master/Send FX) keep their own title; they are not a track.
     * ⚠⚠ ROUND brackets, because the header font has no `[` or `]` — those
     * advance the cursor and draw NOTHING, so the title came out as
     * "TRACK 5  SETTINGS" with a hole where the brackets should be. Probed, not
     * guessed: that font inks ! # % ( ) + , - . / : < > ? and blanks the rest.
     * ⭑ The SMALL font does have square brackets, which is why the row edit
     * indicator ("[VALUE]") is unaffected — the two fonts differ.
     * ⚠ Width, against drawKitHeader's real limit (SCREEN_W - 4 = 124px): this
     * is 119px at every track number. The square-bracket form measured 125px
     * and would have lost its last letter even if the glyphs had existed. (An
     * earlier Move-bus title, "MOVE 2 - TRACK CONTROL", was 153px.) */
    if (S.bus && S.bus.kind !== 'move') {
        /* A GLOBAL bus (Master / Send FX) is not a track: its own title. */
        drawKitHeader(S.bus.title, false);
        lastMenuHeader = { name: S.bus.title, glyph: null, right: '' };
    } else {
        /* ⭑ The track header, exactly as a bank card wears it (Josh,
         * 2026-09-05: "sound menu should show the track number on the header
         * along with the instrument abbreviation just like track view banks"):
         * the audio glyph, the bank's name, and T<n>[ABBR] at the right through
         * the SAME helpers the cards use — bankHeaderRight reads the tick's
         * cached abbreviation, so nothing here costs a round-trip. This header
         * stands under the CONFIG / SOUND CONTROL stacks too (renderInChain
         * dims and stacks over it), so those screens carry it as well.
         * (Before: 'SOUND + CONFIG' with no track marker, 2026-08-23.) */
        /* ⭑ Named TRACK CONFIG, with no glyph (Josh, 2026-09-25: "change the
         * sound & config menu to TRACK CONFIG and get rid of the little icon on
         * the header left"). The MENU only: the SOUND+CFG bank card keeps its
         * own name and glyph. */
        drawKitBankHeader(TRACK_MENU_TITLE, null, bankHeaderRight(false));
        lastMenuHeader = { name: TRACK_MENU_TITLE, glyph: null, right: bankHeaderRight(false) };
    }
    /* The bank-position bar, continued: this screen is the LAST segment of the
     * jog's bank cycle, so it keeps the same indicator the clip banks carry —
     * the strip reads as one. Track flavour only (a session bus is not a bank),
     * and not for a Conductor track (its cycle has no sound bank; it can still
     * arrive here via Shift+Note). Row 9 is cleared first: the page bar's
     * segment gaps are UNPAINTED pixels, so anything already on the row would
     * fill them back in. */
    if (!soundIsGlobal() && GS.trackPadMode[S.track] !== PMC) {
        /* No rule and no indicator: this screen IS a bank, and both went with
         * the bank walk they described. The clear stays — it wipes whatever the
         * previous screen left on that row. */
        fill_rect(0, MV_BAR_Y, 128, 1, 0);
    }
    /* The rows: pickRowCell (above). */
    /* This screen was the TEST CASE for the menu type rule (2026-08-27); the
     * rule is drawKitList's default now, so there is nothing to pass.
     * ⭑ The FOOTER (Josh, 2026-09-04): the same pill band the bank cards wear,
     * saying what the click and the Shift chord do on the row you are on —
     * the two gestures with no on-screen trace. It POPS OVER the menu's foot
     * on the rows that carry the grammar (Josh: "pop up over the menu at the
     * bottom on items where it's relevant") — the list keeps all five rows,
     * and gives up the fifth only while the cursor is on such a row.
     * ⚠ The list STOPS at four rows while the band is up, rather than drawing
     * a fifth for the band to cover: the band starts 3 rows above the pills,
     * which is inside the fifth row, so that row's glyph tops showed above it
     * ("FX 3" as a sliver). Four rows keeps the same window (the cursor sits
     * two rows down either way), a scrollbar that ends above the band, and a
     * selected row that can never be the one under it. */
    const hints = menuRowHints(S.pickRows[S.pickRow]);
    drawKitList(S.pickRows.map(pickRowCell), S.pickRow, hints.length ? { visible: 4 } : {});
    if (hints.length) {
        fill_rect(0, MV_FOOTER_Y - 3, 128, 64 - (MV_FOOTER_Y - 3), 0);
        drawKitHintRow(MV_FOOTER_Y, hints);
    }
}

/* The sound menu's footer hints for ONE row — the decision, apart from the
 * drawing, so a test can pin it. Rows with the click/Shift+click grammar say
 * both; a row where only one of the two does anything says that one. */
function menuRowHints(r) { return followShift(menuRowHintsPlain(r)); }
/* Shift held: a row's SHFT gesture is the click now, so the row says CLK
 * <it> (Josh, 2026-11-16: "landing on a loaded instrument says
 * "shift:change" but when you hold shift, there's no hint to click to
 * change"). A row with no Shift gesture keeps its hints. */
function followShift(h) {
    if (!S.shiftHeld || !h) return h;
    const sh = h.find((x) => x[0] === 'SHFT');
    return sh ? [['CLK', sh[1]]] : h;
}
/* A chain list's footer opts: the box stops above the hint band (bottomY)
 * on a row whose Shift + click does something (Josh, 2026-11-16: macro legs,
 * presets, bus inserts — "add if we have room"); other rows keep the box. */
function chainHintOpts(h) {
    return h && h.length ? { bottomY: INSTR_BOTTOM_Y, hints: h } : undefined;
}
function menuRowHintsPlain(r) {
    if (!r) return [];
    if (r.kind === 'trackto') {
        /* A Conductor has nothing to ENTER, but Shift+click changes what it is —
         * and that is the only way out of Conductor, so it has to be advertised. */
        if (GS.trackPadMode[S.track] === PMC) return [['SHFT', 'CHANGE']];
        if (padSampled(GS.trackPadMode[S.track])) return [['CLK', 'EDIT'], ['SHFT', 'CHANGE']];
        const route = GS.trackRoute[S.track];
        if (route === 2) return [['SHFT', 'CHANGE']];            /* nothing to enter */
        if (route === 0 && !r.gen) return [['CLK', 'CHOOSE']];  /* no generator yet */
        return [['CLK', 'EDIT'], ['SHFT', 'CHANGE']];
    }
    if (r.kind === 'block') return r.name ? [['CLK', 'EDIT'], ['SHFT', 'CHANGE']] : [['CLK', 'ADD']];
    /* a Send row: the click takes the jog for its level, Shift + click opens
     * that send's effects (soundInput's _sendBus door) */
    if (r.kind === 'buslevel' && r.spec && (r.spec.key === 'send_a' || r.spec.key === 'send_b'))
        return [['CLK', 'EDIT'], ['SHFT', 'FX']];
    /* Doors, levels, dividers: no pop-up — the row shows what it does. */
    return [];
}
export function soundMenuHintsForTest() { return menuRowHints(S.pickRows[S.pickRow]); }

/* ⚠ RETIRED 2026-10-04 with the Session FX list (Josh: "No more session
 * effects menu"): no gesture rests on VIEW_BUSES now — soundEnterBuses
 * stages it for the queued bus entry, which runs before a render. This,
 * and the VIEW_BUSES jog / click / Back branches, are dead code kept for now. */
function renderBuses() {
    /* A FULL SCREEN, exactly the SOUND + CONFIG menu's dress (Josh,
     * 2026-09-01: "master send fx interface should be a menu just like
     * sound-config's, not a pop-up overlay on top of the bank card") — kit
     * header + kit list, no backdrop, no float. Its rows lead into bus
     * editors, which is the 08-27 criterion for a full screen anyway. */
    /* ⭑ Dressed like SOUND+CFG itself (Josh, 2026-09-24: "style it to look
     * more like sound menu. Put a divider between master effects the two send
     * effects"): the bank header with its glyph, rows in the menu's own case
     * rather than as titles, a rule under Master, and the click hint.
     * The divider is a DRAWN row only — the cursor still walks FX_BUSES, so the
     * rule is never a stop and click / Shift+click keep indexing the bus. */
    clear_screen();
    kitUseLayout('bank');
    drawKitBankHeader('SESSION FX', 'audio', '');
    fill_rect(0, MV_BAR_Y, 128, 1, 0);
    const { rows, sel } = busMenuRows();
    drawKitList(rows, sel, {});
    fill_rect(0, MV_FOOTER_Y - 3, 128, 64 - (MV_FOOTER_Y - 3), 0);
    drawKitHintRow(MV_FOOTER_Y, [['CLK', 'OPEN']]);
}
/* The Session FX list's row names, in the Sound menu's case. The bus screens
 * keep FX_BUSES' titles for their own headers. */
const BUS_MENU_LABEL = { master: 'Master FX', sendA: 'Send FX A', sendB: 'Send FX B' };
/* The drawn rows (a rule after Master) and which of them the cursor is on. */
function busMenuRows() {
    const rows = [], rowOf = [];
    FX_BUSES.forEach((b, i) => {
        if (i === 1) rows.push({ divider: true });
        rowOf[i] = rows.length;
        rows.push({ label: BUS_MENU_LABEL[b.id] || b.title, hdr: true, chevron: true });
    });
    return { rows, sel: rowOf[S.busIdx] || 0 };
}
export function soundBusMenuRowsForTest() { return busMenuRows(); }

/* What to CALL the block being edited.
 *
 * ⚠ Not `BLOCKS[S.blockIdx].label`. On a bus, S.comp is a prefixed component
 * (`move_fx:2:fx3`, `master_fx:fx1`) that appears nowhere in BLOCKS, so
 * blockIdx keeps whatever a TRACK context left in it — which is how a Move
 * bus's FX 3 picker came up headed "SYNTH - PICK" on hardware. Derive the label
 * from the component actually open. */
function blockLabel() {
    if (S.bus) {
        const tail = String(S.comp || '').split(':').pop();
        const n = /^fx(\d+)$/.exec(tail);
        return n ? ('FX ' + n[1]) : tail.toUpperCase();
    }
    return BLOCKS[S.blockIdx].label;
}

/* ---- overlay PICKERS -------------------------------------------------------
 *
 * Josh's rule (2026-08-27): a list where you are only MAKING A SELECTION floats
 * over the screen you came from, so you stay oriented; a list that leads to
 * submenus keeps the full screen, because there you need the room.
 *
 * Ruled in, one by one: the module browser (Generator / FX 1-4), the knob PARAM
 * picker, the LFO PARAM picker, and the MODULE-side preset list.
 * Ruled OUT, with reasons: the knob and LFO TARGET pickers ("it contains
 * submenus for each module"), the preset SOURCE menu (its rows open menus), and
 * the USER preset list (Shift edits presets there, so it is not selection-only).
 *
 * ⭑ INPUT IS UNTOUCHED. Each of these keeps its own VIEW_ state and every
 * handler it had — only the drawing changes. That is what makes the change
 * cheap and reversible: Back, jog and click mean exactly what they meant.
 *
 * ⭑ The backdrop is the screen you came FROM, so the overlay answers "what am I
 * choosing this for" with the thing itself instead of with a header — which is
 * why dropping the picker headers is a gain rather than a loss.
 * ⚠ Backdrops must be OUR OWN draws, never a hosted canvas: renderEdit hands the
 * whole frame to the module (`if (S.hosted && renderHosted()) return;`), and
 * compositing over a surface that paints everything itself is where this would
 * flicker. Every backdrop below is one of our list screens. */
function renderBrowse() {
    /* Over the block picker, so you can see WHICH block you are filling.
     * ⭑ When the browser was opened because the block was EMPTY, the backdrop's
     * header is overdrawn to say so — the caption sits ABOVE the overlay because
     * that band is the only space there is: the box starts at MV_ZOOM_Y (14) and
     * rows 8-13 are too few for a line of 7px text without clipping the box. */
    /* ⚠ The prompt (why the browser opened) rides the header band, which the
     * crumb bar now owns — so an EMPTY-block browse says so in the crumb rather
     * than over the backdrop. */
    /* A favorite is marked with a leading star. Not a checkbox: these rows are
     * modules you LOAD, and a checkbox would say the click toggles them when
     * the click loads them. */
    renderInChain(S.browseList.map(m => m.id === MOVE_ROW_ID
                      ? { label: String(m.name), indent: BROWSE_MOVE_INDENT, labelFont: 'small' }
                      : (mlIsFavorite(m) ? FAV_MARK : '') + loadedMark(m.loaded, String(m.name))),
                  S.browseIdx);
}

/* ── hosting a module's OWN canvas UI ──────────────────────────────────────
 *
 * For a module that DECLARES `capabilities.host_canvas_ui`, davebox runs its
 * real `bank_editor(ctx)` instead of re-drawing our adoption of it. One
 * renderer, so a module looks the same inside davebox as it does in the host.
 *
 * ⭑ Why this exists at all: `adoptKitStructure` can only carry DATA. A module's
 * header FUNCTION, its cellViz, browse picker and icons are CODE and die at
 * that boundary — which is why a hosted DR32 page could not say which pad it
 * was editing, however much we widened the adoption.
 *
 * The ctx is small (measured against canvaskit v38): fillRect, setPixel,
 * drawRect, print, measureText, getParam, setParam, getValue/setValue, plus
 * width/height/state. The kit REPLACES print/measureText with its own pixel
 * font on first draw, so ours only have to exist.
 *
 * ⚠ We track a contract we do not own. That is exactly why hosting is opt-in:
 * a module reaching past this surface must fail on its author's terms, not
 * silently inside our shell.
 *
 * Cost, MEASURED on device (2026-07-31, on-screen HUD — the log path would have
 * inflated the very frames under test): the whole render is **under the 1 ms
 * clock resolution**, ~20 µs/frame, with no frame in a 48-sample window
 * reaching 1 ms. The real cost is param reads at ~2.6 ms each, and the kit's
 * own cache keeps those to the 24-frame flush (0.38/frame on DR32's page) —
 * traffic davebox largely pays already. This was mispriced twice by inference
 * before anyone measured it; do not re-guess it. */
function hostedCtx() {
    if (S.hostedCtx) return S.hostedCtx;
    const ctx = {
        width: 128, height: 64,
        /* The kit persists its own bank index through getValue/setValue and
         * re-seeds from it in onOpen. Keep it on OUR state so a block reopen
         * lands where the user left it. */
        state: {},
        setPixel: (x, y, v) => set_pixel(x | 0, y | 0, v ? 1 : 0),
        fillRect: (x, y, w, h, v) => fill_rect(x | 0, y | 0, w | 0, h | 0, v ? 1 : 0),
        drawRect: (x, y, w, h, v) => draw_rect(x | 0, y | 0, w | 0, h | 0, v ? 1 : 0),
        print: (x, y, t, c) => print(x | 0, y | 0, String(t), c ? 1 : 0),
        measureText: (s) => (typeof text_width === 'function'
            ? text_width(String(s)) : String(s).length * 6),
        /* Same verify-and-rewrite contract as the generated EDIT view: the
         * kit's 2x/sec cache flush re-reads every key, and a flush landing
         * after a write the mailbox LOST is exactly the hosted flavour of
         * "the knob resets". Reads serve the in-flight value until the
         * verifier confirms it; writes enter the ledger. */
        getParam: (k) => {
            const w = inflightFor(S.slot, S.comp, k);
            return w ? String(w.val) : engineGet(S.slot, S.comp, k);
        },
        setParam: (k, v) => {
            const r = engineSet(S.slot, S.comp, k, String(v));
            trackInflight(S.slot, S.comp, k, String(v));
            return r;
        },
        /* The canvas persists its own bank index through these. Keyed per
         * MODULE so reopening a block returns to the page you left it on —
         * S.hostedValue used to be a single slot wiped by hostedReset(), so
         * onOpen re-seeded from a value that had just been cleared and every
         * open landed on bank 0. */
        getValue: () => String(S.hostedPage[hostedPageKey()] || '0'),
        setValue: (v) => { S.hostedPage[hostedPageKey()] = String(v); },
        /* The canvas script's own path (stock's ctx.sourcePath). Looked up
         * once: the ctx lives as long as this block's hosting does. */
        sourcePath: () => {
            if (srcPath === null) srcPath = engineCanvasScriptPath(S.comp, S.moduleId) || '';
            return srcPath;
        },
    };
    let srcPath = null;
    S.hostedCtx = ctx;
    return ctx;
}

/* Drop the hosted ctx when the block changes — its param cache, its bank index
 * and the kit's own per-ctx install all belong to the module we were editing.
 * Carrying them into the next one is the classic display-desync. */
/* Identity of "which module's page am I remembering?" — the block AND the
 * module in it, so swapping a module does not inherit the old one's page. */
function hostedPageKey() {
    return S.slot + ':' + S.comp + ':' + (S.moduleId || '');
}

function hostedReset() {
    S.hostedCtx = null;
    S.hostedOpened = false;
    /* NOT S.hostedPage — that is the whole point: it must OUTLIVE a reset, or
     * the canvas forgets its page every time discovery runs. */
}

/* Tell a hosted canvas it has been opened, once per block.
 *
 * The kit's onOpen re-seeds its state from the persisted value, so without this
 * the canvas always opens on bank 0 instead of where you left it — and a module
 * that does other setup there would simply never get it. Fired lazily on the
 * first draw rather than at discovery, because the ctx does not exist until
 * then. */
function hostedOpen(ctx) {
    if (S.hostedOpened || typeof S.hosted.onOpen !== 'function') return;
    S.hostedOpened = true;
    try { S.hosted.onOpen(ctx); } catch (e) { /* a bad onOpen must not kill the page */ }
}

/* Offer Back to a hosted canvas before davebox acts on it.
 *
 * The kit consumes Back ONLY while one of its own modals is open (its text
 * field, a picker) and declines at rest — the same consume-only-when-meaningful
 * rule as the jog click. Without this a module's popup has no cancel path: Back
 * would close davebox's screen out from under an open field.
 *
 * Returns true when the module took it. */
function hostedBack() {
    if (!S.hosted || S.view !== VIEW_EDIT) return false;
    if (typeof S.hosted.handleBack !== 'function') return false;
    try {
        if (S.hosted.handleBack(hostedCtx()) === true) { S.dirty = true; return true; }
    } catch (e) { /* declining is the safe default — never trap the user */ }
    return false;
}

function renderHosted() {
    const ov = S.hosted;
    try {
        hostedOpen(hostedCtx());
        ov.draw(hostedCtx());
        return true;
    } catch (e) {
        /* A throwing overlay must not take the whole editor down. Fall back to
         * the adopted banks for the rest of this block, and say so — silently
         * degrading would leave the author with no signal at all. */
        S.hosted = null;
        try { console.log('davebox: hosted canvas draw failed, adopting instead: ' + e); }
        catch (e2) { /* logging is best-effort */ }
        return false;
    }
}

/* The hint row for a MODULE EDITOR page. Different screen, different gestures —
 * every pair below is soundOnCC's, not the track view's, and the two rows
 * deliberately do not match:
 *
 *   JOG  PAGE     the jog walks S.bankIdx across this module's banks. It is
 *                 PAGE and not BANK because in here a "bank" is one page of one
 *                 module's params, where in the track view it is the whole
 *                 card you are looking at. The word follows the thing.
 *   SHFT SECT     Shift+jog jumps SECTIONS -- and only exists when the module
 *                 HAS more than one (S.sections.length > 1), which is exactly
 *                 the branch condition. A single-section module gets no hint,
 *                 because Shift+jog there falls through to stepping the track.
 *   CLK  PRESETS  jog click opens the preset browser. On an EMPTY block there
 *                 are no presets to offer and the click browses MODULES
 *                 instead, so the word changes with the destination
 *                 (`S.moduleId ? presets : browse`).
 *   BACK OUT      Back rises one level, out of the editor to the block picker.
 *
 * ⚠ MUTE+click bypasses a block, but only in VIEW_BLOCKS -- not here -- so it
 * is not hinted here. Hinting a gesture one screen up is the same failure as
 * inventing one.
 * ⚠ Knob touch/turn edits the value under your finger. Not hinted: the eight
 * knobs ARE the page, and a row of pills is for the gestures that are not
 * self-evident. */
function editHints() {
    /* ⚠⚠ ORDERED BY WHAT HAS NO ON-SCREEN TRACE, which is NOT the same as the
     * track view's order and is the one place these two rows deliberately
     * disagree. The flow budget is 86px (see hintPairWidth) and CLK PRESET
     * alone is 52, so this row shows ONE pair plus BACK. The one it shows must
     * therefore be the one nothing else says:
     *   · the PAGE BAR is already drawn above these cells and already
     *     advertises that the jog walks pages, so JOG PAGE is the redundant
     *     hint here — it goes last.
     *   · the click and the Shift chord have no visual trace whatsoever.
     * On the track view the jog opens a PICKER rather than stepping a page, so
     * there it leads. */
    /* ⭑ A HELD STEP changes what the jog does (spec §2): it REVEALS the step's
     * page instead of paging — and that has no on-screen trace, so the pair
     * leads. JOG PAGE, which the hold suspends, is not shown. */
    const held = heldStepHints();
    if (held) return held;
    /* Shift + jog walks sections only on a global bus editor; on a track it
     * switches track (soundInput declines it), so a track never says SECT */
    const sect = soundIsGlobal() && S.sections.length > 1;
    if (sect && S.shiftHeld) return [['JOG', 'SECT'], ['BACK', 'OUT']];
    const hints = [['CLK', S.moduleId ? 'PRESET' : 'BROWSE']];
    if (sect) hints.push(['SHFT', 'SECT']);
    hints.push(['JOG', 'PAGE']);
    hints.push(['BACK', 'OUT']);
    return hints;
}

/* One section id per BANK, in bank order — the page bar's separator map.
 * Derived from the same S.sections the Shift picker uses, so the bar and the
 * picker can never describe different structure. */
function pageGroups() {
    if (!S.sections || S.sections.length < 2) return null;
    const out = new Array(S.banks.length);
    for (let i = 0; i < S.banks.length; i++) out[i] = activeSection(S.sections, i);
    return out;
}

/* ===========================================================================
 * THE MODULE EDITOR — stock's, wired to davebox's views
 *
 * Josh, 2026-08-31: "when i'm in davebox's module editing interface i want it
 * to be no different than when i'm in stock's module editing interface."
 *
 * What davebox contributes is ONLY the wiring: which slot/component is being
 * edited, where the values come from, where Back goes. Everything you see and
 * touch inside is the vendored binding's.
 *
 * ⚠⚠ THIS COMMENT SAID "OFF BY DEFAULT" WHILE THE FLAG WAS `true`, and it said
 * so for long enough that an audit found it before a reader did. The grid IS the
 * shipped editor. `renderEdit` below is the FALLBACK — reached when the grid
 * declines a page, or when ppApplies() says no — not the default.
 *
 * ⭑ AND THE PRECONDITION IT NAMED WAS NEVER DISCHARGED, which is the part worth
 * keeping. It said "before removing the flag: MEASURE THE TICK on device",
 * because a blocked tick overflows the input ring and drops MIDI RELEASES
 * ([[schwung-blocked-tick-drops-midi-releases]]). The flag went to `true`
 * without that measurement — and the measurement, when it finally arrived on
 * 2026-09-07, found dr32's send picker spending 2916 blocking reads in ONE tick
 * (~8.4 s) from 112 planning passes. The comment predicted the exact failure and
 * was overtaken anyway.
 *
 * ⭑ SO THE WARNING STANDS, restated as a live rule rather than as a gate on a
 * flag that is already open: this path is measured by the read meter and by
 * `tests/js/test_read_budget.mjs`, whose caps exist to fail when a screen starts
 * asking the engine more than its budget. Do not raise a cap to make a screen
 * pass. Both paths stay whole; the flag comes out with ui_discover's bank model
 * when the swap is finished. */
const PP_EDITOR = true;

/* The uncached two-step read. Unchanged: ask the target, and for targets that
 * do not implement `:modulated`, infer it by comparing the live value against
 * its `:base`. ⚠ A missing `:base` means NOT modulated, never "assume yes" —
 * the mark has to mean something. */
function ppReadModulated(slot, fullKey) {
    const flag = engineGetChainParam(slot, fullKey + ':modulated');
    if (flag === '1') return true;
    if (flag === '0') return false;
    const base = engineGetChainParam(slot, fullKey + ':base');
    if (base === null || base === undefined || base === '') return false;
    const live = engineGetChainParam(slot, fullKey);
    return live !== null && live !== undefined && live !== base;
}

let ppOn = false;
/*
 * The grid was asked to draw and said no.
 *
 * ⚠⚠ WHY THIS EXISTS. `drawParamPages()` returns false for a page kind it does
 * not draw, and davebox fell through to its OWN editor while leaving `ppOn`
 * true — so the screen was davebox's and the KNOBS were still the grid's. You
 * look at one editor and turn the parameters of another, invisibly. The host
 * does not have this: it calls `enterHierarchyEditorFromParamPages()` on the
 * same decline, which hands the component over properly.
 *
 * ⭑ Recorded in the DRAW and acted on by `ppSync`, which is already the one
 * owner of "should the grid be up". Tearing down from inside a draw would give
 * the frame a side effect and put a second owner on the same state.
 */
let ppDeclinedDraw = false;
/* ⭑ THE DIVE-OUT LATCH, and it mirrors the host's `suppressParamPagesOnce`
 * exactly. A param the grid will not turn hands off to davebox's own editor —
 * which is the SAME view the grid would otherwise claim, so without this the
 * reconcile below would re-enter the grid on the very next tick and the dive
 * would bounce straight back. Cleared by the entry it suppresses, never by
 * anything else, so it cannot leak into a later unrelated open. */
let ppSuppressOnce = false;
/* A Back PRESS the editor consumed, whose RELEASE davebox must not act on. */
let ppAteBackPress = false;
/* We left the grid for davebox's own editor via openParamEditor, so Back there
 * returns to the grid rather than out of module edit. */
let ppDivedOut = false;
/* ⭐⭐ THE SCREEN THE MODULE EDITOR SENT YOU TO, if any.
 *
 * ONE crumb for every one of them, not one per screen. Josh has said it as many
 * ways as it can be said — "the editor should follow stock", "no different than
 * stock" — and stock's rule is simply that a screen you reached FROM the editor
 * belongs to the editor: Back steps back into it, and it draws as a full screen
 * the way stock's do.
 *
 * ⚠ I fixed the preset list with a crumb of its own and was about to add a
 * second for the module browser. That is how this ends up being reported screen
 * by screen: the rule is general, so the crumb is general. Anything the editor
 * opens sets this, and both the Back path and the renderer read it. */
let ppErrandView = null;
/* { slot, comp, key } — a lane jump's request to open the editor on the page
 * holding `key` (soundJumpToParam); consumed by the next ppSync entry. */
let ppJumpKey = null;

/*
 * The file browser is up ON AN ERRAND FROM THE WAVE EDITOR, and Back or a pick
 * belongs to that screen rather than to davebox's own tree.
 *
 * ⚠⚠ WITHOUT THIS BOTH EXITS STRAND YOU. `VIEW_FILE`'s Back steps to
 * `VIEW_MENU` and `fileActivate` lands there too — davebox's hierarchy menu,
 * which you did not come through, whose `S.menuRowsCache` was never built
 * because the dive out of the grid never asked for a discover. You pick a
 * sample and arrive at an empty list, with the waveform you were looking at
 * gone.
 *
 * ⭑ The editor is deliberately left OPEN underneath (no `wavEditClose`), so
 * coming back is a view change and nothing has to be rebuilt. Its own
 * `refreshSourcePath` notices the new value on the next tick and re-streams
 * the peaks, which is exactly the point of having gone.
 */
let wavErrand = false;
/*
 * The file browser is up ON AN ERRAND FROM THE PARAM GRID (a click on a
 * filepath cell), and both its exits belong to the grid.
 *
 * ⚠⚠ WITHOUT THIS, reported from the device: picking a kit "sends you to a
 * screen that says NO PARAMS, and backing out of that sends you to
 * T1 > DR32 > PRESETS, and backing out of THAT puts you on main." Three screens
 * the user never asked for, because `fileActivate` lands on VIEW_MENU — the
 * bank editor's menu, whose banks were never discovered on this path, so it has
 * nothing to show — and Back from there walks davebox's OWN tree instead of the
 * one the user walked.
 */
/* Values read to answer a `visible_if` gate, for the length of ONE TICK.
 *
 * ⚠ Keyed by the RESOLVED key (`pad3_type`), which is what the read uses — not
 * by the listed key the grid's own cache is keyed on. Mixing the two is how the
 * cache above missed every time before #440.
 *
 * ⚠ THE BUS IS IN THE KEY TOO, and that is hardening rather than a fix for a
 * known break. Every bus sets `S.slot = 0`, which is also a real track slot;
 * they stay distinct only because a bus component always carries its prefix
 * (`master_fx:fx1`, `send_fx:a:fx1`) and never a bare `fx1`. That invariant
 * holds today and nothing states it, so the key does not depend on it.
 *
 * ⚠⚠ THE SLOT AND COMPONENT ARE IN THE KEY, not merely assumed to be stable.
 * Relying on the clears alone would leave one hole: `soundRetarget` moves
 * `S.slot` in the middle of a tick, so a gate evaluated after it would be
 * answered from the PREVIOUS track's value — a wrong set of controls on screen,
 * with nothing logged. Putting the addressing in the key makes that
 * unrepresentable instead of making it somebody's job to remember. */
const ppCondReads = new Map();
const ppCondReadKey = (fullKey) =>
    S.slot + '\u0000' + (S.bus ? S.bus.id : '') + '\u0000' + S.comp + '\u0000' + fullKey;

/*
 * Is this parameter being driven by a modulator right now — the dot on the cell
 * and the `~` on its label.
 *
 * ⚠ HALF THE SETTLED EDITOR'S READS WERE THIS. The measured budget for a
 * settled editor is 1.78 blocking reads per tick, and asking `<key>:modulated`
 * was about half of it — for an answer that changes only when a ROUTING
 * changes, which is a deliberate act, not something that drifts.
 *
 * ⚠⚠ A LONGER LIFETIME THAN THE GATES, and my first attempt got this wrong in
 * a way worth recording: I gave it the gates' per-tick lifetime "for symmetry"
 * and it saved NOTHING — measured, still 1.78 reads/tick with
 * `<key>:modulated` still top of the histogram. The two caches answer different
 * shapes of question. A gate is asked many times INSIDE one tick (once per
 * param per planning pass), so a per-tick memo collapses it. Modulation is
 * asked about once per tick already, so a per-tick memo collapses nothing.
 *
 * So this one is invalidated by WRITES — which is where a routing actually
 * changes — plus a slow sweep as the safety net for a routing the module
 * changed on its own. ⚠ The sweep is not decoration: without it a module that
 * moves its own modulation would show a stale dot until the next write, which
 * could be never.
 */
const ppModReads = new Map();
const PP_MOD_SWEEP_TICKS = 120;         /* ~1.3s at a 10.6ms tick */

/* Gates: emptied every tick AND on every write. */
function ppCondReadsDrop() {
    if (ppCondReads.size) ppCondReads.clear();
}

/* Modulation: emptied on every write, and swept periodically. NOT per tick —
 * that is the whole point, and it is why these are two functions rather than
 * one. */
function ppModReadsDrop() {
    if (ppModReads.size) ppModReads.clear();
}

/*
 * ⭐⭐ INVALIDATE AT THE BINDING, NOT AT THE CALL SITES — the same reasoning the
 * read meter uses for counting, and for the same reason: a call site you forget
 * is a call site you do not see.
 *
 * ⚠⚠ THIS REPLACES A COMMENT THAT WAS FLATLY FALSE. It claimed the drop covered
 * "queueWrite, the module itself, and a reload_level re-plan". It covered
 * `queueWrite` and nothing else, and `queueWrite` only QUEUES — the engine write
 * happens later in `drainAndVerifyWrites`, so the forced re-read returned the
 * value from BEFORE the write and memoised that across it. Meanwhile the paths
 * the comment named by name are exactly the ones that bypass the queue and call
 * `engineSet` directly: `reload_level` on a knob turn, the baked-preset
 * scan/audition (which rewrites the whole param set, gate drivers included), and
 * the hosted canvas. Every one of them could leave a gate answering from a stale
 * value, and `replanIfCondition` CACHES the resulting plan — so the wrong set of
 * cells stays on screen until the next condition change, not for a frame.
 *
 * Wrapping the write bindings makes the question moot: if a value reached the
 * engine, the gates forget.
 *
 * ⚠⚠ BOTH BINDINGS, and the second one is not decoration. An earlier version of
 * this wrapped `shadow_set_param` alone while the comment claimed "if a value
 * reached the engine, the gates forget" — and `ui_automation.mjs` writes chain
 * params through `shadow_set_params`, the BULK binding, on the automation
 * playback path. So an automated gate driver moved without the gates forgetting.
 * ⭑ That is the same failure as the comment this block replaced, one revision
 * later: a claim written as absolute, with one path it did not cover. Stating an
 * invariant is not establishing it.
 *
 * ⚠ Idempotent — `init()` re-runs in the same runtime on resume, and a second
 * wrap would be harmless but pointless.
 */
let ppWriteHookInstalled = false;
export function installGateMemoInvalidation() {
    if (ppWriteHookInstalled) return false;
    const one = globalThis.shadow_set_param;
    const many = globalThis.shadow_set_params;
    if (typeof one !== 'function' && typeof many !== 'function') return false;
    ppWriteHookInstalled = true;
    if (typeof one === 'function') {
        globalThis.shadow_set_param = function () {
            ppCondReadsDrop(); ppModReadsDrop();
            return one.apply(this, arguments);
        };
    }
    if (typeof many === 'function') {
        globalThis.shadow_set_params = function () {
            ppCondReadsDrop(); ppModReadsDrop();
            return many.apply(this, arguments);
        };
    }
    return true;
}

let ppFileErrand = false;

/* Does the editor currently have a layer of its own for Back to close — an open
 * picker, or a menu/preset page you have entered? Only then does Back belong to
 * it; otherwise leaving is davebox's decision. */
function ppHasLayer() {
    if (!ppOn) return false;
    if (paramPagesPickerOpen()) return true;
    return paramPagesMenuEntered();
}

/* Where the editor applies.
 *
 * ⭑ SESSION BUSES USE IT TOO (Josh, 2026-09-02: "master/send effects should use
 * the same editor as track effects"). An FX insert on Master or Send A/B is an
 * ordinary audio_fx module with the same `ui_hierarchy` a chain slot's is, so
 * there was never a technical reason it planned differently — it simply was not
 * wired when the grid was imported ("SLOT CHAIN ONLY", dc9705c0), because
 * upstream had not wired Master FX either at our watermark. The visible effect
 * is parity: the trailing My Presets / Module pages appear at the end of the
 * jog walk instead of hiding behind a jog-click, `visible_if` starts folding
 * controls away, and the knob rings light.
 *
 * ⭐⭐ AND MOVE BUSES TOO, as of Josh's 2026-09-06 ruling: "param pages should be
 * the model for module editing across the board." The bus gate is GONE, not
 * widened — there is no flavour of bus left that edits an insert differently.
 * Until now the same reverb wore the grid on Master and the older list editor
 * on a track's Move FX bus, which the previous note here called "a known
 * inconsistency"; that is what the ruling closes.
 *
 * ⚠ WHAT KEEPS MOVE'S OWN VOICE OUT is not the bus, and never was — it is
 * `S.moduleId`. Move's generator is reached through the `trackto` (Instrument)
 * row, which hands over to co-run and never enters VIEW_EDIT with a module
 * loaded, so there is nothing for `runDiscovery` to name and the term below is
 * false on its own. The bus test was standing in front of a check that already
 * held, which is why removing it is safe rather than merely permitted.
 *
 * ⚠ And not a module drawing its OWN canvas, which already owns the whole frame. */
/*
 * 🅿️ PARKED, DELIBERATELY (Josh, 2026-09-07: "leave it alone but leave it
 * recorded") — DO NOT "tidy" this by adding `paramPagesEnabled()`.
 *
 * This gate never consults Schwung's own **Param View** setting (Global
 * Settings → Display → Param View), which chooses the knob GRID or a scrolling
 * LIST for module parameters. The shared library already answers it —
 * `paramPagesEnabled()` in binding_movy.mjs — so wiring it in here is a
 * one-line change, and that is exactly the trap.
 *
 * ⚠⚠ ONLY THE GRID ANNOUNCES. `announce()` (shared/screen_reader.mjs) fires
 * whenever the display mode says so, which holds during an SA session, so the
 * shared grid DOES speak inside dAVEBOx — but `davebox/ui/` contains no
 * screen-reader code of its own. Honouring the setting wholesale would move a
 * speech user from "a screen that announces a page" to one that announces
 * NOTHING. That is a regression the setting never asked for.
 *
 * Three ways back in, when we return to it: honour it for everyone · honour it
 * only when speech is off · or give davebox's own editor an announce path FIRST
 * and then honour it unconditionally. The third is the only one that costs a
 * speech user nothing.
 */
function ppApplies() {
    return PP_EDITOR && S.active && S.slot >= 0 && !S.hosted && !!S.moduleId;
}

/* ⚠ THE PREFIX IS S.comp, AND THAT IS LOAD-BEARING. The binding hands the io
 * FULL keys (`${prefix}:${param}`) — including its own `${prefix}:is_loading`
 * probe. Passing S.comp makes every key exactly what davebox already addresses
 * with engineGet(slot, comp, key), so the split below is exact rather than a
 * guess. ⚠ Do NOT split on the first ':' instead: a component key can itself
 * contain one (`send_fx:a`), so the only safe split is stripping the prefix we
 * chose. */
function ppBare(fullKey) {
    const p = S.comp + ':';
    const k = String(fullKey);
    return k.startsWith(p) ? k.slice(p.length) : null;
}

/* Reconciled in ONE place rather than at the five sites that set VIEW_EDIT: the
 * editor's lifetime is a function of what is on screen, and a reconcile cannot
 * be forgotten by a new call site the way five enter() calls can. */
/* Screens the EDITOR opened and will come back from. While one is up the
 * controller must stay alive: it owns the page position, the staggered read
 * cursor and the enum commit path, and tearing it down to rebuild it on return
 * would land you on page 1 of a module you were nine pages into. */
function ppOwnsView() {
    return S.view === VIEW_ENUM && S.enumPick && S.enumPick.from === VIEW_EDIT;
}

/* The page you were on when you left, so a preset errand returns you there
 * rather than to page 1 of a module you were nine pages into. Upstream restores
 * by NAME for the same reason — after a rebuild every index has moved. */
let ppRestorePage = null;      /* { slot, comp, name } */

/* ⚠ THE PAGE NAME IS ONLY MEANINGFUL FOR THE COMPONENT IT CAME FROM. Restoring
 * "Filter 2" into a different module is at best a miss and at worst a silent
 * landing somewhere you did not ask for, so the crumb carries its own address
 * and is ignored unless it matches. */
function ppRestoreFor(slot, comp) {
    const r = ppRestorePage;
    return (r && r.slot === slot && r.comp === comp) ? r.name : null;
}

/* THE LANE IN FOCUS on the editor (a jump from the AUTOMATION bank, Josh
 * 2026-09-25): the lane's cell on the visible page is HIGHLIGHTED (it had a
 * lock corner until Josh, 2026-09-26: "we can do away wiht the corner mark"),
 * and while a step is held it shows what the lane plays there. Set every
 * tick the grid is up — the page, the held step and the value all move — and
 * cleared the moment there is nothing to show. */
let ppFocusDec = null;
/* The ROW (0 top, 1 bottom) of the focused lane's knob on the visible page,
 * or -1: the AUTOMATION lane's page graph covers the other half. */
let ppFocusRow = -1, ppFocusKnob = -1;
export function soundLaneFocusRow() { return ppOn && !ppDeclinedDraw ? ppFocusRow : -1; }
/* ⭑ THE EDITOR AS A LANE'S VIEW — a step held from the AUTOMATION lane, or
 * a Shift + click there (Josh, 2026-10-22: "prevent paging around a module
 * editor while in step held mode and ... block other params from being
 * turned. b/c in that mode only the lane you're holding the step on is
 * relevant" · "same behavior needs to happen on shift+click automation param
 * view"): the page stays, only the lane's own knob turns, and the footer says
 * what a Shift tap does while a step is held, else that Back goes back. */
function ppLaneLocked() {
    if (!ppOn) return false;
    if (GS.heldStep >= 0 && GS.heldStepAuto && autoHoldJumpActive()) return true;
    return autoLanePinActive();
}
function ppLaneFooter() {
    fill_rect(0, MV_FOOTER_Y, 128, 64 - MV_FOOTER_Y, 0);
    drawKitHintRow(MV_FOOTER_Y, GS.heldStep >= 0 ? [autoShiftHint()] : [['BACK', 'OUT']]);
    /* A refused knob says why, in the header (Josh, 2026-10-22: "show
     * something when non-operative params are turned that indicates they
     * can't be set there. header seems like the place"): the band inverted,
     * as a touched knob's is, naming the one parameter that can be. */
    if (ppOnlyUntil > GS.clockMs) {
        const f = autoLaneFocus();
        const lbl = f ? automationTargetLabel(f.target) : '';
        const name = lbl.slice(lbl.lastIndexOf('>') + 1);
        fill_rect(0, 0, 128, 7, 1);
        fill_rect(0, 0, 1, 1, 0); fill_rect(127, 0, 1, 1, 0);
        fontPrint4x5(2, 1, (name + ' ONLY').toUpperCase(), 0);
    }
}
/* ⭑ THE SEQUENCER'S PAGE BAR IN THE EDITOR'S FOOTER while the transport runs
 * (Josh, 2026-10-24, mockup B: "a very thin playback/page indicator bar at the
 * bottom of the module editors when transport is running"). The footer's hint
 * pills give way to the track overview's own bar — viewed page solid, playing
 * page outlined, the playhead — and come back on stop. Only on the editor's
 * page itself: a pinned lane's footer (ppLaneFooter) says what the keys do in
 * that mode and wins; an open picker or entered menu is a layer whose hints
 * matter; the enum peek covers the page and must not be drawn over. The
 * session buses have no track, so no bar.
 * Exported because the arrows' SEQUENCER PAGE card (ui_input_cc) stands down
 * while this is up: the bar already shows the page the press moved to. */
export function soundPageBarShown() {
    return !!(S.active && ppOn && !ppDeclinedDraw && S.view === VIEW_EDIT && !S.hosted &&
              GS.playing && !soundIsGlobal() && S.track === GS.activeTrack &&
              !ppLaneLocked() && !ppHasLayer() && !paramPagesOverlayShown());
}
function ppPageBarFooter() {
    fill_rect(0, MV_FOOTER_Y, 128, 64 - MV_FOOTER_Y, 0);
    drawTrackPageBar(GS.activeTrack, MV_FOOTER_Y + 1);
}
/* What the footer bar showed when last drawn ('' = not up): the editor is not
 * redrawn every tick, so it is marked dirty exactly when the bar would change
 * — the playhead's step, the viewed page, the window, or the bar coming and
 * going (Play, Stop, a picker opening). */
let ppBarSig = '';
function ppPageBarSync() {
    const sig = soundPageBarShown() ? trackPageBarSig(GS.activeTrack) : '';
    if (sig !== ppBarSig) { ppBarSig = sig; S.dirty = true; }
}
/* Until when the header says "<PARAM> ONLY" (a refused knob turn), or 0. */
let ppOnlyUntil = 0;
const PP_ONLY_MS = 1200;
export function soundLaneOnlyShownForTest() { return ppOnlyUntil > GS.clockMs; }
function ppFocusSync() {
    ppFocusRow = -1; ppFocusKnob = -1;
    if (ppOnlyUntil && ppOnlyUntil <= GS.clockMs) { ppOnlyUntil = 0; S.dirty = true; }
    /* A new editor starts with no decorations: forget what the last one had. */
    if (!ppOn) { ppFocusDec = null; return; }
    let dec = null;
    const act = S.track === GS.activeTrack;
    const f = act ? autoLaneFocus() : null;
    const fk = f ? f.target.slice(f.target.indexOf(':') + 1) : null;
    for (let k = 0; act && k < 8; k++) {
        const key = paramPagesFullKeyAt(k);
        if (!key) continue;
        if (key === fk && ppFocusRow < 0) { ppFocusRow = k < 4 ? 0 : 1; ppFocusKnob = k; }
        /* While a step is held, every parameter with a lane shows what it
         * plays there; the lane a jump came from is highlighted. */
        const hv = autoHeldValue(S.slot + ':' + key);
        const d = key === fk ? { highlight: true } : {};
        if (hv) d.value = hv.wire;
        if (d.highlight || hv) (dec || (dec = {}))[k] = d;
    }
    const sig = dec ? JSON.stringify(dec) : null;
    if (sig === ppFocusDec) return;
    ppFocusDec = sig;
    paramPagesSetDecorations(dec);
    S.dirty = true;
}
function ppSync() {
    if (ppSuppressOnce && S.view === VIEW_EDIT) {
        /* Consumed on arrival, not on departure: the dive target IS VIEW_EDIT,
         * so the first tick back here is the one that must not re-enter. */
        ppSuppressOnce = false;
        if (ppOn) { exitParamPages(); ppOn = false; ppEditLatched.clear(); S.dirty = true; }
        return;
    }
    /* ⚠ A grid that cannot draw this page does not get the input for it either.
     * The flag is sticky for as long as this component's editor is open — the
     * page it declined is still the page it would be handed — and is cleared
     * when the editor is entered afresh (openBlock) or left below. */
    const want = ppApplies() && !ppDeclinedDraw
        && (S.view === VIEW_EDIT || (ppOn && ppOwnsView()));
    if (want && !ppOn) {
        /* A lane jump asked for the page holding one parameter (once). */
        const jk = (ppJumpKey && ppJumpKey.slot === S.slot && ppJumpKey.comp === S.comp) ? ppJumpKey.key : null;
        ppJumpKey = null;
        enterParamPages(S.slot, S.comp, S.comp, jk ? null : ppRestoreFor(S.slot, S.comp), ppIo(), {
            label: modLabel(),
            /* Back leaves the editor for the block picker — davebox's own
             * destination, unchanged from what renderEdit's footer promises. */
            returnView: VIEW_BLOCKS,
            onExit: () => { ppOn = false; ppEditLatched.clear(); },
        }, jk ? { key: jk } : undefined);
        ppOn = true;
        ppVisit++;          /* a new visit re-asks a widget load that failed */
        engineCanvasNewVisit();   /* ...and a module page that threw or had no drawPage */
        S.dirty = true;
    } else if (!want && ppOn) {
        /* Remembered BEFORE the exit — the page is the controller's, and it is
         * gone once the controller is. */
        const pg = currentParamPage();
        ppRestorePage = (pg && pg.name) ? { slot: S.slot, comp: S.comp, name: pg.name } : null;
        exitParamPages();
        ppOn = false; ppEditLatched.clear();
        S.dirty = true;
    }
    /* Left the editor entirely: the decline belonged to that entry. */
    if (S.view !== VIEW_EDIT && !(ppOn && ppOwnsView())) ppDeclinedDraw = false;
    ppFocusSync();
    ppPageBarSync();
}

/* ---- module-supplied in-grid widgets (upstream #420 / #450 / #472) ---------
 *
 * A module can draw one of its knob cells ITSELF: a chain_params entry declares
 * `viz: { kind: "custom:<name>" }` and the module's canvas.js supplies the
 * drawer (`widgetKind` + `drawCell`, or `widgetKinds`). The grid only READS the
 * shared registry — an unregistered custom kind falls through to a built-in
 * dial — so whoever hosts the grid has to fill it. On stock that is the host's
 * chain editor; dAVEBOx never opens that screen, so it is done here, for the
 * grid dAVEBOx does open.
 *
 * THE STATE, and why each field exists (the upstream bugs it avoids):
 *   key         `<slot>:<comp>|<moduleId>` the registry currently describes.
 *   ok          that attempt FINISHED — widgets registered, or the module
 *               declares no custom kind. A latch alone cannot say this (#472):
 *               a load that failed looked identical to one that worked.
 *   failedKey / failedVisit
 *               a failed load stops for THIS VISIT only. Retrying within the
 *               visit re-reads the same bytes ~4x/s; never retrying means dials
 *               until a reboot. Leaving the grid and coming back asks again.
 *   attemptedKey / attemptedVisit / retryTick
 *               first attempt at once, repeats throttled to WIDGET_RETRY_TICKS
 *               — and a repeat happens only while a READ is unanswered.
 *
 * ⚠ The tri-state rule: a chain_params read that did not answer (null) is not
 * "no widgets", and must never latch. "" / [] is an answer.
 *
 * ⚠ NOTHING HERE WRITES THE REGISTRY AT MODULE SCOPE. The registry is a
 * separate, EXTERNAL module; its only writers are ppWidgetsTick and
 * ppWidgetsForget, reached from the tick, so bundle order cannot wipe a
 * registration ([[module-scope-registration-wiped-by-bundle-order]]). */
const WIDGET_RETRY_TICKS = 15;
let ppVisit = 0;                /* bumped by ppSync each time the grid is entered */
let ppWidgetsEnabled = true;    /* test seam: the CONTROL runs without the loader */
const ppWidgets = { key: '', ok: false, failedKey: '', failedVisit: -1,
                    attemptedKey: '', attemptedVisit: -1, retryTick: 0, loads: 0 };

/* A module swapped or removed underneath: the registry describes something no
 * longer loaded, and a later module declaring the same custom: name would
 * silently inherit the wrong art. */
function ppWidgetsForget() {
    if (ppWidgets.key) clearWidgets();
    /* The overlay the widgets came from, and any module page drawn from it. */
    engineCanvasForget();
    ppWidgets.key = ''; ppWidgets.ok = false;
    ppWidgets.failedKey = ''; ppWidgets.attemptedKey = ''; ppWidgets.retryTick = 0;
}

function ppWidgetsTick() {
    if (!ppWidgetsEnabled || !ppOn || S.slot < 0 || !S.comp || !S.moduleId) return;
    const id = S.moduleId;
    const key = S.slot + ':' + S.comp + '|' + id;
    if (ppWidgets.ok && ppWidgets.key === key) return;
    if (ppWidgets.failedKey === key && ppWidgets.failedVisit === ppVisit) return;

    if (key !== ppWidgets.attemptedKey || ppVisit !== ppWidgets.attemptedVisit) {
        ppWidgets.attemptedKey = key; ppWidgets.attemptedVisit = ppVisit;
        ppWidgets.retryTick = 0;
    } else if (++ppWidgets.retryTick % WIDGET_RETRY_TICKS) {
        return;
    }

    /* chain_params: discovery's copy when it holds anything, else ONE read.
     * S.cpMap cannot tell a failed read from an empty one ({} either way). */
    let cps = S.cpMap ? Object.keys(S.cpMap).map(k => S.cpMap[k]) : [];
    if (!cps.length) {
        const raw = engineGet(S.slot, S.comp, 'chain_params');
        if (raw === null || raw === undefined) return;          /* unanswered: retry */
        try { cps = raw ? JSON.parse(raw) : []; } catch (e) { cps = null; }
        if (!Array.isArray(cps)) {
            ppWidgets.failedKey = key; ppWidgets.failedVisit = ppVisit;
            log('widgets: ' + id + ' chain_params did not parse');
            return;
        }
    }

    setWidgetLogger(log);
    clearWidgets();
    ppWidgets.key = key; ppWidgets.ok = false;

    const wants = cps.some(p => p && p.viz && typeof p.viz.kind === 'string'
                                && p.viz.kind.indexOf('custom:') === 0);
    if (!wants) { ppWidgets.ok = true; return; }

    /* SHARED with a module-owned page (ppIo().drawCanvasPage): one evaluation of
     * canvas.js serves both. */
    const r = engineCanvasOverlayShared(S.slot + ':' + S.comp, specKeyFor(S.comp), id);
    ppWidgets.loads++;
    if (!r.overlay) {
        log('widgets: ' + id + ' declares a custom viz kind but ' + r.error);
        /* A directory not found yet is left to the throttle; anything else is
         * this visit's answer. */
        if (!r.retry) { ppWidgets.failedKey = key; ppWidgets.failedVisit = ppVisit; }
        return;
    }
    const { registered, skipped } = registerOverlayWidgets(r.overlay);
    /* The script loaded: whatever came of it is final for this module. */
    ppWidgets.ok = true;
    if (registered.length) log('widgets: ' + id + ' registered ' + registered.join(', '));
    for (const sk of skipped) log('widgets: ' + id + ' declared ' + sk.kind + ' but ' + sk.why);
    if (!registered.length && !skipped.length)
        log('widgets: ' + id + ' declares a custom viz kind but no usable drawCell');
    S.dirty = true;
}

export function soundWidgetsForTest() {
    return { key: ppWidgets.key, ok: ppWidgets.ok, loads: ppWidgets.loads,
             failed: ppWidgets.failedKey !== '' && ppWidgets.failedVisit === ppVisit };
}
export function soundWidgetsEnableForTest(on) { ppWidgetsEnabled = !!on; }

/* ---- POSITION: PRE / POST ------------------------------------------------
 *
 * Where a track's MIDI FX MODULE sits (Josh, 2026-10-14; dAVEBOx's own
 * sequencer effects are not affected):
 *
 *   Post  what you play is recorded as played; the module plays on top of the
 *         clip and of your playing, on the way to the instrument (default);
 *   Pre   what you play goes THROUGH the module, and its output is what you
 *         hear, what Capture keeps and what Record writes; the clip's playback
 *         skips it (or you would hear a chord of a chord).
 *
 * Offered for every module, on every track kind that has an instrument: the
 * host cannot tell a transform from a generator, so the user chooses. It
 * replaced "Notes to Seq" (a Pre that only some modules offered); a project
 * still carrying that key becomes Pre the first time its effect is opened
 * (discovery, below).
 *
 * The ENGINE holds the choice (tN_fxpre, mirrored as GS.trackFxPre); the
 * slot's `midi_fx_host_route` is derived from it (syncTrackMidiFx). The row
 * reads the mirror — trailingMenus() runs on every plan and must not read
 * the device. */
const FX_POS_LABEL = 'Position';
const FX_TO_SEQ_KEY = 'midi_fx_to_host';     /* the retired key: migrated, then cleared */
function fxPosOffered() {
    return !(S.comp !== 'midi_fx1' || S.slot < 0 || !S.moduleId || soundIsGlobal());
}
function toggleFxPosition() {
    if (!fxPosOffered()) return;
    const t = S.track;
    GS.trackFxPre[t] = GS.trackFxPre[t] ? 0 : 1;
    syncTrackMidiFx(t, true);
    /* Saved at once, like a slot setting: the slot's route key is in its
     * patch, and a switch that reverted on the next launch would be worse
     * than none. The engine's half is saved with the project. */
    S.pendingAction = { t: 'slotsave' };
    trailingChanged();
    S.dirty = true;
}
/* A project from before the switch: its effect's "Notes to Seq" was a Pre
 * that recorded only what the effect generated. It becomes Pre, once. */
function fxPosMigrate() {
    if (!fxPosOffered()) return;
    if (engineGetChainParam(S.slot, FX_TO_SEQ_KEY) !== '1') return;
    queueChainWrite(FX_TO_SEQ_KEY, 0);
    GS.trackFxPre[S.track] = 1;
    syncTrackMidiFx(S.track, true);
    S.pendingAction = { t: 'slotsave' };
}
export function soundFxPositionForTest() { return { offered: fxPosOffered(), pre: !!GS.trackFxPre[S.track] }; }

/* ⭑ THE `*` AFTER A KNOB EDIT. The Preset row's modified mark is worked out
 * when the trailing pages are built — on entry, and after a Save, Load or
 * Delete — so a knob turned in the grid left the row reading unmodified until
 * the editor was left and re-entered. Each edit is noted here; once the hand
 * has rested PRESET_MARK_SETTLE_MS the soundTick rebuilds the trailing pages
 * ONCE, and only while the grid is still on the component that was edited and
 * a preset is loaded (no record, no mark to show). One state read per settle,
 * never one per detent. */
const PRESET_MARK_SETTLE_MS = 500;
let ppPresetEdit = null;   /* { slot, comp, at } of the latest grid edit, until served */
function ppNotePresetEdit() {
    ppPresetEdit = { slot: S.slot, comp: S.comp, at: nowMs() };
}
function ppTickPresetMark() {
    const e = ppPresetEdit;
    if (!e || nowMs() - e.at < PRESET_MARK_SETTLE_MS) return;
    ppPresetEdit = null;
    if (!ppOn || S.slot !== e.slot || S.comp !== e.comp || !presetRecord()) return;
    paramPagesRefreshTrailing();
}

/* Re-read the user presets and rebuild the trailing pages from them.
 *
 * ⚠ THE DISK SCAN LIVES HERE AND NOWHERE ELSE. trailingMenus() runs on every
 * plan and every refresh, so scanning inside it would put a directory read on a
 * path the controller walks routinely. */
function ppRefreshPresets() {
    S.userPresets = S.moduleId ? engineListUserPresets(S.moduleId) : [];
    trailingChanged();
}

/* ⭐ THE PAGES AT THE END OF THE WALK — and the reason they are not optional.
 *
 * ⚠⚠ THE REGRESSION THEY FIX. davebox's own editor put its preset menu on the
 * JOG CLICK ("CLK PRESET" in its footer): user presets, the module's own baked
 * presets, the Module Menu, Swap Module. In this editor the jog click is the
 * SECTION PICKER, so that entire menu became unreachable the moment the editor
 * changed — not one missing page, a whole branch of davebox with no door.
 * Josh, from the device: "looks like my presets and maybe some other pages are
 * missing." They were.
 *
 * ⭑ THE SHAPE IS UPSTREAM'S. Stock appends exactly this — a "My Presets" page
 * and a "Module" page — through the same `io.trailingMenus` hook
 * (componentTrailingMenus in stock's shadow_ui.js), so jogging to the end of a
 * module's pages is where presets live. davebox reaches its OWN screens from
 * those rows rather than reimplementing a browser, which is the same move its
 * openParamEditor makes.
 *
 * ⚠ `io`, NOT `ctx`. These are per-entry, per-consumer hooks — the binding
 * spreads them over the ctx defaults — so supplying them is the extension point
 * working as designed, not davebox diverging from the host's context.
 *
 * ⚠ WHAT davebox CANNOT SHOW YET, stated rather than faked: stock's Preset row
 * reads back WHICH user preset is loaded, and hides Save/Delete when none is.
 * davebox keeps no such record — nothing tracks the loaded preset per
 * slot+component — so the row opens davebox's preset hub instead of naming a
 * preset, and the destructive rows live inside that hub where they already have
 * a target. Adding the record is its own piece of work. */
/* Is this preset PAGE the browser davebox's baked list belongs to? Same list,
 * count and name keys — the triple the walk reads (findPresetSpec). */
function presetPageMatchesSpec(page) {
    const sp = S.presetSpec;
    if (!sp || !page) return false;
    return page.listParam === sp.listKey && page.countParam === sp.countKey &&
           (page.nameParam || 'preset_name') === sp.nameKey;
}
/* What the editor's real io answers for a planned preset page. */
export function soundPresetNamesForTest(page, o) { return ppIo().presetNames(page, o || {}); }
export function soundPresetPageMatchesSpecForTest(page, spec) {
    const saved = S.presetSpec; S.presetSpec = spec;
    try { return presetPageMatchesSpec(page); } finally { S.presetSpec = saved; }
}

/* ⭐ THE TRAILING PAGES' ROWS AND ACTIONS, ONE COPY. dAVEBOx's own editor hands
 * them to its controller through ppIo; a module that draws its own grid
 * (ui_chain.js) gets the very same rows and actions through stock's two
 * globals, shadow_component_trailing_menus / shadow_component_run_action
 * (ui_chain_host.mjs). Two copies would drift — a row added to the editor and
 * missing from the module's screen is exactly the gap this closed. */
function moduleTrailingMenus() {
    if (!S.moduleId) return [];      /* nothing loaded to preset or swap */
    return [
        /* ⭑ STOCK'S FOUR ROWS, in stock's order (photographed from a
         * stock session: Preset / Save / Save As / Delete, with the
         * loaded preset named beside the first and marked `*` when the
         * sound has moved since). Save and Delete both target the
         * preset you are ON, so they appear only when there is one —
         * the same always-or-hasPreset filter stock applies. Save As is
         * unconditional: it goes to the keyboard either way. */
        { name: 'My Presets', entries: (function () {
            const rows = [{ label: 'Preset', value: presetRowValue(),
                            action: 'up_load' }];
            if (presetRecord()) rows.push({ label: 'Save', action: 'up_save' });
            rows.push({ label: 'Save As...', action: 'up_save_as' });   /* the keyboard */
            if (presetRecord()) rows.push({ label: 'Delete...', action: 'up_delete' });   /* asks */
            return rows;
        })() },
        { name: 'Module', entries: [
            /* ⭑ THE DOOR TO THE MODULE'S OWN MENU (plan 6c3, Josh
             * 2026-09-11: a row, not upstream's global "Param View"
             * setting). The parameter-tree list lost its only door when
             * the editor moved to the grid. Offered only when there is a
             * tree to open — openMenu's own test — or it would answer
             * "NO MENU" to a row we chose to show. */
            ...((S.levels && (S.rootKey || S.modes))
                ? [{ label: 'Module Menu', value: '>', action: 'module_menu' }] : []),   /* a list: the chevron */
            /* ⭑ MODULE HELP (upstream #372 on dAVEBOx's own page): only
             * when the module ships a help file — a row that answered
             * "no help" would be a door to nothing. Cached per module. */
            ...(engineModuleHelp(S.comp, S.moduleId)
                ? [{ label: 'Module Help', value: '>', action: 'module_help' }] : []),
            /* ⭑ BUSES: a second door to the Sound menu's Buses screen
             * (Josh, 2026-09-26: "Just another way in to the same
             * interface as the buses item on sound menu"). The same
             * predicate as that row, so the two doors never disagree:
             * only a module that splits its voices offers it. */
            ...(ModBus.modBusDoorState(S.modBus) === 'open'
                ? [{ label: ModBus.MODBUS_LABEL, value: '>', action: 'module_buses' }] : []),
            /* ⭑ POSITION: Pre / Post for this MIDI FX module
             * (fxPosOffered). The value is the engine's mirror:
             * nothing is read from the device in here. */
            ...(fxPosOffered()
                ? [{ label: FX_POS_LABEL, value: GS.trackFxPre[S.track] ? 'Pre' : 'Post', action: 'fx_position' }] : []),
            { label: 'Swap Module...', action: 'swap_module' },     /* asks which module */
            /* ⭑ REMOVE IS THE `[ none ]` PICK, reached through the same
             * applyModulePick — not a second way to clear a slot. */
            { label: 'Remove Module', action: 'remove_module' },
        ] },
    ];
}

/* ⭑ Each action LEAVES the grid for a davebox screen, which is why every
 * one of them exits the editor first: these screens own the display, and
 * the reconcile in ppSync would otherwise re-enter the grid on the next
 * tick and take the screen straight back. Same latch openParamEditor
 * uses, and the same one stock's own hand-off uses. */
function moduleRunAction(action) {
    /* ⚠⚠ NO SUPPRESSION LATCH HERE, unlike openParamEditor — and the
     * difference is where you come back to. A dive-out for an
     * un-turnable param is meant to LAND in davebox's own editor and
     * stay there; a preset errand is meant to return you to the grid you
     * left. Arming the latch would have dropped you into the old editor
     * on the way back, silently, once per errand.
     *
     * Nothing needs to exit the grid explicitly either: these screens
     * set S.view, so ppSync sees the view move away and tears the editor
     * down on the next tick — one owner for that decision, as always. */
    clearParamPagesTouch();
    /* ⭑ THE BROWSER, NOT davebox's HUB. Stock's up_load calls
     * enterPresetBrowser — a list of the user's presets. openPresets()
     * is davebox's older SOURCE menu (User Presets / Module Presets /
     * Module Menu / Swap Module), which is a different screen with a
     * different job, and landing on it from this row is the wrong
     * destination. Josh: "pressing presets puts you into the earlier
     * davebox overlay menu. that's not right." */
    if (action === 'up_load') { openUserPresets(); ppErrandView = S.view; }
    /* ⭑ Save and Delete act IN PLACE and never navigate, so they leave
     * you on the page — stock closes its menu behind Save for the same
     * reason: the changed row is visible on the page you are left
     * looking at. */
    else if (action === 'up_save') { overwriteUserPreset(); ppRefreshPresets(); }
    else if (action === 'up_delete') openRecordedPresetDelete();
    else if (action === 'fx_position') toggleFxPosition();
    else if (action === 'remove_module') requestModulePick({ id: '', name: '[ none ]' });
    else if (action === 'up_save_as') startSaveFlow();
    else if (action === 'swap_module') { openBrowse(S.comp); ppErrandView = S.view; }
    else if (action === 'module_help') { if (openModuleHelp()) ppErrandView = S.view; }
    /* openMenu reads the engine, so it runs from the tick (like the
     * preset hub's door); the crumb is set there, once the menu is up. */
    else if (action === 'module_menu') S.pendingAction = { t: 'menu', errand: true };
    /* The bus reads are TICK ONLY (see the 'modbus' action), so this
     * queues the very same entry the Sound menu's row does. */
    else if (action === 'module_buses') S.pendingAction = { t: 'modbus', errand: true };
    else log('pp: unknown menu action ' + action);
    S.dirty = true;
}
/* The action keys moduleRunAction knows — what a module's own screen is told
 * when it asks to run one (shadow_component_run_action). */
const MODULE_ACTIONS = new Set(['up_load', 'up_save', 'up_delete', 'fx_position', 'remove_module',
    'up_save_as', 'swap_module', 'module_help', 'module_menu', 'module_buses']);

function ppIo() {
    return {
        /* Automation hears every knob edit and touch in the chain editor —
         * the ONE owner of what that means (record, lock, override) is
         * ui_automation.mjs. The target is "<slot>:<comp>:<key>", and the
         * controller's fullKey is already "<comp>:<key>". */
        onParamEdit: (fullKey, wire, prevWire, meta) => {
            ppNotePresetEdit();
            automationParamEdit(S.track, effectiveClip(S.track), S.slot, fullKey, wire, prevWire);
        },
        /* A held step makes a turn a LOCK (automationParamEdit), and the value
         * the module then reports is not the lock -- a scaled lane plays a
         * scaled one -- so the editor must not reseed the knob from it. */
        heldStep: () => GS.heldStep,
        onParamTouch: (fullKey, down) => {
            S.touchedFullKey = down ? fullKey : null;
            /* Mute + touch: automation off/on for this parameter (kept, not
             * played; back to rest). Delete + touch: all of its automation in
             * the clip, gone. Both decided on the PRESS, on the parameter the
             * editor resolved under the knob. */
            if (down) {
                const t = S.track, c = effectiveClip(t), target = S.slot + ':' + fullKey;
                if (S.deleteHeld) {
                    ppEndModuleClearGesture();
                    if (automationClearKey(t, c, target)) showActionPopup('AUTOMATION', 'CLEARED');
                } else if (S.muteHeld) {
                    /* ⚠⚠ Tell DAVEBOX the Mute was a MODIFIER — on ITS state
                     * object (GS), exactly as Mute+click does above. davebox
                     * acts on the Mute RELEASE and mutes the track unless this
                     * is set: Josh, 2026-09-02, "mute seems to fall through to
                     * the track too". Set on the touch, whether or not the
                     * parameter had automation to toggle. */
                    GS.muteUsedAsModifier = true;
                    const on = automationToggleActive(t, c, target);
                    if (on !== null) showActionPopup('AUTOMATION', on ? 'ON' : 'OFF');
                }
            }
            automationParamTouch(S.track, effectiveClip(S.track), S.slot, fullKey, down);
        },
        /* The label mark: this host's own automation first (circle), then the
         * module's modulation sources (tilde), which is what the default asks. */
        isModulated: (fullKey) => {
            const st = automationStateFor(S.track, effectiveClip(S.track), S.slot + ':' + fullKey);
            if (st) return st.active ? 'auto' : 'auto-off';
            return ppCtx.isParamModulated(S.slot, fullKey);
        },
        /* The last two pages — My Presets and Module. Built by the same
         * function a module's own screen gets them from (moduleTrailingMenus),
         * so the two can never offer different rows. */
        trailingMenus: () => moduleTrailingMenus(),
        /* ⭐ THE PRESETS PAGE SHOWS THE LIST once davebox knows the names
         * (Josh, 2026-08-31). It is a DISPLAY change only — the library keeps
         * using the level's own index and count, so the jog walks presets
         * exactly as before.
         *
         * ⚠⚠ NOTHING HERE SCANS ON ARRIVAL. Reading the names means loading
         * every preset in turn, audibly; jogging past this page must never do
         * that. So a cold cache returns null and the page stays as it is, and
         * the walk starts only on ENTERED — a deliberate click into the page,
         * which is the same gesture that opens davebox's own preset screen. */
        presetNames: (page, o) => {
            if (!S.presetSpec) return null;
            /* ⚠⚠ ONLY FOR THE PAGE THE LIST WAS WALKED FROM. davebox knows ONE
             * baked list (findPresetSpec: the first level declaring list and
             * count), and a module may declare several browsers — JE-8086 has
             * Bank (bank_list) and Preset (patch) per mode — so answering every
             * preset page drew the Bank list on the Preset page too (Josh,
             * 2026-09-27: "both pages show the same files"). Any other page gets
             * null and draws its own current name, as stock's does. */
            if (!presetPageMatchesSpec(page)) return null;
            if (bakedNamesReady()) return S.bakedNames;
            /* Entered and we have nothing: resolve caches, and arm the walk
             * only if both are cold. Cheap and idempotent when warm.
             *
             * ⚠⚠ NOT WHILE A WRITE IS IN FLIGHT. A bank pick on the grid
             * queues `bank_index` through setSlotParam and lands you here, on
             * Presets, entered, in the same gesture — before the drain. The
             * fingerprint below writes the preset index DIRECTLY (engineSet),
             * so run now it would sample the OLD bank and file its names under
             * the new pick, and a raw write racing the module's bank load can
             * be stomped by the host's ~8 ms mailbox patience. A few ticks of
             * the single-name body is the price; the list follows. */
            if (o && o.entered && S.bakedScan < 0 &&
                !S.pendingWrites.length && !S.inflight.length) ensureBakedNames();
            return bakedNamesReady() ? S.bakedNames : null;
        },

        /* A row on those pages: the same runner a module's own screen uses. */
        runAction: (action) => moduleRunAction(action),

        /*
         * A MODULE-OWNED PAGE (`type: "canvas"`, `as_page: true` — MonkSynth's Face).
         * The controller draws the header, touch strip and footer and hands us the
         * band between them; without this the band was silently blank, because the
         * controller returns early when its io offers no drawer (#420's third part).
         * Closes over the component the editor is on, like the widget loader.
         * ⚠ Here in the io, NOT in installPpCtx: the binding spreads the io over
         * the controller's defaults, and the ctx member list is pinned to what
         * the binding reads (test_param_pages_vendor.sh).
         */
        drawCanvasPage: (drawCtx, band, canvas, payload) => {
            if (S.slot < 0 || !S.comp || !S.moduleId) return;
            const fn = engineCanvasPageDrawer(S.slot + ':' + S.comp, specKeyFor(S.comp),
                                              S.moduleId, canvas);
            /* the Screen view shows this band of the live OLED over the page's
             * knobs: the module draws it, so nothing but its pixels says what
             * it shows (Josh, 2026-11-10: "maybe we just show the mirrored
             * move oled in the frame?") */
            if (fn) { kitHudTap('CanvasBand', band); fn(drawCtx, band, payload); }
        },
        /*
         * An ENTERABLE module-owned page (`enterable: true` — DR32's Resample):
         * the controller makes it a door, and while it is entered hands the
         * module the jog and the click as CC 14 / CC 3 and offers it Back first.
         * This is the other half of drawCanvasPage — same overlay, same scoping.
         */
        canvasPageHook: (canvas, hook, payload) => {
            if (S.slot < 0 || !S.comp || !S.moduleId) return undefined;
            const slot = S.slot, comp = S.comp;
            return engineCanvasPageHook(slot + ':' + comp, specKeyFor(comp), S.moduleId, canvas, hook, payload, {
                /* The editor's own read/write contract: a read serves a write
                 * still in flight, a write enters the verify ledger. */
                getParam: (k) => {
                    const w = inflightFor(slot, comp, k);
                    return w ? String(w.val) : engineGet(slot, comp, k);
                },
                setParam: (k, v) => {
                    const r = engineSet(slot, comp, k, String(v));
                    trackInflight(slot, comp, k, String(v));
                    return r;
                },
                shiftHeld: () => S.shiftHeld === true,
                /* A page asks for text (ctx.openTextEntry): the SHARED keyboard,
                 * the one Save As uses. The answer is not handed back from
                 * inside onConfirm — text_entry.mjs closes the keyboard right
                 * after that returns, so a page that asked again from its
                 * answer would lose the second one — but from the next tick
                 * (soundTickCanvasTextAnswer), once the keyboard is down. */
                textEntryActive: () => isTextEntryActive(),
                openTextEntry: (title, initial, done) => {
                    const mod = S.moduleId;
                    const answer = (text, cancelled) => {
                        canvasTextAnswer = { slot, comp, mod, done, text, cancelled };
                        S.dirty = true;
                    };
                    openTextEntry({
                        title, initialText: initial,
                        onConfirm: (t) => answer(String(t == null ? '' : t), false),
                        onCancel:  () => answer(null, true),
                    });
                    S.dirty = true; S.ledDirty = true;
                },
            });
        },
    };
}

/*
 * The key the CONTROLLER lists a condition's parameter under, given the
 * resolved wire key. The inverse of normalizeVisibilityConditionKey, done by
 * walking the level's declared params and asking which one resolves to the key
 * we were handed — the same way the host does it, and the only way that works
 * when the child prefix and the wire numbering disagree.
 *
 * Falls back to stripping the component prefix, which is right for every level
 * that has no children.
 */
function ppListedKeyFor(levelDef, childIdx, prefix, fullKey) {
    const params = (levelDef && Array.isArray(levelDef.params)) ? levelDef.params : [];
    for (const p of params) {
        const k = (typeof p === 'string') ? p : (p && p.key);
        if (k && normalizeVisibilityConditionKey(prefix, levelDef, childIdx, k) === fullKey) return k;
    }
    return (prefix && String(fullKey).startsWith(prefix + ':'))
        ? String(fullKey).slice(prefix.length + 1) : fullKey;
}

/* Installed once, at module load. The host fills its ctx from shadow_ui.js at
 * init for the same reason: the binding reads these INSIDE function bodies, so
 * they only have to exist by the time the editor is entered.
 * ⚠⚠ The member list is not ours to choose — it is whatever the shared binding
 * (param_pages/binding_movy.mjs) reads off ctx, and test_param_pages_vendor.sh
 * fails if this literal, pp_ctx.mjs's PP_CTX_MEMBERS / PP_CTX_ABSENT and the
 * binding's own code stop agreeing. It reads all three as CODE. */
installPpCtx({
    /* The header names the MODULE, not the patch (Josh, 2026-08-31: no preset
     * name in the editor breadcrumb). Stock keeps the patch name because its
     * chain editor — which names the module — is the screen you came from;
     * davebox's entry paths are its own, so the module name has nowhere else
     * to live. Generic opt-out, default-on in the binding. */
    headerPresetName: false,

    /* Bare key straight through: engineGetChainParam does no key building, and
     * the binding's keys are already full. */
    getSlotParam: (slot, key) => engineGetChainParam(slot, key),
    /* The grid's value rotation reads a whole lap in one round trip. */
    getSlotParams: (slot, keys) => engineGetChainParams(slot, keys),

    /* ⚠⚠ NOT engineSet. engineSet is the raw fire-and-forget shadow_set_param:
     * in overtake the host has ~8 ms of mailbox patience and then STOMPS an
     * unconsumed request, so a write vanishes with nothing logged. Sound mode's
     * answer is the verify-and-rewrite ledger (`a71cd569`) — a write is not
     * done until a read confirms it — and the grid has to enter it or its edits
     * will disappear exactly the way sound mode's did. queueWrite also
     * coalesces by key, so a sweep costs one write per drain rather than one
     * per detent. */
    setSlotParam: (slot, key, value) => {
        const k = ppBare(key);
        if (k === null) { log('pp: unprefixed write ignored: ' + key); return; }
        /* ⚠⚠ A SELECT_PARAM WRITE IS A BANK SWITCH. The grid's items page
         * commits through this hook, not through davebox's commitItem(row),
         * so the cache drop that lives there never ran for it: obxd's bank
         * page changed the sounds and the Presets page kept the old bank's
         * names (Josh, 2026-09-03). select_param ONLY — the browser's jog
         * writes list_param through here too, and dropping on that would
         * rescan per detent. */
        if (isSelectParamKey(k)) dropBakedNames();
        queueWrite(k, String(value));
    },

    isMuteHeld: () => S.muteHeld,
    requestRedraw: () => { S.dirty = true; },

    /* ⚠ davebox's OWN views, never the host's. The binding calls setView on
     * entry and again on exit; pointing those at the host's setter would yank
     * the screen out of overtake mid-session. */
    VIEWS: { PARAM_PAGES: VIEW_EDIT, CHAIN_EDIT: VIEW_BLOCKS },
    setView: (v) => { if (v !== S.view) { S.view = v; S.dirty = true; } },

    /* The abbreviation stays answered for anything that still asks for it;
     * the header asks for the NAME first (getModuleDisplayName below).
     * ⭑ The mark itself follows the host's rule. This was
     * `String(ref).toUpperCase()` — a placeholder that renders a header stock
     * never renders, in the one place the integration claims there is no
     * difference. engineModuleAbbrev is the host's own rule: the module's
     * declared `abbrev`, else its first two characters uppercased. */
    getModuleAbbrev: (ref) => engineModuleAbbrev(ref),
    /* ⭑ AND THE NAME (Josh, 2026-11-09: "anywhere we use module names, we
     * should use the full module name (shortened to fit whatever space there
     * is for it if necessary)"). The binding prefers it, and its header fits
     * what it is given. This now differs from stock's header on purpose. */
    getModuleDisplayName: (ref) => engineModuleDisplayName(ref),

    /* `visible_if`. Ported, because the host's evaluator and all four of its
     * helpers live in shadow_ui.js rather than shared/ — see pp_visible.mjs.
     * Unanswered, the planner shows EVERYTHING, so davebox would display
     * controls a module folds away in its current mode. */
    evaluateVisibilityCondition: (condition, levelDef) => {
        /*
         * ⚠⚠ THE INDEX IS FOUND FROM THE LEVEL'S NAME, NOT ITS DEFINITION.
         * `controller.childIndexOf` looks the level up in a NAME-keyed map, so
         * handing it the def object read `s.childIndex[<object>]` — undefined,
         * which falls back to 0. Every visible_if on a child level therefore
         * resolved against INSTANCE 0 whatever instance was on screen: on a
         * drum module a pad's own condition was answered by pad 1's value; and
         * where the module numbers its children from 1 the resolved key did not
         * exist AT ALL, read "", compared FALSE, and every gated cell on that
         * pad simply VANISHED. ⚠ Note the direction: an unserved key is "" and
         * fails CLOSED here — only a null read fails open. The host takes the
         * name first for exactly this reason (#427).
         */
        const lvlName = paramPagesLevelNameOf(levelDef);
        const childIdx = lvlName ? paramPagesChildIndex(lvlName) : -1;
        return evaluateVisibility({
            prefix: S.comp,
            /* Already resolved above — do not let the evaluator re-derive it. */
            childIndexOf: () => childIdx,
            /*
             * ⚠⚠ CACHE FIRST. A blocking chain read is ~2.9 ms, and a re-plan
             * evaluates every level and every gated param, so paying IPC here
             * is paid once per condition per plan — the shape the host called
             * out as freezing the OLED (#427). The grid already HOLDS these
             * values: every write it made and every key its cursor has read.
             *
             * ⚠ And the cache is asked with the LISTED key, never the resolved
             * one (#440). `fullKey` has been through
             * normalizeVisibilityConditionKey, so on a child level it is
             * CONCRETE ("pad3_type") while the controller keys its values by
             * what the level LISTS ("type"). Asking with the concrete key
             * misses every single time — silently, because a miss still
             * answers CORRECTLY, only slowly.
             */
            getParam: (fullKey) => {
                const held = paramPagesCachedValue(
                    ppListedKeyFor(levelDef, childIdx, S.comp, fullKey));
                if (held !== undefined) return held;
                /*
                 * ⭐⭐ AND WHEN THE GRID DOES NOT HOLD IT, REMEMBER THE ANSWER
                 * FOR THE REST OF THE TICK.
                 *
                 * The cache above only holds keys the grid DISPLAYS. A gate's
                 * driver usually is not one — dr32's `send1_mode` decides which
                 * cells exist and is itself on another page — so every one of
                 * those conditions missed and paid a blocking read, on every
                 * evaluation, of which a re-plan does one per param per level.
                 *
                 * MEASURED on device (readmeter, 09:45:07): a single tick of the
                 * send picker made **2916 round trips**, `send1_mode` and
                 * `send2_mode` **1120 times each**, `send2_sync` 448. The
                 * arithmetic names the shape exactly — 112 evaluations, asking
                 * the same handful of keys ten times over inside each. At
                 * ~2.9 ms a trip that is over eight seconds in one tick, which
                 * is why the picker reads as a hang rather than as lag.
                 *
                 * ⚠ ONE TICK IS THE LIFETIME, and it is chosen because it is
                 * PROVABLE rather than because it is generous. A re-plan is
                 * synchronous, so within it these values cannot change; a tick
                 * is the smallest boundary that certainly contains one. Reading
                 * a gate at most once per tick is also just the polling cadence
                 * every other value here already gets.
                 *
                 * ⚠⚠ AND IT IS DROPPED WHENEVER ANY VALUE REACHES THE ENGINE.
                 * The invalidation wraps `shadow_set_param` itself
                 * (installGateMemoInvalidation) rather than sitting at the write
                 * call sites, because `queueWrite` is far from the only way a
                 * value moves: `reload_level` writes synchronously past the
                 * queue, the baked-preset scan rewrites the whole param set, and
                 * the hosted canvas writes directly. A whole-map drop costs one
                 * Map alloc; being clever about which key to evict costs a stale
                 * gate, which shows the wrong controls — and `replanIfCondition`
                 * CACHES the plan, so a wrong one persists rather than flickers.
                 */
                const memoKey = ppCondReadKey(fullKey);
                if (ppCondReads.has(memoKey)) return ppCondReads.get(memoKey);
                const v = engineGetChainParam(S.slot, fullKey);
                ppCondReads.set(memoKey, v);
                return v;
            },
        }, condition, levelDef);
    },

    /* The modulation dot and the label's `~`. Same two-step read the host does:
     * ask the target whether it is modulated, and for targets that do not
     * implement `:modulated`, infer it by comparing the live value against its
     * `:base`. ⚠ A missing `:base` means NOT modulated, never "assume yes" —
     * the mark has to mean something. */
    /*
     * A parameter may declare a card its MODULE draws while the knob is turned
     * — for a value that only means something as a picture. The grid cannot
     * read a file, so it asks us; we resolve it against the loaded module.
     *
     * ⚠ Answered here rather than declared absent, deliberately. This is where
     * these modules are actually played, so a card that worked on the stock
     * host and silently did nothing inside dAVEBOx would be the worse half of
     * the feature — and a `typeof`-guarded read drops it with no error at all.
     */
    loadCardScript: (slot, component, scriptPath, exportRef) =>
        engineLoadCardScript(component, engineLoadedModule(slot, component),
                             scriptPath, exportRef),

    isParamModulated: (slot, fullKey) => {
        const memo = slot + '\u0000' + fullKey;
        if (ppModReads.has(memo)) return ppModReads.get(memo);
        const answer = ppReadModulated(slot, fullKey);
        ppModReads.set(memo, answer);
        return answer;
    },

    /* A param the grid will not turn — filepath, canvas, wav_position, string,
     * and (because openEnumPicker is deliberately absent, as on the host) a
     * long enum list too.
     *
     * ⭑ THE HOST DOES NOT OPEN A PER-KEY EDITOR HERE EITHER. Its
     * openParamEditorFromGrid exits the grid and enters the HIERARCHY LIST
     * editor for the whole component, which is where its file browser, text
     * entry and option list live. davebox's exact counterpart is its OWN
     * editor: the bank model, with openFileBrowser, startTextEdit and
     * openEnumPicker already wired into it. So the dive is the same shape —
     * hand the component to the editor that has the screens — rather than a
     * second set of editors built for the grid. */
    openParamEditor: (slot, fullKey, meta) => {
        /*
         * ⚠⚠ READ THE PAGE LABEL FIRST — `exitParamPages()` sets the binding's
         * `controller` to NULL, and every accessor on it answers "" from then
         * on. A previous cut of this read it inside `openWavEditor`, three
         * lines below the exit, with a comment asserting the controller
         * survives; it does not, so the header said the MODULE name where it
         * should have said the pad. Caught by an advisor pass, invisible to a
         * source pin (the call was spelled correctly) and to the JS test (its
         * rig hands the crumbs in).
         */
        const divedFrom = paramPagesPageLabel();
        /* ⭐ THE PAGE TO COME BACK TO is the one you dove FROM (Josh,
         * 2026-10-04: "leaving DR32's engine picker lands on a preset page
         * instead of Pad"). Recorded here as ppSync's exit branch records it
         * for an errand — the dive tears the grid down itself, so that branch
         * never runs, and the return restored whatever an EARLIER errand left
         * (My Presets after a preset load), or the first page with none. Read
         * before the exit, for the same reason as the label above. */
        const pgNow = currentParamPage();
        ppRestorePage = (pgNow && pgNow.name) ? { slot: S.slot, comp: S.comp, name: pgNow.name } : null;
        clearParamPagesTouch();
        exitParamPages();
        ppOn = false; ppEditLatched.clear();
        ppSuppressOnce = true;
        ppDivedOut = true;
        /* ⭑ A SAMPLE MARKER GETS ITS OWN SCREEN (2026-09-06). Everything else
         * still hands the component to the bank editor, which has the file,
         * text and option screens — but a `wav_position` needs a WAVEFORM, and
         * the bank editor has never had one. That is the whole of Josh's "the
         * touch click gesture to enter full screen wave doesn't do anything":
         * the dive fired and landed somewhere with nothing to show. */
        if (isWavPosition(meta) && openWavEditor(fullKey, meta, divedFrom)) {
            S.view = VIEW_WAV;
            S.dirty = true;
            return;
        }
        /*
         * ⭐ A CANVAS PARAM GETS ITS OWN SCREEN (2026-09-17), for exactly the
         * reason the marker above got one. Everything else here hands the
         * COMPONENT to the bank editor, which has the file, text and option
         * screens -- and no way to run a module's canvas script. So the dive
         * fired and landed somewhere with nothing to show, which is the whole
         * of Josh's "the knob 2 gesture isn't doing anything but flickering the
         * screen" on dvx.
         */
        if (isCanvasParam(meta) && openCanvasScreen(fullKey, meta, divedFrom)) {
            S.view = VIEW_CANVAS;
            S.dirty = true;
            return;
        }
        /*
         * ⭐ A FILEPATH PARAM OPENS ITS OWN BROWSER, not the editor's front page.
         *
         * ⚠⚠ REPORTED REPEATEDLY AND MIS-READ BY ME AS A WAVEFORM PROBLEM: "touch
         * click into a browser (kit browser or sample) just sends me to the main
         * edit bank." That is exactly what the fall-through below did — hand the
         * COMPONENT to davebox's bank editor and land on its root, leaving the
         * user to find the row they had just clicked. For a marker the dive got
         * its own screen; for the file the click was answered with a different
         * screen entirely.
         *
         * The browser is the screen that param means, so open it directly, with
         * the same lookup and the same deferral the wave editor's Shift+click
         * uses — `authoritativeMeta` because cpMap holds chain_params only and
         * DR32 declares its kit and samples INLINE on a level, and the tick
         * because opening reads a param and lists a directory, neither of which
         * belongs on the MIDI path.
         */
        const fpBare = ppBare(fullKey) || fullKey;
        const fpDecl = fpBare ? authoritativeMeta(fpBare, S.cpMap, S.levels) : null;
        const fpCell = fpDecl ? makeCell(fpBare, fpDecl) : null;
        if (fpCell && fpCell.kind === 'file') {
            S.pendingAction = { t: 'ppfile', bare: fpBare, cell: fpCell, fileKey: fullKey };
            S.dirty = true;
            return;
        }
        /* ⭐ A STRING PARAM OPENS THE KEYBOARD on that param, as stock does —
         * the fall-through below landed on the bank editor's front page, which
         * for a module whose editor is all pages discovers nothing: touch +
         * click on a text knob showed an empty screen. Deferred to the tick
         * for the same reason as the browser above (it reads the param). */
        if (fpCell && fpCell.kind === 'text') {
            S.pendingAction = { t: 'pptext', bare: fpBare, fullKey, slot: S.slot, comp: S.comp,
                                title: String((fpDecl && (fpDecl.name || fpDecl.label)) || fpBare) };
            S.dirty = true;
            return;
        }
        S.pendingDiscover = 1;      /* davebox's own editor needs its banks */
        S.view = VIEW_EDIT;
        S.dirty = true;
    },
});

/*
 * ⚠⚠ THE EDITOR MUST NOT SURVIVE A RETARGET. `soundRetarget` moves S.slot (and
 * can move S.comp) on the chain->chain path without touching S.view, and the
 * queued action that changes the view only runs on a LATER tick. In that window
 * the screen is still up and pointed at the old component: a read would go to
 * the new slot with the old component's key, and a detent would queue a write
 * against {slot: newSlot, comp: newComp} — landing an edit on a track the user
 * never opened. Closing here makes the window empty rather than narrow.
 */
/*
 * Leave the canvas and hand the grid back its suppression flags.
 *
 * ⚠ ONE EXIT, because there are four ways out -- Back, the module's own
 * ctx.close(), a retarget, and a module swap -- and three of them forgetting to
 * clear ppSuppressOnce would leave the grid unable to re-enter, which reads as
 * a dead editor rather than a stuck flag.
 */
function closeCanvasScreen() {
    if (!canvasEditActive()) return;
    canvasEditClose();
    ppSuppressOnce = false;   /* let ppSync re-enter the grid at once */
    ppDivedOut = false;
    S.view = VIEW_EDIT;
    S.dirty = true;
}

/*
 * ⚠⚠ THE CANVAS MUST NOT SURVIVE A RETARGET, for the reason spelled out on
 * wavEditCloseIfOpen below: soundRetarget moves S.slot (and can move S.comp)
 * without touching S.view, and the queued action that changes the view runs on
 * a LATER tick. In that window the screen is up and pointed at the old
 * component -- a read would go to the new slot with the old component's key,
 * and a write would land an edit on a track the user never opened.
 */
/* The module draws the whole frame inside its tick. If it is dead, say which
 * hook died — the one thing nothing else on the device can tell you — with
 * the way out. */
function renderChainScreen() {
    if (!chainUiActive()) return;
    if (!chainUiDead()) { kitHudTap('Picture', { kind: 'module', caption: String(engineModuleDisplayName(S.moduleId) || '') }); chainUiTick(); if (!chainUiDead()) return; }
    clear_screen();
    kitHudTap('Message', { big: String(engineModuleDisplayName(S.moduleId) || 'Module'), lines: [String(chainUiError() || 'module screen stopped')], wordmark: true });
    print(3, 12, String(engineModuleDisplayName(S.moduleId) || 'Module').slice(0, 24), 1);
    print(3, 30, String(chainUiError() || 'module screen stopped').slice(0, 24), 1);
    drawKitHintRow(MV_FOOTER_Y, [['BACK', 'EXIT']]);
}

function canvasCloseIfOpen() {
    if (!canvasEditActive()) return;
    closeCanvasScreen();
}

function wavEditCloseIfOpen() {
    if (!wavEditActive()) return;
    wavEditClose();
    /* ⚠⚠ THE ERRAND DIES WITH THE EDITOR. On a browse the view is VIEW_FILE,
     * not VIEW_WAV, so the branch below does not run — and a track switch or a
     * module swap reaches here through `soundRetarget` / `runDiscovery` while
     * the browser is up. Left set, the crumb outlives the screen that owns it:
     * Back would return to a VIEW_WAV with no editor behind it (the renderer
     * bails and the LAST FRAME freezes on the panel), and later davebox's OWN
     * file browser would back into the waveform instead of its menu. */
    const hadErrand = wavErrand;
    wavErrand = false;
    /*
     * ⚠⚠ AND SO DOES THE BROWSER IT OPENED. Clearing the crumb alone left the
     * user standing in a file browser built from the OLD component's
     * `S.fileKey`.
     *
     * ⚠ WHICH CALLER MAKES THAT DANGEROUS — corrected TWICE, because the first
     * version named the wrong one and the second was true of only one path.
     * `soundRetarget` nulls `S.fileState` a few lines later in the same
     * synchronous call, so on its CHAIN path the browser was merely DEAD:
     * `NO BROWSER` on screen and an inert click, bad but not a write. (Its
     * session-bus path returns above that line — but it moves neither slot nor
     * component, so nothing is mis-addressed there either, and it no longer
     * reaches here at all.) `soundExit` clears `S.active`, so nothing renders
     * or dispatches. It is `runDiscovery` — a module SWAP — that leaves
     * `fileState` intact, and there a pick writes the OLD module's sample-path
     * key into the slot the new module now owns. `queueWrite` captures `S.slot`
     * at call time (its own comment says so), so the write is real and lands.
     *
     * ⚠ `ppDivedOut` goes with it. It is set alongside the errand at the dive
     * and cleared at every other exit; left standing, the next arrival at
     * VIEW_EDIT would silently eat one Back — the stale-crumb failure
     * `soundExit` documents. `ppSuppressOnce` goes too, for consistency with
     * the Back and click exits.
     * ⚠ It only BUYS anything at the `runDiscovery` site, and there just one
     * tick: `soundRetarget` clears `S.moduleId`, which `ppApplies()` requires,
     * and `soundExit` clears `S.active` and re-clears the flag itself. An
     * earlier version of this said the grid re-enters at once, full stop.
     */
    /* ⚠⚠ AND THE AUDITION IS PUT BACK HERE, not by the tick — this runs BEFORE
     * `S.slot` moves, and the tick runs after. A live preview writes the real
     * parameter, so a restore issued a moment too late is a write into whatever
     * track replaced this one. Unconditional on the errand, because davebox's
     * OWN browse auditions too. */
    if (S.view === VIEW_FILE) leaveFileBrowser();

    if (S.view === VIEW_WAV || (hadErrand && S.view === VIEW_FILE)) {
        ppDivedOut = false;
        ppSuppressOnce = false;
        S.view = VIEW_EDIT;
        S.dirty = true;
    }
}

/*
 * Open the fullscreen sample-marker editor on one `wav_position` param.
 *
 * Everything davebox-specific is assembled here and injected; ui_wav.mjs holds
 * no davebox state and no arithmetic of its own.
 *
 * ⚠⚠ THE WRITE GOES THROUGH THE LEDGER. `queueWrite` -> drainAndVerifyWrites is
 * not a nicety: `engineSet` is a raw fire-and-forget `shadow_set_param`, and in
 * overtake the host has ~8 ms of mailbox patience before it STOMPS an
 * unconsumed request. A marker edited per detent would lose writes exactly the
 * way sound mode's did before the ledger existed, with nothing logged.
 *
 * ⚠ DURATION IS 0 — davebox has no WAV duration reader, deliberately. A
 * `percent` marker (every one in the fleet today) needs none. A `ms`/`sec`
 * marker will say "no duration" on screen rather than drawing a confident
 * cursor at the file start, which is what the host does with the same missing
 * fact. Adding a reader means adding a THIRD wav parser to this codebase, and
 * the host's existing one already disagrees with wav_format.mjs about 24-bit
 * and AIFF files — so it is a deliberate gap, not an oversight.
 */
/*
 * Open the fullscreen module canvas on one param.
 *
 * ⚠ THE SAME TWO TRAPS openWavEditor documents, and for the same reasons:
 *   - reads go through `settledValue`, not the engine, so a value the user just
 *     wrote is not read back as the one before it
 *   - writes go through `queueWrite`, so they enter the ledger and the verifier
 *     can re-assert them; `engineSet` straight would be a write nothing watches
 *   - `divedFrom` is passed IN. exitParamPages() has already nulled the
 *     binding's controller by the time we are called, so asking for the page
 *     label here returns "" -- always.
 */
function openCanvasScreen(fullKey, meta, divedFrom) {
    const bare = ppBare(fullKey) || fullKey;
    const slotKey = `${S.slot}:${S.comp}`;
    return canvasEditOpen({
        key: (meta && meta.key) || bare,
        fullKey,
        meta,
        comp: S.comp,
        slot: S.slot,
        io: {
            /* ONE evaluation of the module's script serves every consumer in
             * the editor -- the widget loader, a module-owned page, and this.
             * Loading our own would evaluate it again and hand us a different
             * closure, so a canvas's state would depend on who asked. */
            loadOverlay: (script, ref) => {
                const r = engineCanvasOverlayShared(
                    slotKey, S.comp, engineLoadedModule(S.slot, S.comp), script, ref) || {};
                const ov = (ref && ref !== 'canvas_overlay') ? (r.named || r.overlay) : r.overlay;
                return { overlay: ov || null, error: r.error || '', path: r.path || '' };
            },
            getParam: (k) => settledValue(k, S.comp),
            setParam: (k, v) => queueWrite(ppBare(k) || k, v),
            /* the live feed's clock: the UI's own, so tests can drive it */
            nowMs: () => nowMs(),
            getValue: () => settledValue(bare, S.comp),
            setValue: (v) => queueWrite(bare, v),
            /* Shift as STATE, matching stock's ctx.shiftHeld -- a module drawing
             * its own hints needs it, and the CC is not a reliable way to learn
             * it on either host. */
            shiftHeld: () => !!GS.shiftHeld,
            crumbs: divedFrom ? [divedFrom] : [],
        },
    });
}

function openWavEditor(fullKey, meta, divedFrom) {
    const cp = S.cpMap || {};
    /*
     * The declarations this component publishes, IN ORDER — which is the
     * marker/knob order (see wavViewGroupMembers), so it is not cosmetic.
     *
     * ⚠⚠ BOTH SOURCES, because a module may declare a marker in either and
     * DR32 declares its markers ONLY on the level, so cpMap saw none of them.
     * chain_params keeps precedence — it is the authority for value metadata —
     * and a level's inline params fill in what it omits.
     *
     * ⭑ WHAT THIS DOES AND DOES NOT CHANGE TODAY, measured over the 100-module
     * contract capture: the only `view_group` in the fleet is mrsample's, and
     * it is in chain_params, so no module's GROUPING moves. DR32 declares no
     * view_group and still gets the LEGACY role, which is correct — it keeps
     * its whole knob row. What the level source fixes is everything the list
     * is asked FOR besides grouping, and the addressing below.
     *
     * ⚠ A member's `fullKey` is scoped the way the marker's own file is: a
     * child level's bare key means THIS INSTANCE'S. `pad05_start` and a
     * sibling `end` belong to the same pad, and addressing the sibling as
     * `end` (or as the component's `end`) writes to a key no module serves.
     */
    /*
     * ⚠⚠ `meta.key` FIRST, and this is the whole of the scoping.
     * `wavSiblingKey` derives the instance by subtracting the marker's own bare
     * NAME (`start`) from its resolved key (`pad4_start`). Passing
     * `ppBare(fullKey)` passes `pad4_start` as the name too, the subtraction
     * has nothing left to remove, and every member came out
     * `${S.comp}:${k}` — byte-identical to the component-scoped form this
     * replaced. A source pin on the call spelling cannot see that; only the
     * ARGUMENT was wrong. The `siblingKey` member below always used `meta.key`,
     * so the two were quietly disagreeing.
     */
    const ownBare = (meta && meta.key) || ppBare(fullKey) || fullKey;
    const seenDecl = Object.create(null);
    const params = [];
    /*
     * ⚠⚠ ONLY A REPEATED ELEMENT'S KEYS ARE INSTANCE-SCOPED. Scoping every
     * declaration was wrong in the other direction: once the instance was
     * genuinely non-empty it prefixed component-wide chain_params too, so
     * DR32's `kit` became `synth:pad4_kit` — a key no module serves. A
     * `chain_params` entry is component-wide by definition, and a flat level's
     * params are too; only a level that declares children lists TEMPLATES.
     *
     * ⚠ The residue, stated rather than hidden: a marker on child level A and a
     * key listed on a different child level B would still take A's instance.
     * ⚠⚠ AND THE REASON IT IS UNREACHABLE IS NOT THE ONE I FIRST WROTE. mrdrums
     * DOES declare two child levels (`root` and `pad_settings`, 16 each). What
     * holds today is that `childSpec()` recognises only `child_prefix`, while
     * `child_key.mjs`'s `hasChildren()` and validate_contract also accept the
     * `child_key_template` form mrdrums uses — so a template-shaped child level
     * is not scoped here AT ALL. That is a GAP, not a guarantee: teach
     * `childSpec` templates, which is an obvious follow-up, and this arms. The
     * `view_group` filter below is the only thing genuinely holding it.
     */
    const pushDecl = (k, m, scoped) => {
        if (!k || seenDecl[k] || !m) return;
        seenDecl[k] = 1;
        params.push({
            key: k,
            fullKey: scoped ? wavSiblingKey(fullKey, ownBare, k, S.comp) : `${S.comp}:${k}`,
            meta: m,
        });
    };
    for (const k of Object.keys(cp)) pushDecl(k, cp[k], false);
    for (const lvl of Object.values(S.levels || {})) {
        const repeated = !!childSpec(lvl);
        for (const prm of ((lvl && lvl.params) || [])) {
            if (prm && typeof prm === 'object' && !prm.level) pushDecl(prm.key, prm, repeated);
        }
    }
    return wavEditOpen({
        key: ppBare(fullKey) || fullKey,
        fullKey,
        meta,
        comp: S.comp,
        slot: S.slot,
        io: {
            /* ⚠⚠ THROUGH THE QUEUE, not straight at the engine — see
             * settledValue. Reading the engine here made every detent compute
             * its next value from the value before the last one, and the
             * coalescer then kept only the newest of those: a fast sweep
             * crawled and the drawn cursor snapped backwards. */
            getParam: (k) => settledValue(k, S.comp),
            setParam: (k, v) => queueWrite(ppBare(k) || k, v),
            /* ⚠ Levels too, not just chain_params — this is what supplies a
             * filepath param's `root`/`start_path`, and DR32 declares its
             * file inline. Without them a relative sample path had nothing to
             * resolve against and the screen named a file it could not find. */
            metaOf: (bare) => authoritativeMeta(bare, cp, S.levels),
            buildKey: (bare) => `${S.comp}:${bare}`,
            /* ⚠⚠ THE SIBLING IS ON THIS INSTANCE, not on the component. A
             * marker on a child level names its file by a BARE key — at the
             * time DR32's pads declared `"filepath_param": "sample_move"` —
             * while the parameter that exists on the wire is
             * `pad05_sample_move`. Scoping to the component alone asked for
             * `synth:sample_move`, read empty, and the screen said "no sample
             * linked" for a pad that was loaded and audibly playing. Reported
             * from the device.
             * ⓘ DR32 has since renamed the declaration to `sample` (the
             * Move/User browser cells collapsed into one); `sample_move`
             * remains a live alias in its param handler. The SPELLING is
             * incidental — the bug was the SCOPE, and that is unchanged. */
            siblingKey: (bare) => wavSiblingKey(fullKey, (meta && meta.key) || '',
                                                bare, S.comp),
            exists: (path) => {
                if (!path) return false;
                try { const st = FS_ADAPTER.stat(path); return !!(st && st[1] === 0); }
                catch (e) { return false; }
            },
            params,
            durationSec: 0,
            /*
             * ⭑ WHICH PAD. The screen has the parameter and nothing else, so on
             * a repeated element it could only say "START" — and DR32 has
             * thirty-two of them. The page the dive came FROM was displaying
             * exactly that fact, resolved (a declared child name where the
             * module gave one, "Pad 7" where it did not), so it is taken from
             * there rather than re-derived from the key.
             *
             * ⚠⚠ PASSED IN, NOT READ HERE. `exitParamPages()` has already run
             * by the time this function is called and it NULLS the binding's
             * controller, so asking for the page label at this point returns
             * "" — always. The caller reads it before the teardown.
             */
            crumbs: [modLabel(), divedFrom].filter(Boolean),
        },
    });
}

function renderEdit() {
    clear_screen();
    /* Hosted modules draw themselves, INCLUDING their own header and picker. */
    if (S.hosted && renderHosted()) return;
    /* SOUND's map — module PARAM PAGES: the split header, its page bar, and the
     * row map that follows from them. Selected FIRST, before any kit draw call,
     * including on the empty branch below: the bindings are module state and a
     * surface that forgets to select draws with whichever map ran last. */
    kitUseLayout('sound');
    /* Deferred banks: the next tick builds them (ensureBanks) or the grid
     * takes the screen. One frame of header, not "NO PARAMS". */
    if (S.banksDeferred) { drawKitHeaderParamPages(blockLabel(), '', false); return; }
    if (!S.banks.length) {
        drawKitHeaderParamPages(blockLabel(), '', false);
        centreText(30, S.moduleId ? 'NO PARAMS' : 'EMPTY');
        drawKitHintRow(MV_FOOTER_Y, [['CLK', S.moduleId ? 'PRESET' : 'BROWSE'], ['BACK', 'OUT']]);
        return;
    }
    const bank = S.banks[S.bankIdx];
    const cells = renderCellsForBank(bank, S.values, S.rawValues);
    drawKitBankPage(cells, {
        /* ⭑ UPSTREAM'S SPLIT (renderPageMovy): the MODULE left, the PAGE right.
         * The module name is constant and you already know it; the page name is
         * what changes as the jog walks, so it is what you are reading — which
         * is why the right side is fitted first and the left takes what is left.
         * This screen previously showed the page name alone and never named the
         * module it belonged to. */
        headerText: modLabel(),
        headerRight: String(bank.name || '').toUpperCase(),
        pageIdx: S.bankIdx,
        pageCount: S.banks.length,
        /* One SECTION id per page, so the bar's separators carry the structure
         * Shift+jog steps through — pages of a section sit flush, a 1px gap
         * marks the next. Same data drawKitSectionPicker uses. */
        pageGroups: pageGroups(),
        touchedIdx: S.touchedIdx,
        overlayIdx: overlayIdx(),
        env: bank.env || null,
        filt: filterVizFor(bank, S.values),
        footer: editHints(),
    });
    if (S.shiftHeld && S.sections.length > 1 && soundIsGlobal()) {   /* a track's Shift + jog switches track, not section */
        drawKitSectionPicker(S.sections, activeSection(S.sections, S.bankIdx));
    }
}

function modLabel() {
    return String(S.moduleId || blockLabel()).toUpperCase();
}

/* Shared list body for the row-based preset screens (thin drawKitList shim).
 * `opts` passes through to drawKitList (e.g. the message-row cap below). */
function renderRows(rows, sel, emptyMsg, opts) {
    drawKitList(rows.map(String), sel, Object.assign({ emptyMsg }, opts || {}));
}

/* A pending status message (SAVED, DELETED…) needs a row of its own at the
 * screen's foot. Without this the message lands ON TOP of the list's own last
 * row once there are enough entries to fill it — "2 strings writing on same
 * line" (renderPresetList with >=5 user presets: SAVED over the 5th name).
 *
 * One row's height (drawKitList's own default rowH, 10px — UI_LANGUAGE's
 * documented list-row height) is reserved at the foot. `h` caps a full-screen
 * drawKitList call directly (renderPresetList, renderChainPatches' message
 * branch); `footer` caps the boxed one drawKitStackedList draws internally
 * (renderPresetBaked, via renderInChain) — passing both is harmless, each
 * drawer reads only the key it understands. Returns null (untouched geometry)
 * when nothing is pending, so the no-message layout never changes. */
const LIST_MSG_ROW_H = 10;
function listMsgCap(pending) {
    return pending ? { h: (64 - 11) - LIST_MSG_ROW_H, footer: LIST_MSG_ROW_H } : null;
}
function clearListMsgBand() {
    fill_rect(0, 64 - LIST_MSG_ROW_H, 128, LIST_MSG_ROW_H, 0);
}

function renderPresetSrc() {
    /* the row marks (Josh, 2026-12-03): the lists a chevron, Swap Module
     * "..." (it asks which module) */
    renderInChain(S.srcRows.map(r => r.kind === 'swap' ? r.label + '...' : { label: r.label, chevron: true }), S.presetSrcIdx);
}

function renderChainPatches() {
    clear_screen();
    if (S.patchConfirm) {
        drawKitHeader(S.patchConfirm.t === 'delete' ? 'DELETE?' : 'OVERWRITE?', false);
        centreText(24, String(S.patchConfirm.name || '').toUpperCase());
        kitHudTap('Buttons', { labels: ['No', 'Yes'], sel: (S.patchConfirmIdx === 1) ? 1 : 0 });
        drawDialogYesNoRow(S.patchConfirmIdx === 1);
        return;
    }
    /* '*' marks the slot's current patch — the one [Save] would overwrite. */
    /* both ask first (the overwrite Yes/No or the keyboard): "..." */
    const rows = ['[Save...]', '[Save as...]'].concat(
        S.patchNames.map(n => (n === S.patchCur ? '*' : ' ') + n));
    /* ⚠ A message keeps the FULL screen: it lives at y58, under where the box
     * ends, so floating would simply hide it. §5.0's not-a-list exception. */
    if (S.patchMsg) {
        drawKitHeader(trackTitle('SLOT PRESETS'), false);
        renderRows(rows, S.patchIdx, '', listMsgCap(true));
        clearListMsgBand();
        centreText(58, S.patchMsg);
        return;
    }
    /* a preset row: the click loads, Shift + click deletes (it asks) */
    const ph = S.patchIdx >= 2 && S.patchNames[S.patchIdx - 2] !== undefined
        ? followShift([['CLK', 'LOAD'], ['SHFT', 'DELETE']]) : null;
    renderInChain(rows, S.patchIdx, undefined, chainHintOpts(ph));
}

function renderPresetList() {
    clear_screen();
    if (S.confirmDel) {
        const p = S.userPresets[S.userIdx - 1];
        drawKitHeader('DELETE?', false);
        centreText(24, String(p ? p.name : '').toUpperCase());
        kitHudTap('Buttons', { labels: ['No', 'Yes'], sel: (S.confirmIdx === 1) ? 1 : 0 });
        drawDialogYesNoRow(S.confirmIdx === 1);
        return;
    }
    drawKitHeader('USER PRESETS', false);
    const rows = ['[Save current...]'].concat(S.userPresets.map(p => p.name));
    /* a preset row: the click loads, Shift + click deletes (it asks) —
     * the band is the message's while one shows */
    const uh = !S.presetMsg && S.userIdx >= 1 && S.userPresets[S.userIdx - 1]
        ? followShift([['CLK', 'LOAD'], ['SHFT', 'DELETE']]) : null;
    renderRows(rows, S.userIdx, '', uh ? { visible: 4 } : listMsgCap(S.presetMsg));
    if (S.presetMsg) { clearListMsgBand(); centreText(58, S.presetMsg); }
    else if (uh) { fill_rect(0, MV_FOOTER_Y - 3, 128, 64 - (MV_FOOTER_Y - 3), 0); drawKitHintRow(MV_FOOTER_Y, uh); }
}

/* Numbered scrollable list, same shape as the user list. The names behind it
 * had to be harvested one index at a time (see openBaked) — while that is
 * running there is nothing to list yet, so show the progress instead of an
 * empty box. */
function renderPresetBaked() {
    /* MODULE-side presets: picking is the only thing you can do here, so it is a
     * selection overlay. The USER list is deliberately NOT — Shift edits presets
     * there (Josh, 2026-08-27), which is more than a selection.
     *
     * ⚠ The SCAN and EMPTY states keep the full screen. They are not selections:
     * one is progress with a running count, the other is a message. Squeezing
     * either into a 5-row list box would say less in less space, and the scan's
     * two lines have nowhere to go. */
    if (S.bakedScan >= 0 || !S.bakedCount) {
        clear_screen();
        drawKitHeader(modLabel() + ' PRESETS', false);
        if (S.bakedScan >= 0) {
            centreText(26, 'READING NAMES');
            centreText(40, S.bakedScan + ' / ' + S.bakedCount);
        } else {
            centreText(30, S.presetMsg || 'NO PRESETS');
        }
        return;
    }
    const rows = S.bakedNames.map((n, i) =>
        String(i + 1).padStart(3, ' ') + '  ' + (n || ('Preset ' + (i + 1))));
    renderInChain(rows, S.bakedIdx, undefined, listMsgCap(S.presetMsg));
    /* Transient feedback sits in its own row at the foot, capped out of the
     * list above by listMsgCap — it used to overlap the list's own bottom row
     * (see listMsgCap's docblock) rather than merely sit over the box border. */
    if (S.presetMsg) { clearListMsgBand(); centreText(58, S.presetMsg); }
}

/* Two-column rows: label left, value right — levels show a chevron instead.
 * The row being edited inverts so it is obvious the jog changed jobs. */
function renderMenu() {
    clear_screen();
    if (S.confirmItem) {
        /* Name the SLOT being written, not the action — "Save to Slot" is the
         * screen you are already on; which slot is about to be overwritten is
         * the thing you need to check before saying yes. */
        drawKitHeader('OVERWRITE?', false);
        centreText(24, String(S.confirmItem.label || '').toUpperCase());
        kitHudTap('Buttons', { labels: ['No', 'Yes'], sel: (S.confirmIdx === 1) ? 1 : 0 });
        drawDialogYesNoRow(S.confirmIdx === 1);
        return;
    }
    const lv = (S.levels && S.levels[S.menuKey]) || {};
    /* Inside a repeated element the level name alone is a lie — eight identical
     * "PARTS" screens with no way to tell which part you are editing. */
    const cspec = childSpec(lv);
    const title = (!S.menuKey && S.modes) ? (S.moduleId || 'MENU')
        : (cspec && S.menuChild >= 0) ? (cspec.label + ' ' + (S.menuChild + 1))
        : (lv.name || lv.label || S.menuKey || 'MENU');
    drawKitHeader(String(title).toUpperCase(), false);
    drawKitList(S.menuRowsCache.map((r, idx) => {
        /* An item row's "value" is whether it is the one in force — without it
         * a bank list is N identical rows and you cannot tell which you're on. */
        if (r.kind === 'level' || r.kind === 'child' || r.kind === 'mode')
            return { label: r.label, chevron: true };
        if (r.kind === 'item')
            return { label: r.label, value: r.selected ? '*' : '' };
        return { label: r.label,
                 value: r.cell ? String(formatValue(r.cell, r.val)) : '',
                 editing: idx === S.menuIdx && S.menuEditing && r.kind === 'param' };
    }), S.menuIdx, { emptyMsg: 'NO PARAMS' });
}

/* ---- MODULE HELP (upstream #372, on dAVEBOx's own surface) ----------------
 *
 * A stack of frames: a LIST of topics ({ items, sel }) or a TEXT page
 * ({ lines, off }). Click on a topic with `children` pushes a list, one with
 * `lines` pushes a text page; Back pops, and at the first frame leaves to the
 * Module page (the errand block). Lines are drawn as written — the file is
 * authored pre-wrapped — in the stock font, mixed case. */
const HELP_TEXT_ROWH = 8;   /* the 7-row stock glyph + 1px: five lines under the header */
function helpTextRows() { return Math.max(1, Math.floor((MV_FOOTER_Y - 11 - 2) / HELP_TEXT_ROWH)); }
function helpFrame() { return S.help ? S.help.stack[S.help.stack.length - 1] : null; }

function openModuleHelp() {
    const h = engineModuleHelp(S.comp, S.moduleId);
    if (!h) return false;
    S.help = { stack: [{ title: h.title, items: h.children, sel: 0 }] };
    S.view = VIEW_HELP;
    S.dirty = true;
    return true;
}
function helpJog(delta) {
    const f = helpFrame();
    if (!f) return;
    if (f.items) f.sel = listMove(f.items.length, f.sel, delta);
    else f.off = Math.max(0, Math.min(Math.max(0, f.lines.length - helpTextRows()),
                                      f.off + (delta > 0 ? 1 : -1)));
}
function helpClick() {
    const f = helpFrame();
    if (!f || !f.items) return;
    const it = f.items[f.sel];
    if (!it) return;
    if (Array.isArray(it.children) && it.children.length)
        S.help.stack.push({ title: String(it.title || ''), items: it.children, sel: 0 });
    else if (Array.isArray(it.lines))
        S.help.stack.push({ title: String(it.title || ''), lines: it.lines.map(String), off: 0 });
}
function helpBack() {
    if (!S.help || S.help.stack.length <= 1) return false;
    S.help.stack.pop();
    return true;
}
function renderHelp() {
    clear_screen();
    const f = helpFrame();
    if (!f) return;
    const root = S.help.stack.length === 1;
    drawKitHeader(String(root ? 'HELP: ' + f.title : f.title).toUpperCase(), false);
    const h = MV_FOOTER_Y - 11 - 1;
    if (f.items) {
        drawKitList(f.items.map((it) => ({ label: String((it && it.title) || ''),
                                           chevron: !!(it && (it.children || it.lines)) })),
                    f.sel, { h: h });
        drawKitHintRow(MV_FOOTER_Y, [['JOG', 'PICK'], ['CLK', 'OPEN'], ['BACK', 'OUT']]);
    } else {
        /* ⭑ The full 124px help files are written for: no selection bar here,
         * so none of its 3px margin; text stops just short of the scrollbar. */
        drawKitList(f.lines.map((l) => ({ label: l })), -1,
                    { h: h, rowH: HELP_TEXT_ROWH, start: f.off, labelInset: 1, rightInset: 3 });
        drawKitHintRow(MV_FOOTER_Y, [['JOG', 'SCROLL'], ['BACK', 'OUT']]);
    }
}

function renderFile() {
    clear_screen();
    const st = S.fileState;
    if (!st) { centreText(30, 'NO BROWSER'); return; }
    drawKitHeader(String(st.title || 'FILE').toUpperCase(), false);
    if (st.error) { centreText(30, String(st.error).toUpperCase()); return; }
    renderRows(st.items.map(it => (it.kind === 'dir' ? it.label + '/' : it.label)),
               st.selectedIndex, 'EMPTY');
}

/* Level read-out. Drawn OVER whichever view is up rather than as its own
 * screen: the knob is live everywhere in sound mode, so it has to be readable
 * from everywhere, and it should not cost you your place. */
function drawVolReadout() {
    /* The card itself moved to ui_movy (drawLevelCard) when Shift+Volume started
     * showing the same one everywhere — same control, one drawer. */
    /* Named with its track (Josh, 2026-08-24). The card can be raised from a
     * bank, the mixer or a module editor, and "LEVEL 1.35x" alone does not say
     * WHOSE. At the widest — "Tr 8  LEVEL  2.00x" — it is 86px in the 90px the
     * card has, so the label fits without truncation. */
    drawLevelCard(trackLevelCardText(S.track, S.volLevel), faderGainToTravel(S.volLevel));
}

/* Stable names for the Screen view's screen ids (hud/hud_frame.mjs), one per view
 * soundRender dispatches; a view missing here publishes as 'sound.view-<n>'. */
const SOUND_VIEW_NAMES = {
    [VIEW_PROMPT]: 'prompt',
    [VIEW_CFGCARD]: 'config-card',
    [VIEW_NOEDITOR]: 'no-editor',
    [VIEW_MACROS]: 'macros',
    [VIEW_BLOCKS]: 'blocks',
    [VIEW_BROWSE]: 'browse',
    [VIEW_PRESET_SRC]: 'preset-src',
    [VIEW_PRESET_LIST]: 'preset-list',
    [VIEW_PRESET_BAKED]: 'preset-baked',
    [VIEW_MENU]: 'menu',
    [VIEW_HELP]: 'help',
    [VIEW_FILE]: 'file',
    [VIEW_MODBUS]: 'mod-bus',
    [VIEW_MODBUS_GROUP]: 'mod-bus-group',
    [VIEW_MODBUS_VOICES]: 'mod-bus-voices',
    [VIEW_MODBUS_CHAIN]: 'mod-bus-chain',
    [VIEW_SLOTCFG]: 'slot-cfg',
    [VIEW_KNOBS]: 'knobs',
    [VIEW_KNOBLEGS]: 'knob-legs',
    [VIEW_KNOB_TARGET]: 'knob-target',
    [VIEW_KNOB_PARAM]: 'knob-param',
    [VIEW_GMAC_SCOPE]: 'gmac-scope',
    [VIEW_LFO]: 'lfo',
    [VIEW_LFO_TARGET]: 'lfo-target',
    [VIEW_LFO_PARAM]: 'lfo-param',
    [VIEW_WAV]: 'wav-edit',
    [VIEW_CANVAS]: 'canvas-edit',
    [VIEW_CHAIN]: 'chain-screen',
    [VIEW_ENUM]: 'enum-pick',
    [VIEW_PATCHES]: 'chain-patches',
    [VIEW_BUSES]: 'buses',
};
export function soundRender() {
    if (!S.active) return false;
    if (isTextEntryActive()) { hudScreen('text-entry'); kitHudTap('Keyboard', getTextEntryView()); drawTextEntry(); return true; }
    /* At the TOP LEVEL the screen keeps the clip banks' display law (Josh,
     * 2026-08-23): it shows while the jog is touched or the bank-display
     * window is open — the SAME flags the banks read — and otherwise stands
     * down so drawUI falls through to the track overview. Sound mode stays
     * ACTIVE underneath (input, knobs, the bank walk); only the drawing
     * yields, and touching the jog brings the screen back, exactly as on any
     * other bank. Held gestures keep it up: an in-progress row edit, the knob
     * card (S.touchedIdx), the volume gesture and its readout window. Track
     * flavour only — the session buses are not banks and never yield. */
    /* (The bus list no longer yields: it is a screen you opened — Shift +
     * Note/Session or the Session map's FX pads — and stays until Back.) */
    /* ⭑⭑ THE PROMPT YIELDS; THE MENU DOES NOT (Josh, 2026-08-28: "it's not a
     * bank"). The display law belongs to BANKS — show while the jog is touched
     * or the window is open, otherwise stand down to the track overview — and
     * after the respec the only thing here that IS a bank is the prompt.
     *
     * The MENU is a screen you deliberately opened, so it stays up until it is
     * dismissed. That is the whole distinction the respec drew: arriving on a
     * bank is not the same as asking for a screen, and it would be perverse for
     * a menu you clicked into to vanish because you stopped touching the jog.
     * ⚠ Before the respec this test read VIEW_BLOCKS, correctly — the menu WAS
     * the bank then. Moving it to the prompt is the same rule, re-pointed at
     * the thing that now carries the bank's identity. */
    /* ⭑⭑ THE ONE LAW owns this too (Josh, 2026-09-01): the card — and the
     * prompt IS the SOUND + CONFIG card — shows iff bank mode is on or a knob
     * peeks. bankCardVisible() is the render's one owner of that answer; the
     * old reads here (GS.jogTouched, the transient bankSelectTick window) were
     * exactly the retired display drivers, and they were the "jog touch peeks
     * the card" half of the S+C-as-active-bank bug. */
    /* ⭑ THE GLOBAL MACROS PAGE rests like the track MACROS bank, under
     * SESSION's display law: it shows while a knob is touched or the jog
     * reveals the mixer page (sessMixerShown), and otherwise stands down to
     * the session overview. */
    if (S.gmac && S.view === VIEW_MACROS &&
            (hudRestPass() || (S.touchedIdx < 0 && !sessMixerShown())))
        return false;
    if (isCardView(S.view) &&
            !soundIsGlobal() && !S.enterSession &&
            !S.instrEditing && !S.busLevelEditing &&
            (hudRestPass() ||         /* the Screen view's overview pass (ui_render hudDescribeKnobs) */
             (S.touchedIdx < 0 && !S.volTouched &&
              !(S.volShownUntil >= 0 && GS.clockMs <= S.volShownUntil) &&
              !bankCardShown())))     /* + the jog-touch reveal (a render gate) */
        return false;
    hudScreen('sound.' + (SOUND_VIEW_NAMES[S.view] || 'view-' + S.view));
    if (S.view === VIEW_PROMPT) renderPrompt();
    else if (S.view === VIEW_CFGCARD) renderConfigCard();
    else if (S.view === VIEW_NOEDITOR) renderNoEditor();
    else if (S.view === VIEW_MACROS) renderMacros();
    else if (S.view === VIEW_BLOCKS) renderBlocks();
    else if (S.view === VIEW_BROWSE) renderBrowse();
    else if (S.view === VIEW_PRESET_SRC) renderPresetSrc();
    else if (S.view === VIEW_PRESET_LIST) renderPresetList();
    else if (S.view === VIEW_PRESET_BAKED) renderPresetBaked();
    else if (S.view === VIEW_MENU) renderMenu();
    else if (S.view === VIEW_HELP) renderHelp();
    else if (S.view === VIEW_FILE) renderFile();
    else if (S.view === VIEW_MODBUS) renderModBus();
    else if (S.view === VIEW_MODBUS_GROUP) renderModBusGroup();
    else if (S.view === VIEW_MODBUS_VOICES) renderModBusVoices();
    else if (S.view === VIEW_MODBUS_CHAIN) renderModBusChain();
    else if (S.view === VIEW_SLOTCFG) renderSlotCfg();
    else if (S.view === VIEW_KNOBS) renderKnobs();
    else if (S.view === VIEW_KNOBLEGS) renderKnobLegs();
    else if (S.view === VIEW_KNOB_TARGET) renderKnobTarget();
    else if (S.view === VIEW_GMAC_SCOPE) renderGmacScope();
    else if (S.view === VIEW_KNOB_PARAM) renderKnobParam();
    else if (S.view === VIEW_LFO) renderLfo();
    else if (S.view === VIEW_LFO_TARGET) renderLfoTarget();
    else if (S.view === VIEW_LFO_PARAM) renderLfoParam();
    else if (S.view === VIEW_WAV) renderWavEdit();
    else if (S.view === VIEW_CANVAS) renderCanvasEdit();
    else if (S.view === VIEW_CHAIN) renderChainScreen();
    else if (S.view === VIEW_ENUM) renderEnumPick();
    else if (S.view === VIEW_PATCHES) renderChainPatches();
    else if (S.view === VIEW_BUSES) renderBuses();
    /* The editor draws the whole frame itself, header and footer included —
     * clear_screen() is its own first call, exactly as on the host. Falling
     * through to renderEdit when it declines is deliberate: it returns false
     * for a page kind it does not draw, and davebox's own editor is the
     * FALLBACK for that case. ⚠ It is not "the shipped one" — this comment used
     * to say so, inheriting the same false claim as PP_EDITOR's own note. The
     * grid is shipped; renderEdit catches what it will not draw. */
    else if (ppOn && drawParamPages()) {
        hudScreen('sound.params');
        if (ppLaneLocked()) ppLaneFooter();
        else if (soundPageBarShown()) ppPageBarFooter();
    }
    else {
        /* ⚠⚠ IT DECLINED. Note it so ppSync takes the grid down on the next
         * tick: without this the knobs keep going to a grid that is not on
         * screen. Only when `ppOn` — the ordinary path here is simply
         * davebox's own editor being the right one. */
        if (ppOn) ppDeclinedDraw = true;
        renderEdit();
    }
    /* The level readout wins: it is the same box in the same place, and the
     * volume knob is a deliberate second gesture on top of this one. */
    if (S.volShownUntil >= 0 && GS.clockMs <= S.volShownUntil) drawVolReadout();
    return true;
}
