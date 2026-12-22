#!/usr/bin/env bash
# tests/host/test_native_driver.sh — davebox-native-host (src/native/), the
# program a native session runs instead of Move, run for real: the shim's own
# SPI hooks preloaded above it and a fake device below (native_driver_fake.c).
#
# What it pins:
#   - the shim can tell it is not Move (the exported symbol), and the process
#     goes by the name the launcher and relaunch look for;
#   - the outgoing page is empty at the start of EVERY frame. The shim adds to
#     it; anything left over is last frame's mix fed back into the next one;
#   - the display bytes are the shim's alone;
#   - power reports are answered, and a held button is answered again;
#   - SIGTERM ends it promptly, cleanly, and on silence;
#   - a busy device is waited for, but not forever, and a dead one does not
#     spin at real-time priority.
# Linux only: the preload stack is glibc's.
set -u
cd "$(dirname "$0")/../.." || exit 2
[ "$(uname -s)" = Linux ] || { echo "SKIP: $(basename "$0") (Linux-only: LD_PRELOAD)"; exit 0; }
fail=0; ok(){ echo "  ok   — $1"; }; bad(){ echo "  FAIL — $1"; fail=1; }
T="$(mktemp -d)"; pid=""
trap '[ -n "$pid" ] && kill -9 "$pid" 2>/dev/null; rm -rf "$T"' EXIT

CF="-O2 -std=gnu11 -Wall -Wextra -Werror -Isrc"
gcc $CF -rdynamic -o "$T/MoveOriginal" src/native/davebox_native_host.c -lpthread || { echo "FAIL: build"; exit 1; }
gcc $CF -shared -fPIC -DFAKE_DEVICE -o "$T/dev.so" tests/host/native_driver_fake.c -ldl || { echo "FAIL: build"; exit 1; }
gcc -O2 -std=gnu11 -Isrc -shared -fPIC -DFAKE_SHIM -o "$T/shim.so" tests/host/native_driver_fake.c src/lib/schwung_spi_lib.c -ldl || { echo "FAIL: build"; exit 1; }

export FAKE_LOG="$T/log" FAKE_PAGE="$T/page"
fresh() { : > "$FAKE_LOG"; dd if=/dev/zero of="$FAKE_PAGE" bs=4096 count=1 2>/dev/null; }
run() { env "$@" LD_PRELOAD="$T/shim.so:$T/dev.so" "$T/MoveOriginal" 2>"$T/err"; }
has() { grep -qx "$1" "$FAKE_LOG"; }

echo "a session:"
fresh
LD_PRELOAD="$T/shim.so:$T/dev.so" "$T/MoveOriginal" 2>"$T/err" & pid=$!
for _ in $(seq 1 150); do has ready && break; sleep 0.1; done
has ready && ok "transfers keep going" || { bad "never reached 1500 transfers"; cat "$FAKE_LOG" "$T/err"; }
has "symbol yes" && ok "the shim sees it is not Move" || bad "dbx_native_driver is not visible to the shim"
has "name MoveOriginal" && ok "the process is named MoveOriginal" || bad "wrong process name"
has "speed 20000000" && ok "the SPI speed is Move's" || bad "SPI speed not set"
has "first 768 0f ff" && ok "the first frame is the size Move sends, and ends the power-on lights" || bad "first frame: $(grep first "$FAKE_LOG")"
grep -q "left over" "$FAKE_LOG" && bad "$(grep "left over" "$FAKE_LOG")" || ok "every frame starts with an empty outgoing page"
has "display page was touched" && bad "the display bytes were changed" || ok "the display bytes are left to the shim"
grep -q "unexpected" "$FAKE_LOG" && bad "$(grep unexpected "$FAKE_LOG")" || ok "no other device calls"

has "ack 50" && ok "a battery report is answered in the next frame" || bad "battery report not answered"
has "ack 100" && ok "so is a press" || bad "press not answered"
held=$(awk '$1=="ack" && $2>100 && $2<900' "$FAKE_LOG" | wc -l)
[ "$held" -ge 1 ] && [ "$held" -le 8 ] && ok "a held button is answered again ($held times)" || bad "held button answered $held times"
has "ack 900" && ok "and its release" || bad "release not answered"
after=$(awk '$1=="ack" && $2>900' "$FAKE_LOG" | wc -l)
[ "$after" = 0 ] && ok "then nothing more" || bad "$after answers after the release"

t0=$(date +%s%N); kill -TERM "$pid"; wait "$pid"; rc=$?; pid=""
ms=$(( ($(date +%s%N) - t0) / 1000000 ))
[ "$rc" = 0 ] && ok "SIGTERM is a clean exit" || bad "SIGTERM: rc=$rc $(cat "$T/err")"
[ "$ms" -lt 900 ] && ok "and a prompt one" || bad "took $ms ms"
[ "$(head -c 2048 "$FAKE_PAGE" | tr -d '\0' | wc -c)" = 0 ] && ok "the last thing sent is silence" || bad "the page still held a mix at the end"

echo "a busy device:"
fresh; ( sleep 1.5; pkill -TERM -x MoveOriginal ) & run FAKE_BUSY=5; rc=$?; wait
[ "$rc" = 0 ] && has "open busy=5" && ok "waited for" || bad "rc=$rc $(cat "$FAKE_LOG" "$T/err")"
fresh; t0=$(date +%s); run FAKE_BUSY=1000; rc=$?; s=$(( $(date +%s) - t0 ))
[ "$rc" = 1 ] && [ "$s" -le 5 ] && ok "but not forever" || bad "rc=$rc after $s s"

# A normal account may lock 8 MB: the program fits, its audio thread's stack
# does not. Root is exempt from the limit, so it gives that right up first.
echo "a small memory-lock limit:"
drop=""; [ "$(id -u)" = 0 ] && drop="setpriv --bounding-set -ipc_lock"
fresh; $drop bash -c 'ulimit -l 8192; LD_PRELOAD="$1/shim.so:$1/dev.so" exec "$1/MoveOriginal"' _ "$T" 2>"$T/err" & pid=$!
for _ in $(seq 1 100); do has ready && break; kill -0 "$pid" 2>/dev/null || break; sleep 0.1; done
has ready && ok "it still runs" || bad "it did not start: $(cat "$T/err")"
grep -q "memory is not locked" "$T/err" && ok "and says its memory is not locked" || bad "the limit was not met: $(cat "$T/err")"
kill -TERM "$pid" 2>/dev/null; wait "$pid"; rc=$?; pid=""
[ "$rc" = 0 ] && ok "and stops cleanly" || bad "rc=$rc"

echo "a device that fails every transfer:"
fresh; t0=$(date +%s%N); run FAKE_DEAD=1; rc=$?; ms=$(( ($(date +%s%N) - t0) / 1000000 ))
[ "$rc" = 1 ] && [ "$ms" -ge 900 ] && [ "$ms" -le 10000 ] && ok "is given up on, slowly ($ms ms)" || bad "rc=$rc after $ms ms"

[ $fail = 0 ] && echo "PASS: $(basename "$0")" || echo "FAIL: $(basename "$0")"
exit $fail
