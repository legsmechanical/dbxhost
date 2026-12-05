#!/usr/bin/env bash
# tests/run-song-fast.sh — the quick check of a Song mode refactor step: every
# song unit (C and JS), the song goldens, and the song fuzzers on a tenth of
# their seeds. Under a minute or two, not the whole suite's ~20. The full
# suite (tests/run.sh) still runs at each phase's end and in the commit hook.
# What it leaves out is listed under "skipped" at the end.
cd "$(dirname "$0")/.." || exit 2
DBX_TEST_FILTER="${DBX_TEST_FILTER:-song}" DBX_FUZZ_FAST=1 exec tests/run.sh "$@"
