#!/usr/bin/env bash
# tests/bench/run.sh — Song mode's cost, as numbers (reports, never fails).
# Run on a quiet machine; compare with the numbers recorded before the refactor.
set -u
cd "$(dirname "$0")/../.." || exit 2
OUT="/tmp/davebox-bench-$(printf %s "$PWD" | cksum | cut -d" " -f1)"; mkdir -p "$OUT"
BUNGEE_LIB=/tmp/davebox-tests/libbungee.a
[ -f "$BUNGEE_LIB" ] || { echo "run tests/run.sh once first (it builds $BUNGEE_LIB)" >&2; exit 2; }
case "$(uname)" in Darwin) CXXLIB="-lc++" ;; *) CXXLIB="-lstdc++ -lm" ;; esac
"${CC:-clang}" -std=c11 -O2 -D_GNU_SOURCE -Idsp -Itests/harness -Wno-unused-function \
    tests/bench/song_bench.c tests/harness/stub_host.c tests/harness/compat.c "$BUNGEE_LIB" $CXXLIB \
    -o "$OUT/song_bench" || exit 2
"$OUT/song_bench"
command -v node >/dev/null && bash tests/js/run-one.sh test_song_bench_reads | grep -E "^  (reads|keys)|^song"
