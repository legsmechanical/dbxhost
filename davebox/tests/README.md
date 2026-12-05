# davebox local DSP tests

Native (macOS, no Docker) harness for exercising the davebox DSP off-device.
Design: `docs/superpowers/specs/2026-06-20-local-dsp-harness-design.md`.

## Run

    tests/run.sh        # compiles + runs every tests/test_*.c, prints PASS/FAIL

Override the compiler with `CC=...`. Build/run artifacts go to `/tmp/davebox-tests/`.

The suite runs in parallel: C units, JS units and the `test_*.sh` invariants share
one pool (`tests/harness/pool.sh`), one worker per core, each unit logging to its
own file; results print afterwards in glob order. `DBX_TEST_JOBS=N` sets the width
(`DBX_TEST_JOBS=1` is serial). C binaries are reused from a compile cache keyed on
each unit's preprocessed source, so a run that changes nothing under `dsp/` or
`tests/*.c` only runs them; `DBX_TEST_NO_CCACHE=1` compiles everything. C units
that wait on a real thread (their source calls `usleep`/`nanosleep`/
`pthread_create`) are built in the pool but run alone afterwards — see the
comment in `tests/run.sh`.

## How it works

- `tests/harness/harness.h` `#include`s the single `dsp/seq8.c` translation unit,
  so each test has white-box access to the instance struct and static functions.
- `tests/harness/stub_host.c` provides a `host_api_v1_t` and captures all emitted
  MIDI (internal / external / inject) in call order, plus the `seq8_ilog` output.
- `tests/harness/compat.c` supplies a macOS `fmemopen` shim (glibc-only on device).

## Add a scenario

Create `tests/test_<name>.c`:

    #include "harness.h"
    int main(void) {
        hx_t *h = hx_create(NULL);
        HX_ASSERT(h, "create failed");
        /* hx_set_param / hx_send_midi / hx_render / hx_get_param ... */
        /* assert with HX_ASSERT and hx_seen_note_on / hx_count_midi /
           hx_stub_event(); inspect internals by casting h->inst. */
        hx_destroy(h);
        printf("PASS: <name>\n");
        return 0;
    }

`tests/run.sh` picks it up automatically.

## Phase 0 characterization suite (refactor safety net)

Added 2026-07-04 ahead of the modularity refactor (see
`docs/superpowers/plans/2026-07-04-refactor-roadmap.md`). These tests pin
CURRENT behavior — they gate the refactor phases and must stay green through
every structural move:

- `test_state_roundtrip.c` — populated v36 state serialize→load→re-serialize
  byte-identical (gates the `seq8_state.c` split). Loads go into a FRESH
  instance: the on-device `state_load` handler resets state before
  `seq8_load_state`; an in-place reload double-appends note lanes by design.
- `test_state_migration.c` + `tests/fixtures/` — v36-minimal defaults (with an
  explicit fixture-read guard) the old-format gate (`state_version_mismatch` 1,
  nothing applied) and the newer-format refusal (flag 2, file kept).
- `test_setparam_domains.c` — one key per set_param domain, pinned via
  serialized-state substrings (gates the Phase 4 `set_param` split). Note its
  scope limit: it does NOT verify each handler sets `state_dirty` itself.
- `test_engine_goldens.c` + `tests/goldens/*.txt` — ordered MIDI captures for
  7 deterministic scenarios (gates the Phase 3 engine split), incl. `looper`
  (global MIDI looper capture + replay, gates the Phase 3 `seq8_looper.c`
  split). **Golden
  workflow:** regenerate ONLY when a behavior change is intended and approved:
  `UPDATE_GOLDENS=1 tests/run.sh`, then diff the goldens in the commit. Never
  hand-edit (exact compare incl. newlines). Line format:
  `kind cable|CIN status d1 d2`.
- `test_bake_convert.c` — white-box characterization of the two destructive
  clip rewrites: `bake_scene` loop-unroll + pfx velocity fold (gates the
  Phase 2 `seq8_bake.c` split) and the melodic<->drum `convert` round-trip
  (gates the Phase 2 `seq8_convert.c` split).
- `test_padmap_contract.c` — the `tN_padmap` piggyback contract
  (active_track + dsp_inbound_enabled + 35-token payload incl. trailing
  pad_dispatch_muted / delete_held / corun_left_silent, each pinned at both
  polarities). Phase 6's `ui_dsp_bridge.mjs` must preserve this exactly.
- `test_rui_budget.c` — remote-UI snapshot well-formedness + size canary
  (~4x baseline; bump deliberately on legitimate growth) + density floor.
  The pathological >64 KB overflow (audit remote-ui-3) is parked; extend this
  test when that fix lands.

**Characterization discipline:** these tests pass immediately by definition —
when adding one, prove it can fail (corrupt a value/golden, watch it fail,
revert) before committing.

## Song mode refactor safety net (2026-12-04)

Made on the Song mode code before its refactor; the refactor keeps every one
of these byte for byte. Each was proved to catch a change before it was
committed. Regenerate only for an intended behavior change, with
`UPDATE_GOLDENS=1`, and read the diff (`git diff tests/goldens/song`).

- `test_song_goldens.c` → `tests/goldens/song/<song>.{save,midi,audio}` — 13
  songs built through the keys the UI sends. Each pins its save bytes (the
  scratch root shown as `@ROOT@`), a load → save byte round trip, and what it
  plays from step 0 (every MIDI event, slot parameter write and song-lane value
  with its master tick; a hash of every slot's audio), built and reloaded.
- `test_song_readback_golden.c` → `readback.txt` — every song key the UI sends,
  each edit with its Undo and Redo, the refusals and the transport; after each
  step every song read-back (`song_digest` counters as how far they moved).
  The engine→UI contract.
- `fuzz_golden.h` → `tests/goldens/song/fuzz/<unit>.txt` — the Combine, Slicer
  and Audio fuzzers' plays hashed seed by seed. The fuzzers compare a song with
  itself after an edit; this catches a change to how every song plays (proved:
  the song starting a step late, the fuzzer said PASS, the golden failed).
- `js/test_song_ui_trace.mjs` → `ui_trace.txt` — a fixed gesture script through
  the real ui.js against a scripted engine: every write, LED change and drawn
  screen, tick by tick, on a fake clock.
- Floats (audio, echoes timed in samples) differ across platforms: the `.audio`
  and fuzz goldens name the platform they were made on, and elsewhere their
  check prints a `skip —` line (counted in the suite's skip report).

**Reading the song in a test:** through the read-back helpers in
`song_test_util.h` (`song_regions`, `song_entries`, `song_dg`, `song_rb_pos`,
`song_rb_ms`), never `inst->song` fields; wait for background work with
`song_jobs_wait` / `song_jobs_busy`, the ONE definition of "the song's jobs are
done". A read no read-back carries (undo internals, combined-edge fields, a
white-box poke) stays, marked `/* internal: why */` — the labeled set the
refactor may have to update. **Build a song only with the keys the UI sends**,
through the `sv_*` builders there (`sv_link`, `sv_link_len`, `sv_split`,
`sv_unique`, `sv_paste`, `sv_combine`, `sv_clr`, …): the engine answers nothing
else, so a song no gesture can make is not a song a test may pin.

**Quick check of a refactor step:** `tests/run-song-fast.sh` (≈40 s): every unit
named `*song*` (C and JS) with the fuzzers on a tenth of their seeds
(`DBX_FUZZ_FAST=1`). It is `DBX_TEST_FILTER=<regex>` on `tests/run.sh`; what a
filter leaves out is listed under "skipped". The full suite still runs at each
phase end and in the commit hook.

**The benchmark** (`tests/bench/run.sh`, reports, never fails): ns per render
block for a dense project played as clips, a linked song and a unique song, and
DSP reads per UI tick in each song state (`js/test_song_bench_reads.mjs`, also a
suite unit). Run it on a quiet machine; the numbers before the refactor are in
the refactor plan.

## JS pure-helper tests (`tests/js/`)

Node-based unit pins for the pure helpers in `ui/ui_constants.mjs`
(`test_constants.mjs`) and the pure(-read) helpers extracted to
`ui/ui_pure.mjs` in Phase 1 (`test_pure.mjs`: drum pad/velzone,
clip-content, bank-cycle, and scale-nudge helpers — pins hand-derived from
the pre-move ui.js source, S read-surface set on the real imported `S`).
`tests/js/run.sh` bundles each
`test_*.mjs` via `tests/js/build.mjs` (esbuild JS API; a resolve plugin maps
the on-device `/data/UserData/schwung/shared/constants.mjs` import to
`tests/js/stubs/shared_constants.mjs`) and runs it under node. `tests/run.sh`
runs this automatically when node is present (`JS: PASS/FAIL/SKIPPED` lines;
folded into the exit code). This checks pure-function behavior only — QuickJS
compatibility is covered by esbuild + on-device verification, not here.

## davebox gotchas for test authors

- **Emitting MIDI:** `on_midi` ignores external MIDI (`source != 0`). To make the
  DSP emit, arm a track with a `t0_padmap` set_param (sets `pad_note_map`,
  `active_track=0`, `dsp_inbound_enabled=1`), then send an INTERNAL pad note
  (note 68-99). Track 0 defaults to ROUTE_MOVE, so it emits via
  `midi_inject_to_move` (captured as `HX_MIDI_INJECT`). See `test_smoke.c`.
- **State restore:** `state_load`'s value is a UUID (a file path), not a JSON
  blob. To round-trip state off-device, write the `state_full` output to a temp
  file, set `inst->state_path` (white-box), and call `seq8_load_state(inst)`.
- **State serialize:** `state_full` returns "" unless `state_dirty` is set; an
  idempotent `bpm` set_param re-marks it dirty.
