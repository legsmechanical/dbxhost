# dAVEBOx SA — DSP

Read this when starting DSP work. Covers what the module's root [`CLAUDE.md`](../CLAUDE.md) does not.

> **Provenance:** ported from the frozen Legacy repo on 2026-08-14 and re-verified against this
> tree (file sizes, include order, the setparam split, the state version and the log path were all
> re-measured, not copied). The subtree merge carried the code but not this file.

## Files

`seq8.c` (~7430 lines) is the single translation unit — it `#include`s ten sibling `.c` files at
fixed positions. There are no extern declarations between them and **none compile standalone**.

| file | ~lines | contents |
|---|---|---|
| `seq8_state.c` | 1275 | state persistence: JSON parse helpers, serialize, load/migration |
| `seq8_looper.c` | 488 | global MIDI looper (`looper_mark_active`/`silence_active`, `perf_apply`, `looper_tick`/`stop`) |
| `seq8_tonality.c` | 143 | effective key/scale, transpose remap LUT, `scale_transpose`/`note_abs_degree` |
| `seq8_pfx.c` | 346 | pfx-chain note gen + scheduling + playback-direction helpers |
| `seq8_drum.c` | 367 | drum per-lane play-effects engine (`drum_pfx_*`, `drum_lane_note_off_imm`) |
| `seq8_arp.c` | 374 | SEQ ARP engine (`arp_*`) |
| `seq8_bake.c` | 1270 | Print/Bake: offline pfx-chain apply, conductor bake offset, melodic/drum bakes |
| `seq8_bake_auto.c` | ~400 | a bake with the clip's own effects automated (`bka_*`): the passes played through the lanes a tick at a time, for a clip, a scene, the print and the export |
| `seq8_convert.c` | 306 | track-type conversion (melodic ↔ drum ↔ conduct) |
| `seq8_set_param.c` | 1248 | `sp_ctx_t` + the dispatcher shell; branch bodies live in `dsp/setparam/` |
| `seq8_render.c` | 1146 | `render_block` (audio-callback driver) + master-clock seam helpers |
| `seq8_param_auto.c` | ~330 | per-parameter automation: store ops, evaluation, its own project file |
| `seq8_record.c` | ~650 | the recorder: a scratch copy of a track played by the real engine (`track_play_tick`) to write a Flatten's echoes and arpeggios in (a Combine keeps its effects live, but for a track it bakes: its regions differ in what automation cannot carry) |

⚠ `seq8_param_auto.h` is the one **header** in this family: the instance struct embeds the
automation pool, so the types must be visible before it while the functions need the instance
type. It is included up with the constants, the `.c` down with the cold-path includes.

⚠ **`pfx_*` symbols live in BOTH places** — the pfx runtime (`pfx_send`/`emit`/`note_on`/`off`) and
the event queue (`pfx_q_insert`/`fire`, swing) stay in the core. Likewise **TRACK ARP (`tarp_*`)
stays in the core** while SEQ ARP moved out; they are interleaved.

**What remains IN `seq8.c`:** lifecycle (`create`/`destroy_instance`), `on_midi` +
`drum_pad_event`, `get_param` + `seq8_remote_snapshot`, undo/redo, the pfx runtime + event queue,
TRACK ARP + drum-repeat + live-note dispatch, live-merge (`merge_place`/`finalize`), the
playback-geometry cluster, clip primitives, constants/structs, and `g_api`.

**Include order and position matter** (declaration visibility). Gate for structural edits: the
preprocessed TU must be byte-identical before and after —

```sh
clang -E -P -std=c11 -Idsp -Itests/harness tests/test_smoke.c
```

Each `#include` site carries a **LOAD-BEARING SPACING** comment: the blank-line layout there is
part of the byte-identity gate. **Do not tidy it.** `seq8_render.c` must remain the LAST include
before `g_api` (which references `render_block`), and any further `set_param` split must stay
inside the convert→render include window.

## `dsp/setparam/` — 13 file-scope handlers

`set_param()`'s branch runs live in 13 files under `dsp/setparam/`: 4 `sp_globals_*` and 9
`sp_track_*`, each a `static int sp_<domain>(sp_ctx_t *cx)` included at file scope just before
`set_param` and dispatched with `if (sp_<domain>(&cx)) return;`. The conversion is **complete** —
none is a raw mid-function segment any more.

`set_param`'s body is now: null-guard → build `cx` → 4 globals dispatches → the `tN_` block (guard,
assign `tidx`/`tr`/`sub` onto `cx`, 9 `tN_` dispatches).

**Rules a maintainer MUST know:**

- **Never compile, lint, or format any setparam file standalone** — they are part of the `seq8.c`
  single TU, not translation units.
- **Handler contract:** return 1 = key consumed (the dispatcher returns), 0 = fall through. Build
  the ctx with **designated initializers only**.
- ⚠ **Guarded-block + downstream catch-all → CONSUME the whole block.** When a group is a
  self-guarded block (e.g. `sp_track_drum`'s `if (sub[0]=='l' && digit)`) **and** a later handler
  has a catch-all (`sp_track_misc`'s unconditional `pfx_set`), the handler must `return 1` on
  guard-match even for an unknown sub-op — `return 0` only when the guard itself fails. Otherwise
  an unknown `tN_lL_*` key falls through and the catch-all mis-handles it.
  ⚠⚠ **CORRECTION (2026-09-02): this file used to end that rule with "`sp_track_config` (and
  the since-deleted `sp_track_ccauto`) return 0 on no-match precisely because they have no
  catch-all downstream." That is FALSE, and it is the kind of false that reads as reassurance.**
  It is dispatched
  *before* `sp_track_misc` (`seq8_set_param.c` ~1195 vs ~1246), so the catch-all IS downstream of
  them. What falling through actually costs, measured: `pfx_set` is inert for a sub-op that
  matches no play-effects parameter (so the damage needs a NAME COLLISION), but the tail's other
  half is unconditional — it bumps the remote-UI revision, announcing a content change that never
  happened. Latent today and it dies with the lane system in Front 3's P8 — but **a new prefixed
  handler must consume its whole prefix**: `sp_track_paramauto` returns 1 for any `pa_` sub-op,
  known or not.
  ⭑ Pinning this needs care. `test_param_auto.c`'s first attempt asserted the pfx params were
  unchanged and **passed against a handler mutated to fall through**, because no `pa_` name
  collides; it now asserts on the rev bump, and `tools/mutate.sh` catches it.
- **Where a new key goes:** new global keys → the matching `sp_globals_*` file (they sit before the
  `tN_` guard); new `tN_` keys → the matching `sp_track_*` file, and **always before**
  `sp_track_misc.c`'s `pfx_set` catch-all tail, which returns unconditionally and would silently
  swallow anything placed after it.
  ⚠ The root gotcha still applies — the host silently drops NEW
  *global* `set_param` keys, so prefer `tN_`-prefixed ones.
- **Asymmetric braces:** `sp_track_config.c` OPENS the `tN_` block and declares `tidx`/`sub`/`tr`;
  `sp_track_misc.c` CLOSES both the block and `set_param` (the final two braces live in-segment).
  Every other file is brace-balanced.
- **Comment hazard:** never let `*` followed by `/` appear inside a header comment (a wrapped
  `tarp_*/track...` key list once terminated the comment and leaked raw text into the TU).
- **Crash symbolication offset:** because of the `#line 1` directives, diagnostics and DWARF report
  **body-relative** lines. True physical line = reported line + the physical line number of that
  file's `#line 1`. Applies to the addr2line / shim-crash workflow
  ([[schwung-shim-crash-symbolize]]).
- Gate per structural edit: TU byte-identity (above) **plus** `tests/run.sh` green. Comment-only
  edits still must pass — comments affect `-E -P` line layout.

Design history: `schwung-davebox/docs/superpowers/plans/_archive/2026-07-06-refactor-phase4-setparam.md`.
⚠ **`docs/superpowers/` does not exist in this tree** — it was gitignored, so the subtree merge did
not carry it. Every plan/spec referenced from davebox docs lives only in the frozen Legacy repo,
and the file above sits under `plans/_archive/`, not `plans/`.
API reference: `docs/reference/DAVEBOX_API.md`.

## Build

```sh
./scripts/build_sound.sh                          # SA: Docker cross-compile (aarch64)
nm -D dist/davebox-sound/dsp.so | grep GLIBC      # must be ≤ 2.35
```

GLIBC ≤ 2.35 required. No complex static initializers.

## Logging

**Use `seq8_ilog(inst, msg)`** — writes via `inst->log_fp`.

**Never `fprintf(stderr, ...)`** — that goes to MoveOriginal's uncaptured stderr and will not
appear in the log. ⚠ **Never log from the audio thread at all** — per-event `fopen`/`fflush`/
`fclose` on the RT SPI thread violates the RT-logging ban
([[schwung-davebox-rt-logging-footgun]]). If you need RT diagnostics, use a preallocated in-memory
ring drained off-thread.

**The log lives in THIS build's own tree.** `SEQ8_LOG_PATH` is `SEQ8_DBX_DIR "/" SEQ8_STATE_PREFIX
".log"`, so an SA build writes **`/data/UserData/daveboxSA/seq8sa.log`** — beside the host's own
unified log at `/data/UserData/daveboxSA/debug.log`.

```sh
ssh ableton@move.local "tail -f /data/UserData/daveboxSA/seq8sa.log"   # SA (prefix seq8sa)
```

⚠ It used to be written into the STOCK install, and was the last dAVEBOx file left in a tree we do
not own; an older note here told you to tail it there. `tests/test_dsp_owns_its_tree.sh` now pins
that no DSP state or log destination names the stock install, with an allow-list of exactly the
MIDI-export staging paths. Same family as the metronome bug fixed on 2026-08-14, where a hardcoded
Legacy module path made the click silently never load.
See [[schwung-two-install-trees-same-filenames]].

## Drum clip allocation

`drum_clip_t *drum_clips[CLIP_SLOTS]` — pointers, NULL while a track is melodic. **Nothing on the
SPI thread allocates one.** `drum_clips_alloc(inst, tr)` callocs only off it (create, state load).
Every set_param / render path takes a ready one from the ring the feeder keeps full (`dc_ring_take`,
via `drum_clips_take` for every live clip of a track or `drum_clip_ensure` for one slot) and, when
the ring is empty, does not take the write (a conversion waits for it instead: `conv_ready`,
`seq8_convert.c`). `tests/test_convert_takes_no_memory.sh` pins it. Drum clips are cleared and kept
(`drum_clips_reset`), freed only by `drum_clips_free(tr)` in `destroy_instance`. Lanes inside a clip
are lazy: unowned lanes read the shared empty lane until a write takes one from the lane pool
(`dl_w_pool` on the audio thread, never calloc).

The first `tN_lL_*` lane write on a melodic track still flips it to drum (a stale lane write from an
editor still showing the old kind); never on Audio, a Slicer or the Conductor, nor while the
transport runs.

Every `pad_mode == PAD_MODE_DRUM` check in `render_block` must **also** guard
`&& tr->drum_clips[tr->active_clip]`, to cover the window between pad_mode being set and the clips
being allocated.

## MIDI routing

- `midi_send_internal` → the Schwung chain. Safe from the render path.
- `midi_send_external` → USB-A. ⚠ **Never call from the render/tick path — deadlock.**

Slot-addressed dispatch: `midi_send_internal_slot` targets a chain slot directly (SHM midi-dsp
frame byte 3 = slot tag, 0 = legacy channel match).

## State format

**v=37** (`SEQ8_STATE_V` in `seq8.c`, outside the `SEQ8_STATE_PREFIX` guard); v=36 also loads,
because the public 1.1.3 writes it. A NEWER `v` is refused and never deleted (`state_version_mismatch`
= 2, the UI says PROJECT TOO NEW). `0 < v < 36` → a user confirm dialog ("Incompatible State") before
erase (flag 1); "No" exits the module with the file preserved. The Clear Session sentinel (`{"v":0}`) is silently wiped, no dialog.
**Backward compatibility is a concern** — prefer migrating old fields in `seq8_load_state` over
bumping.

Note format: `tick:pitch:vel:gate;`

Per-parameter automation: the sparse **`"pa"`** array (`{t,c,k,f,r,ll,lo,rs,p}` per entry, points
as `tick:val;`), written by `pa_serialize` and read by `pa_parse` in `seq8_param_auto.c`. Absent
when a project has no automation — which is what makes it need no version bump.

Per-clip / per-drum-lane loop window: `t%dc%d_ls` (melodic), `t%dc%dl%d_ls` (drum) — sparse, omitted
when `loop_start == 0`. Playback wraps inside `[loop_start, loop_start+length)`; pattern data
outside the window is preserved.

Key prefixes:
- SEQ ARP — `_arst` / `_arrt` / `_aroc` / `_argt` / `_arsm` / `_artg`
- TRACK ARP — `t%d_taon` / `tast` / `tart` / `taoc` / `tagt` / `tasm` / `talc` / `tasv%d`
- VelIn — `t%d_tvo` (sparse, missing = 0 = Live)
- Note Repeat gate — `t%dl%drg` (sparse, default 255); vel scale `t%dl%dvs%d`; nudge `t%dl%dnd%d`
- Drum lane mute/solo — `t%ddlm` / `t%ddls`
- Drum lane note (the track's, every clip) — `t%dl%dmn` (sparse, default 36+lane); the per-clip
  `t%dc%dl%d_mn` / `_g` note still carry the same value for the previous release, and a file
  without `t%dl%dmn` takes the active clip's
- Groove — `_gk` kind (0 Off, 1 Swing 1/16, 2 Swing 1/8; written when not 1), `_ga` amount 0–100,
  `_gt` Timing (written when not 100), `_gq` / `_gr` / `_gv` Quantize / Random / Velocity; all
  sparse. `_swa` (0–100) / `_swr` (0 = 1/16, 1 = 1/8) are the two swings under their old keys:
  still written beside the new ones, and read when a file has no `_gk` / `_ga`
- Groove table — `_gtab` `"base n o0 v0 o1 v1 …"` (slot length in ticks, slot count, then per slot an
  offset in 1/16 ticks and a velocity, 0 = none) and `_gn` its name; written whenever a table is
  loaded, also while a swing is selected. `_gk` 3 selects it; a missing or damaged table loads as Off
- Per-track groove amounts — `t%d_goa` / `_got` / `_gov` / `_gor` (Amount / Timing / Velocity /
  Random, 0–100), each written only when the track has its own; absent = follows the global one.
  `t%d_gon` 0 (the switch these replaced) is read as amount 0

`state_load` calls `drum_track_init` + `drum_repeat_init_defaults` before applying saved values.

⭑ Paths come from the co-located storage model — `Sets/<uuid>/<state dir>/<prefix>-state.json` via
`seq8_set_state_path()`. ⚠⚠ **There is NO no-set case any more.** The fallback path that used to
answer it was the sink two whole sessions drained into, so it is gone: `create_instance` starts with
no identity and no path, `state_load ""` is refused, and a dirty save with no identity is PARKED
under `$DBX_DIR/quarantine/` rather than aimed at a default. Never reintroduce a default
destination. ⚠ The state dir is
`dAVEBOx` OR `dAVEBOx~<n>` (whichever lists after Move's song folder — `dbx_state_subdir.h`); never
spell the name, and every save passes `create = 1` so a first save runs the chooser.
[[schwung-state-colocation-model]]

## Step-write invariant

Any code writing `cl->step_notes[]` / `cl->step_note_count[]` / `cl->steps[]` from an absolute clip
tick **must** compute `sidx` via `note_step(abs_tick, cl->length, tps)` — **not** `abs_tick / tps`.
The `_steps` `get_param` reader and `clip_build_steps_from_notes` both **round**
(`(tick + tps/2) / tps`), so a truncating writer causes LED-vs-hold step divergence for sub-step
(InQ Off) notes. `note_tick_offset[sidx][i]` is signed `int16_t` and may be negative when a note
rounds up into the next step.

Paths indexing by `drum_current_step[lane]` (`drum_record_note_on`, `drum_repeat_tick`,
`drum_repeat2_tick`) do **not** need `note_step()` — they are already at a step index.

## Deferred save

Handlers set `inst->state_dirty = 1` — **no file I/O on the audio thread.**

JS `pollDSP()` pulls the blob in **chunks** every `POLL_INTERVAL` ticks — `state_chunk_0@<uuid>`,
`state_chunk_1`, … — and writes the assembled string with `host_write_file`. Later chunks are served
from one snapshot in `inst->state_buf` (**4 MB**, `SEQ8_STATE_MAX`), so an edit landing mid-fetch cannot
splice two versions of a project together. JS compares the total against `state_snap_len` and
writes **nothing** on a mismatch. ⚠ JS's chunk loop is bounded (`STATE_CHUNK_BOUND` = 128 × 32 KB in
`ui_dsp_bridge.mjs`) — raise it with `state_buf`, or a project the DSP serves whole arrives short
and is never written.

⭐ **The snapshot is made OFF the SPI thread** (`seq8_state.c`, "The save worker"). Serializing in
`get_param` cost 4 ms at 122 KB against a 2.9 ms frame. Chunk 0 now only asks, and answers
`~pending` (`SEQ8_STATE_PENDING`) until the lane feeder thread has the blob; JS asks again next
poll, and a save forced by the Stop or Record-off edge stays forced until it lands. No second
buffer and no new thread: `save_phase` says who owns `state_buf`.

The worker reads memory the SPI thread is changing, so:

- **Memory.** Nothing it reaches is freed while the instance lives (drum clips and lanes are
  monotonic, the rest is inline), and `destroy_instance` stops the thread FIRST. Every count and
  index that bounds a loop is read once and clamped (`clip_saved_note_count`, `dl_saved`, the `pa_`,
  `at`, song, groove and audio-name readers). ⚠ It must **never take `pa_lock`**: the SPI thread
  spins on that lock, so a preempted worker holding it would stall the frame.
- **Tears.** A result is accepted only if `save_gen` did not move (every `set_param`, `on_midi` and
  slot hand-off, odd while running; a render that sets `state_dirty` while a save is in flight), the
  automation seqlock did not move, no render block spanned the moment between the passes, and **two
  full passes hashed identically**. The two passes are what catch a render-thread write nothing
  announces. What they cannot catch is a field that changes AND changes back inside one attempt.
- **Starvation.** After `SAVE_MAX_ATTEMPTS` the worker gives up and the next chunk 0 serializes
  inline, as it always did: a late frame, never a lost save. Instances with no worker (offline
  copies, and the test harness unless it asks for one) always serialize inline.
- **Wrong project.** `save_epoch` moves with `state_path` / `state_load`, and a blob from another
  epoch is dropped. `state_chunk_0@<uuid>` is refused unless that is the project the instance holds.
- **Dirty.** Asking for a snapshot parks `state_dirty` at 2 (`SAVE_DIRTY_PARKED`): still dirty,
  no edit since. Every site that marks an edit writes 1, so the last chunk clears the flag only if
  it is still 2, and an edit made during a save stays dirty for the next one. A param that edits
  nothing does not. `get_param state_dirty` reads 0 or 1. ⚠ So test it as zero / non-zero.

**Too big to save.** A serialization that does not fit `state_buf` is refused (a prefix would load
as a smaller project): chunk 0 returns empty, `state_dirty` stays set, and **`save_refused`** reads
1 — a condition, cleared by the next chunk-0 serialization that fits (or a load), never by reading
it. The refusal logs once, on the 0→1 edge. JS reads the flag in the poll's bulk read one poll after
an empty attempt, shows PROJECT TOO BIG, and backs off: no new attempt (so no new
serialize) until there has been input since or the stop edge forces one. The deliberate refusals
(`awaiting_select`, version mismatch) never set it. The synchronous `save` path
(`seq8_save_state`: Quit, Suspend, snapshot) writes straight to a file but keeps the same limits
(4 MiB, and the load index's keys): over either it removes its temp file, so the project file keeps
its last good save, and sets `save_refused` (and `save_over_keys`) as the deferred save does.

A `host_write_file` that returns false is kept (`S.pendingStateWrite`) and retried once a second,
at most five times, with one SAVE FAILED card per episode — the DSP has already marked the state
clean by then, so nothing else would retry it.

⚠⚠ **Why chunked, and the trap it closes.** A single `get_param` crosses the shadow parameter
transport, whose value buffer is `SHADOW_PARAM_VALUE_LEN` = **65536** — *not* the size of
`state_buf`. The old single-shot fetch clamped to the caller's buffer with no log and no error,
so a project between 64 KB and 128 KB arrived cut **mid-note** and JS wrote that to disk; readers
`strstr`-parse, so it reloaded as a silently smaller project. Measured 2026-09-02: a
90,818-byte project came back as exactly 65,535 bytes. ⭑ And the ceiling was already close —
notes alone across every clip is ~62.5 KB. `state_full` survives for other callers and now
**refuses rather than truncating**.

⚠ The number to remember is the **transport's**, not the buffer's. `state_buf` has never been the
binding limit, and reading its size as the budget is how this stayed invisible.

The suspend path (`set_param("save")`) calls `seq8_save_state` synchronously on the SPI thread, as
it always has — the host may kill JS before an async write completes. It writes through its own
stream and never touches `state_buf`, so it cannot race the worker.

**A handler that changes saved state must set `state_dirty`**, or its edit reaches disk only on
suspend, quit or a project switch. Not audited across every handler: bpm / key / scale do; the pfx
bank knobs, clip length, clock shift, nudge and transpose did not until 2026-10-04
(`tests/test_edits_mark_dirty.c`).
