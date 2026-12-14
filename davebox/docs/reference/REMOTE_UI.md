# dAVEBOx Remote UI — Architecture & Reference

A browser-based clip editor for dAVEBOx: piano-roll (melodic + drum), a
conductor responder panel, transport + live playhead, per-track mute/solo,
a song timeline, instrument and effect pickers,
and edge zoom bars — driven over the network, in sync with the hardware.

This is the **master reference** for how the remote UI works end-to-end, for future
iteration and refactoring. For the exhaustive per-key parameter list see
[`DAVEBOX_API.md`](DAVEBOX_API.md); for the host bridge see
[`SCHWUNG_PATCHES.md`](SCHWUNG_PATCHES.md).

---

## 1. Where the pieces live

| Piece | Repo / file | Role |
|---|---|---|
| **Browser editor** | `web_ui.html` (this repo) | The entire UI — one standalone HTML file (inline `<script>` + `<canvas>`). **NOT** part of the `ui/` esbuild bundle; runs in a real browser (Chromium), not QuickJS. |
| **DSP snapshot + write handlers** | `dsp/seq8.c` (`seq8_remote_snapshot()`) + `dsp/seq8_set_param.c` | Emits the read snapshot; handles all writes. |
| **Host bridge** | `schwung-manager/` (upstream PR `charlesvestal/schwung#148`) | Discovers the active overtake tool, serves its `web_ui.html` under a **Tool tab**, bridges params over the `overtake_dsp:` SHM prefix. |

dAVEBOx is a `component_type: "tool"` (overtake) module — it has no chain slot, so the
manager reaches it through the shim's `overtake_dsp:` prefix rather than a slot's
`synth:`/`fxN:` prefix.

---

## 2. The spine — data flow

```
 browser (web_ui.html)                 schwung-manager                 DSP (seq8.c)
 ─────────────────────                 ───────────────                 ────────────
   getParam(k)  ────────────►  (seeded from snapshot; no live read) 
                               probe overtake_dsp:module_id → "davebox-sound" (SA)
                               poll overtake_dsp:rui_poll  ──────────►  get_param("rui_poll")
                               (rev changed?) ── yes ──►               "rev:on:tick:bpm"
                               get_param("state") ─────────────────►  seq8_remote_snapshot()
                               ◄──── flat JSON of rui_* fields ───────  → out buffer (64 KB)
   applyParams(kv) ◄── push ── seed browser KV with rui_* fields
   parseModel() → M
   render

   setParam(k,v) ──────────►  set_param WS message
                              shadow_direct_set_param("overtake_dsp:"+k) ─►  seq8_set_param.c
```

**Two hard rules that shape everything:**

1. **Reads are snapshot-only.** The WS protocol (`schwung-manager/remote_ui.go`) has message
   types `subscribe / set_param / get_hierarchy / …` but **no `get_param` round-trip**. The
   browser's `getParam(k)` only returns fields the manager already pushed. So **anything the
   UI displays must be emitted as a `rui_*` field** in the `state` snapshot. The pre-existing
   per-page getters (`tN_cC_ccsv_*`, etc.) are *not* reachable from the browser.

2. **Writes are arbitrary passthrough.** `setParam(P+key, val)` (P = `"overtake_dsp:"`) reaches
   the DSP's `set_param` for any `tN_*`-prefixed key. So all *editing* reuses existing set keys.

**Snapshot buffer ceiling = 64 KB** (`SHADOW_PARAM_VALUE_LEN`, `schwung/src/host/shadow_constants.h`).
Every unbounded loop is therefore reserve-guarded — see §8 item 2.

**Rev-gated poll (perf).** While playing, the manager reads the cheap `rui_poll` digest each
tick and only re-reads the heavy `state` snapshot when the content rev changed, pushing just
the playhead otherwise.

**SPLIT REV COUNTERS (2026-07-19).** Two monotonic counters serve two different consumers:

- **`rui_content_rev`** — the BROWSER-facing counter: bumped on EVERY content change. It is
  what the `rui_poll` digest and the snapshot's `rui_rev` JSON field report, and what drives
  the manager's rev-gated re-pull.
- **`rui_rev`** — the DEVICE-JS remote-edit signal (served by the `rui_rev` get_param,
  unchanged semantics): a bump makes the on-device JS re-read the `rui_dirty` clip digest.
  It must NEVER be bumped by local live-recording writes (2026-07-06 record-disarm hang) or
  by a `state_load` the device itself initiated (double full-sync).

**RULE for every content-mutating `set_param` handler** (pinned by `tests/test_rui_rev.c`):
- Discrete ops (note edits, clip transforms, pfx edits, launches…): **`rui_mark(inst, t, c)`**
  — bumps BOTH counters + records the dirty clip. Use **`rui_mark_rec(inst, tr, t, c)`** when
  the handler can run while the track is live-recording (bumps content-only in that case).
- High-frequency / device-local writes (record paths, arp-record, `state_load`):
  **`rui_content(inst)`** — content-only.
- A handler that bumps NEITHER leaves the browser stale until an unrelated bump or the 30s
  backstop — the root cause of the 2026-07-19 "remote UI lags far behind the device" bug.

---

## 3. The `rui_*` snapshot contract (the fragile seam)

Every field below is emitted by `seq8_remote_snapshot()` (`dsp/seq8.c`, ~line 5386) as a
string value in a flat JSON object, and parsed by `parseModel()` (`web_ui.html`, ~line 459).
**Field ORDER is NOT a contract** — both the manager (`json.Unmarshal` into a map) and the
browser (`get()` by key) parse by key, so fields may be emitted in any order and reordered
freely. What *is* a contract is
each field's **intra-value delimiter format** — the web parser splits each value on its `:` /
`,` / `;` / `|` separators, so a value's own layout must match the parser. All are scoped to
the *selected* track/clip/lane (`rui_sel`) unless noted. Adding a field is additive; the web
parser is tolerant of missing/short forms.

| Field | Format | Notes |
|---|---|---|
| `rui_rev` | `<uint>` | **`rui_content_rev`** (browser-facing content counter — NOT the device-JS `rui_rev`; see §2 split-counters note); drives the rev-gated poll. |
| `rui_play` | `on:tick:bpm[:devms]` | `on` 0/1; `tick` = playhead via `rui_playhead_tick()` (melodic: `current_clip_tick`; drum: the DISPLAYED lane's own clock — `rui_sel_lane`, else lane 0 — audible-mapped; u32, wraps in the **loop window**); `bpm` int; `devms` (PLAYING only) = device-clock ms (`rui_frames*1000/44100`, free-running, resets only on re-instantiation) — the browser time-bases playhead corrections on it so delivery latency cancels. |
| `rui_sel` | `track:clip:lane` | Selection. `lane` = −1 melodic, else drum lane index. |
| `rui_clip` | `len:tps:loop_start:dir:au_mode:au_chops` | Grid-reference clip (drum → active drum clip lane 0; melodic → selected clip). Steps + ticks/step. `au_mode:au_chops`: on an Audio track `0` and 1 (its clip plays its own sample, no roll); on a Slicer `1` and the slot's chop count (one chop per step, Chop 1 = note 0); `-1:0` on any other track. Always written (the browser's per-key cache is sticky). |
| `rui_glob` | `key:scale:swing_amt:swing_res:launch_quant:scale_aware:groove_kind:groove_amt` | Globals, all ints. `swing_amt`/`swing_res` are the groove seen as a swing (0 when the groove is not one). New fields are only ever appended. |
| `rui_scale` | 12 chars `010…` | Pitch-class membership (key applied); shades roll rows / folds. |
| `rui_pfx` | 29 colon-sep ints, or `""` | Per-clip FX (Note FX + delay + seq-arp). Order defined at the emit site. Drum → selected lane's pfx. |
| `rui_lane` | `len:tps:loop_start:dir`, or `""` | Selected **drum lane** geometry. |
| `rui_steps` | sparse `s:iter:rand:ratch:nudge;`, or `""` | Non-default melodic step trig conditions, every step from 0 to the loop's end (a grown clip's past 256 too). Emitted after the notes, reserve-guarded like them. |
| `rui_dsteps` | same, selected drum lane | |
| `rui_index` | 8 records `;`, each `pm:ac:qc:pl:<16 has-bits>:route:chan:mute:solo:follows` | Per-track session state. `pm` 0 melodic / 1 drum / 2 conductor / 3 Audio / 4 Slicer; 16 has-bits (drum scans `drum_clips[]`); `route` 0 Schwung / 1 Move / 2 External; `chan` 1-based; `mute`/`solo` 0/1; `follows` 1 + the track whose instrument a MIDI track plays, 0 none. |
| `rui_song`, `rui_song_*`, `rui_ans`, `rui_busy`, `rui_cat` | see `DAVEBOX_API.md` → *Requests from the browser editor* | The song, and the device UI's answers. |
| `rui_cond` | `condTrk:condClip:lock;resp,oct,when;…×8`, or `-1:-1:0` | Conductor + per-track responder map, from the conductor track's active clip. |
| `rui_dlanes` | 32 records `;`, each `note,has,mute,solo,length,loop_start,tps` | Drum mode only. |
| `rui_dnotes` | `L\|tick:vel:gate,…;L2\|…` | Drum hits per non-empty lane. |
| `rui_notes` | `tick:pitch:vel:gate;`, or `""` | Melodic clip notes (absolute clip ticks). |
| `rui_trunc` | `0` or `1` (JSON number, ALWAYS emitted) | `1` when a reserve-guarded loop (`rui_dnotes` / `rui_notes` / `rui_steps` / `rui_dsteps`) dropped content at the 64 KB budget. Emitted unconditionally: the browser's per-key cache is sticky, so an absent-when-clean key would pin a stale `1`. Drives the "clip too dense — some notes hidden" badge. |
| `rui_poll` (standalone get_param) | `rev:on:tick:bpm[:devms]` | Cheap digest for the rev-gated poll; not inside `state`. `devms` PLAYING only — the stopped digest must stay **byte-stable** (the shim pushes on digest *change*; an always-ticking field would push forever at idle). |

**When you change a format, update the parser in `web_ui.html` *and* the test in
`tests/test_remote_snapshot.c` in the same commit.** This is the seam a regression harness
should pin (see §9).

---

## 4. Write keys (families)

All writes are `R.setParam(P+key, value)` (P = `"overtake_dsp:"`), each followed by
`afterEdit()` and usually `pullSoon()`. Full signatures in [`DAVEBOX_API.md`](DAVEBOX_API.md).

- **Global:** `bpm`, `swing_amt`/`swing_res` (the groove seen as a swing; the groove's own
  keys — `groove_kind`, `groove_amt`, … — are in `DAVEBOX_API.md`), `launch_quant`, `scale_aware`,
  `transport` (`play`/`stop`/`restart`/`play_focus:T:C`), `launch_scene`, `mute_all_clear`,
  `undo_restore`/`redo_restore`, `bake`, `clip_copy`/`drum_clip_copy`.
  > ⚠️ **New global keys are silently dropped by the host** (see repo CLAUDE.md). Only
  > grandfathered globals work; otherwise piggyback onto a `tN_*` push.
- **Key/Scale** are never written raw: they go through the device's rule (`requestKeyScale`). With
  melodic content the page asks *Transpose clips?* first (Yes/No, as the device); the commit is
  `t0_xpose_apply "oldK oldS newK newS 1 1"` — the engine's transpose, the trailing `1` marking it
  as the browser's so the engine bumps `rui_rev` and the device re-syncs. No writes nothing.
- **Instrument, type, effects and every song edit** are not written here at all: the page asks the
  device UI (`ui_ask`, `web_ui_ask.js`), which runs its own function and answers. Never write
  `tN_route`, `tN_channel`, `tN_pad_mode` or a `song_*` key from the page: the macro and automation
  cleanup, the one-owner rule, the refusals and the Undo are the device UI's.
- **Per-track:** `tN_mute`, `tN_solo`, `tN_launch_clip`,
  the transforms `tN_cC_beat_stretch`, `_clock_shift`,
  `_nudge`, `_lgto_apply`, `_crop` (and per lane `tN_cC_lL_*`, ALL LANES
  `tN_cC_all_lanes_*`). ⚠ Always name the clip: the bare `tN_*` and `tN_lL_*` forms edit the
  track's ACTIVE clip, which is often not the one on the page. ⚠ The transforms are refused by the DSP (silently — the
  page just sees nothing change) while the loop does not start at step 1; the
  Crop button fixes that. See `DAVEBOX_API.md` → *Loop at step 1*.
- **Per-clip (`tN_cC_*`):** `ruisel` (select), `clear`/`hard_reset`, `loop_set` (packed
  `(ls<<16)|len`), `resolution`, `dir`, `pfx_set`, `cond_resp`/`_oct`/`_when`/`_lock`,
  `step_S_*`,
  `notes_op` (atomic multi-op batch — format `"op args;op args;…"` with ops `a`/`d`/`m`/`r`/`v`;
  the browser's `emitBatch()` packs a whole multi-note edit into one write + one rev bump).
- **Per-drum-lane (`tN_cC_lL_*`):** `note_add`/`_del`/`_move`/`_resize`/`_vel`, `loop_set`,
  `clear`, `mute`/`solo`, `lane_note`, `euclid_stamp`, `pfx_set`. (The reliable drum-clip
  allocation trigger — see DSP CLAUDE.md.)

**Coalescing constraint — ON-DEVICE PATH ONLY:** the on-device JS channel keeps only the **last**
`set_param` per audio buffer, and `shadow_send_midi_to_dsp` shares it — there, multi-field
operations must be a **single atomic key** (e.g. `loop_set` packs `ls`+`len`) or defer to `tick()`.
The REMOTE path is different (verified in the host shim): browser `overtake_dsp:` writes ride the
slow shadow_param ring as **serialized synchronous round-trips — no coalescing** — which is why the
cross-lane drum move can safely send `_note_del` + `_note_add` as two writes. Remote code still
prefers atomic keys (`notes_op`) for atomicity and fewer round-trips, not because of coalescing.

---

## 5. DSP side (`dsp/seq8.c`)

- **`seq8_remote_snapshot(inst, out, out_len)`** (~5386, in a ~6735-line file) — builds the flat JSON with the guarded
  `APP(...)` snprintf-cursor macro. Reads `inst->rui_sel_track`/`_clip`/`_lane` for scoping.
  Read-only + side-effect free (does not touch `state_dirty`).
- **`rui_touch(inst)`** — bumps BOTH counters + sets dirty-full (whole-set scope). Prefer
  `rui_mark`/`rui_mark_rec`/`rui_content` per the §2 rule for anything clip-scoped.
- **Selection is DSP state:** `tN_cC_ruisel` sets `rui_sel_track`/`_clip`; drum lane via
  `rui_sel_lane`. The snapshot is always for the current selection.
- **Storage the snapshot reads:** melodic notes `tracks[t].clips[c].notes[]`; drum
  `tracks[t].drum_clips[c]->lanes[l].clip.notes[]`; conductor `inst->conductor_track`
  + per-clip `cond_resp/oct/when[NUM_TRACKS]`/`cond_lock`; mute/solo `inst->mute[]`/`solo[]`.
- **No RT-thread logging** from the render/tick path (drops audio); log only from set/get_param.

---

## 6. Web UI side (`web_ui.html`)

### 6.1 Transport API + mock shim
`R = window.schwungRemote` (injected by the manager): `getParam(k) → Promise`, `setParam(k,v)`,
`onParamChange(cb)` (manager pushes). `P = "overtake_dsp:"`.

A **mock shim** (`if (!window.schwungRemote) { … }`, ~line 284) synthesizes the `rui_*` fields
and honors writes so the whole editor **previews in a plain browser** — invaluable for
iteration. Serve the file and open it; it seeds a sample set. Keep the shim in sync when you add
a field or key. ⚠️ A **backgrounded browser tab throttles `requestAnimationFrame` to 0**, so the
playhead appears frozen in a hidden preview tab — not a bug; foreground it, or unit-test the
math in node.

### 6.2 Model + poll cycle
- **`parseModel()`** (~459) reads the KV and builds **`M`** — `{play, sel, clip, glob, scaleMask,
  pfx, notes, dnotes, dlanes, laneInfo, tracks[], cond, rev, …}`. Small parsers per
  field (`parseCond`, …).
- **`applyParams(params)`** (~1925) merges pushed `rui_*` keys into `kv`, re-parses `M`, re-anchors
  the playhead, and renders. Guards a post-edit **suppress window** so an in-flight optimistic
  edit isn't clobbered by a stale snapshot, and a `dragging` guard.
- **`refresh()`** (~1954) polls all `rui_*` keys (or `R.resubscribe()`), then `applyParams`.
  **`pullSoon()`** schedules a `refresh` ~130 ms after an edit; **`afterEdit()`** marks local
  optimism.

### 6.3 Coordinate system (shared across all three bands)
```
ZB = 12                          // edge zoom-band thickness
GUTTER = 48 + ZB (=60)           // left gutter (pitch labels; zoom bar occupies the left ZB)
RULER  = 24 + ZB (=36)           // top ruler (bar numbers + loop brace; zoom bar in top ZB)
STEPBAND = 28                    // bottom step-edit band
PXPERTICK = 0.6 (H zoom)  ROWH = 14 (V zoom)  scrollX/scrollY
xOfTick(t) = GUTTER + t*PXPERTICK - scrollX     tickOfX = inverse
yOfRow(r)  = RULER  + r*ROWH     - scrollY
BEAT_TICKS = 96   BAR_TICKS = 384   TICKS_PER_STEP = 24 (default tps)
```
The **velocity** and **automation** bands (below the roll) map x through the **same `xOfTick`
(same `GUTTER`)** as the roll — so notes, velocity stems, and automation stay column-aligned.
Bumping `GUTTER`/`RULER` shifts all three equally (that's how the zoom bars got their reserved
bands without breaking alignment).

### 6.4 Render pipeline
- `renderChrome()` transport/status; `renderSession()` the track headers + scene grid (badges:
  conductor `C`, responder `•`, mute `M`, solo `S`; the `☰` gear opens route/channel);
  `layout()` sizes the canvas + rows; `draw()` paints the roll (ruler, gutter, notes/drum hits,
  loop brace, step band); `renderSidePanels()`/`renderInspector()` the accordion inspector
  (Clip / FX / Conductor panels + note/step/drum edit bars); `drawVel()` the velocity band.
- **Playhead** `phStep()` (~1972): a `#playhead` DOM overlay moved by `translateX` each rAF frame
  via **client-side tempo extrapolation** — `est = anchorTick + elapsed·(BEAT_TICKS·bpm/60000)`,
  re-anchored to the device tick every poll, **wrapped within the device loop window
  `loopTicks()`** (NOT `displayTicks()`, which rounds up to a bar). rAF runs only while playing.
- **Zoom bars** `wireZoomStrip()` (~2028): the `.zh`/`.zv` overlays live in the reserved ruler/
  gutter ZB bands; drag adjusts `PXPERTICK`/`ROWH` within the same clamps as the H/V buttons,
  then `clampScroll()` + `draw()`.

---

## 7. Subsystem map (where each feature lives)

| Feature | Web (`web_ui.html`) | DSP read | DSP write |
|---|---|---|---|
| Session grid + launch | `renderSession`, `launchScene`/`launchClip`, `selectClip`, `dropClip` | `rui_index` | `launch_scene`, `tN_launch_clip`, `tN_cC_ruisel`, `clip_copy` |
| Piano roll (melodic) | `draw`, note gestures, `renderNoteEdit` | `rui_notes`, `rui_clip`, `rui_scale` | `tN_cC_lL_note_*` (drum) / melodic step+note keys |
| Drum lanes | `renderDrumPanel`, `drumHitAt`, `drumAdd/Delete` | `rui_dlanes`, `rui_dnotes`, `rui_lane` | `tN_cC_lL_*` |
| Step edit | `renderStepEdit` | `rui_steps`/`rui_dsteps` | `tN_cC_step_S_*` |
| Conductor | `renderCondPanel`, `condEligible`, session badges | `rui_cond`, `rui_index.pm` | `tN_cC_cond_resp/oct/when/lock` |
| Transport + playhead | `renderChrome` `#xport`, `phStep` | `rui_play` | `transport` |
| Per-track menu / mute / solo | `openTrackGear` (☰, right-click) | `rui_index` (`mute`,`solo`) | `tN_mute`, `tN_solo` |
| Instrument / type / effects | `web_ui_pick.js` `openInstrPicker`, `openFxPicker`, `setTrackMode`; `web_ui_sound.js` | `rui_index`, `rui_cat` | `ui_ask` `inst` / `mod` / `fxmove` / `mode` |
| Song view, region clip editor | `web_ui_song.js` | `rui_song*`, `rui_ans` | `ui_ask` song verbs; the notes with `tN_cC_*`, C a hidden song row |
| Context menus | `web_ui_menu.js` `menuFor`, `openMenu`; each view registers its own | — | the edits of that view |
| Loop brace | `setLoop`, `loopHandleAt` | `rui_clip`/`rui_lane` | `tN_cC_loop_set` / `tN_cC_lL_loop_set` / `tN_cC_all_lanes_loop_set` (drum all-lanes) |
| Zoom | `wireZoomStrip`, H/V buttons | — (view state) | — |
| Collapsible bands | `saveBands`, `bandsApply` | — | localStorage (`dbx_velOpen`/`dbx_autoOpen`) |

### The Song view

The song is drawn from the `rui_song*` fields and edited only through `ui_ask`, so a refusal, an
Undo step or a card is the device's. A region's clips open in the ordinary piano roll: the page
selects the clip the region plays there (`tN_cC_ruisel`, C the Session slot of a link, or 17 + row
for a unique region's copy) and `songRollTick` gives the roll its playhead. `aud` makes Play loop the
region while it is open; the page ends it on close and on `pagehide`, and Play in the Move's own
Song Mode ends one a lost page left on. Audio and Slicer copies have no roll.

### Context menus

`menuFor(selector, open)` registers what a thing offers; one `contextmenu` listener and one
press-and-hold (400 ms) on the document serve every view, so rebuilt markup needs no wiring. The two
canvases read their own pointer and are registered with `{hold: false}`: the timeline's held finger
puts the menu up AND arms the drag (moving takes the menu away), and the roll's right button is a
delete over the notes, its menu waiting for a press that hit and wiped nothing. The click a lifted
finger makes is swallowed (`menuAte`). Tests: `test_web_song`, `tools/websmoke/smoke_menu.mjs`.

The HUD still has no layout for the song screen: the song overview's own record (`SongOverview`) is
not one `ui/hud/contrib/layer.mjs` maps, so only the parts drawn with the shared kit widgets reach it.

---

## 8. Invariants & gotchas (hard-won)

0. **The manager pushes per-client DELTAS (2026-08-16).** `serviceToolClients` diffs each new
   snapshot against the last one the client ACKED and sends only changed keys; a key that LEFT the
   snapshot arrives as an explicit `""` (the browser kv cache is sticky — an omitted key would pin
   its stale value forever). Anything that resets a client's `toolSynced` (subscribe, resubscribe,
   tool arrival) also clears its delta base, so fresh/rejoining clients always get the full map
   (`snapshot_delta_test.go` pins all of this). Consequence for the BROWSER: a rejected push is no
   longer healed by "the next push carries everything" — `applyParams`'s reject paths (mid-drag,
   post-edit suppress window) must **stash the message and replay it** once the condition clears
   (`stashRejected` in `web_ui_seq.js`; an accepted message drops the stashed keys it supersedes).
   The split files: shell `web_ui.html`, transport/parsers/mock in `web_ui_core.js`, render/edit in
   `web_ui_seq.js`, the Mixer view in `web_ui_mix.js`, the Sound view in `web_ui_sound.js`, the
   generated param editor in `web_ui_params.js` — classic scripts sharing one global scope, order
   pinned by `tests/host/test_web_ui_assets_shipped.sh`.
   **Beyond the rui snapshot, two more data surfaces exist (2026-08-16):** the MIXER wire
   namespace (`chain:<0-7>:<strip key>` / `move_fx:<1-4>:<strip key>` — `subscribe_mixer` seeds,
   the notify ring pushes live; manager side in `schwung-manager/mixerkeys.go`, addressing law
   mirrored from `ui/ui_engine.mjs` and pinned by `tests/host/test_web_mixer_bus_law.sh`), and
   per-COMPONENT metadata (`get_hierarchy {slot, component}` → hierarchy + chain_params + values;
   works for `move_fx:<b>:fx<k>` too). A module shipping its own `web_ui.html` is hosted by the
   Sound view as an iframe running its OWN slot-scoped standalone connection
   (`?schwungStandalone=1&slot=<t>`) — never a postMessage bridge.
1. **Display = snapshot fields only.** No live `getParam` round-trip. New UI data ⇒ new `rui_*` field.
2. **64 KB snapshot budget — truncation-safe.** `seq8_remote_snapshot` reserves `RUI_TAIL_RESERVE`
   (96 B) of tail headroom: the unbounded loops (`rui_dnotes`, `rui_notes`) stop before the buffer end so
   the closing `"}` ALWAYS fits — an over-large clip degrades to fewer notes, never a mid-token truncation
   (which the manager silently drops → bricked editor). Field order is NOT load-bearing (manager parses
   JSON by key; browser `get()` by key). When any guarded loop truncates, the snapshot emits `rui_trunc:1`
   before the closing brace (≈14 B, fits inside the reserve) → the browser shows a non-blocking "clip too
   dense — some notes hidden" badge. Pinned by the pathological-overflow case in
   `tests/test_rui_budget.c` (it asserts a valid `}` close and `rui_trunc:1`; the realistic case asserts
   it is ABSENT).
   ⚠ The old **`rui_cc` focus gate** — which kept a focused CC lane's breakpoints out of the general
   snapshot — went with the CC lanes in P8 (2026-09-03). Automation is the parameter store now, and it is
   edited on the device's AUTOMATION bank; the remote UI has no automation surface.
3. **Playhead wraps the loop window, not `displayTicks()`.** The device wraps `current_clip_tick`
   in `[loop_start, loop_start+length)·tps` (`playback_audible_cct`). Wrapping the extrapolation
   at the bar-rounded `displayTicks()` made it overshoot/jump on non-bar clips.
4. **Hidden-tab rAF throttling** freezes the playhead in a backgrounded preview tab (not a bug).
5. **Coalescing:** last `set_param` per buffer wins; multi-field edits must be one atomic key.
6. **`rui_touch()`** on content edits, or the rev-gated poll won't re-read.
7. **Alignment:** roll / velocity / automation all use `GUTTER` + `xOfTick`.
8. **`web_ui.html` is standalone** (not the `ui/` bundle). Deploy = `build_sound.sh` copies it into
   `dist/davebox-sound/`, or `cp web_ui.html dist/davebox-sound/ && install_sound.sh` for a web-only
   change (no DSP recompile). ⚠ Legacy's paths are `dist/davebox/` + `install.sh` — the module id
   differs per build, which is exactly the trap in 11 below.
11. **⚠⚠ `module_id` is used by the manager as a DIRECTORY NAME**
    (`modules/<category>/<module_id>/web_ui.html`), so it must be THIS BUILD'S id, not a constant.
    It was hardcoded `"davebox"` and SA installs as `davebox-sound`, so the manager looked in a
    directory that does not exist and the remote UI never appeared — while
    `test_remote_snapshot` asserted the hardcoded string and stayed green. Both halves now take it
    from `-DDAVEBOX_MODULE_ID` / `--define:DAVEBOX_MODULE_ID` (`b9cfa29e`).
9. **Mock shim** must learn every new field/key or browser preview drifts from device.
10. **Optimistic edits + suppress window:** local mutation renders immediately; a `~130 ms`
    `pullSoon()` reconciles; `applyParams` ignores stale snapshots during the suppress window.

---

## 9. Extending / refactoring

**Add a read field (something new to display):**
1. Emit it additively in `seq8_remote_snapshot()` (choose a compact format; keep parsers tolerant).
   Gate it behind a focus/visibility key if it can be large.
2. Parse it in `parseModel()` → `M.<field>`; teach the **mock shim** to synthesize it.
3. Consume it in the relevant render fn.
4. Pin its shape in `tests/test_remote_snapshot.c` (drive the DSP to emit it, assert the string).

**Add a write (something new to edit):**
1. Use a `tN_*`-prefixed `set_param` (avoid new *global* keys — silently dropped; piggyback a
   per-track push). Handle it in `dsp/seq8_set_param.c`; call `rui_touch()` if the UI should re-read.
2. Wire the gesture in `web_ui.html` (`R.setParam(P+key,val); afterEdit(); pullSoon()`), and honor
   it in the mock shim's `setParam` so preview reflects the edit.

**Regression-safety seam (TODO).** The `rui_*` DSP-emit ↔ web-`parseModel` format is the fragile
contract — a DSP format tweak can silently break the UI. A harness that drives the DSP to emit
each `rui_*` field and pins its shape (extending `tests/test_remote_snapshot.c`), and/or a shared
schema both sides assert, would catch this. Not yet built.

---

## 10. Testing

- **Off-device:** `tests/run.sh` (white-box; `#include`s `seq8.c` + stub host).
  `tests/test_remote_snapshot.c` pins the snapshot fields; `tests/test_remote_note_edit.c` the
  note write path; `tests/test_remote_ask.c` and `tests/js/test_remote_ask.mjs` the requests;
  `tests/js/test_web_song.mjs` the Song view's gestures.
- **Browser preview:** serve `web_ui.html` and open it (mock shim). Verify rendering + non-rAF
  interactions; foreground the tab to see the playhead animate; unit-test animation math in node.
- **On-device:** the manager serves the file live; `build.sh`+`install.sh` (or `cp`+`install.sh`
  for web-only), then reboot/reload. md5-verify the deployed `web_ui.html`/`dsp.so`.
