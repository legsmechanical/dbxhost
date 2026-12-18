#!/usr/bin/env bash
# Every loader that dlopen()s a module from a FULL PATH it was handed checks the
# path first (src/host/module_path_guard.h), and checks it BEFORE it unloads
# what is already there.
#
# These loaders take their value from the param mailbox and lane, which the web
# manager also writes on a browser's behalf. Without the check, a write of
# "master_fx:fx1:module" = "<any .so on the disk>" ran that library inside the
# audio process. The check itself is unit-tested by test_module_path_guard.c;
# this pins that each loader still calls it, ahead of both its dlopen() and its
# unload (a refusal after the unload would still silence the slot).
set -u
cd "$(dirname "$0")/../.." || exit 2
fail=0

# body <file> <function-name>: the lines of a top-level C function definition.
body() {
    awk -v fn="$2" '
        !inside && $0 ~ "^(static )?(int|void) " fn "\\(.*\\) *\\{" { inside = 1 }
        inside { print; if ($0 ~ /^}/) exit }
    ' "$1"
}

# first <pattern> <text>: 1-based line of the first match, or 0.
first() { printf '%s\n' "$2" | grep -n -m1 -E "$1" | cut -d: -f1 || true; }
# last_before <pattern> <text> <line>: the last match above <line>, or 0. The
# unload that matters is the one that clears the slot for the new load — an
# earlier one is the empty-value "unload" request, which is not a load.
last_before() { printf '%s\n' "$2" | head -n "$(( $3 - 1 ))" | grep -n -E "$1" | tail -n1 | cut -d: -f1 || true; }

check() {  # check <file> <function> <unload-call>
    local file=$1 fn=$2 unload=$3 b g d u
    b=$(body "$file" "$fn")
    if [ -z "$b" ]; then
        echo "FAIL: $fn not found in $file"; fail=1; return
    fi
    g=$(first 'module_path_allowed\(' "$b"); g=${g:-0}
    d=$(first 'dlopen\(' "$b"); d=${d:-0}
    u=0; [ "$d" -gt 0 ] && u=$(last_before "$unload\\(" "$b" "$d"); u=${u:-0}
    if [ "$g" -eq 0 ]; then
        echo "FAIL: $fn never calls module_path_allowed()"; fail=1; return
    fi
    if [ "$d" -eq 0 ] || [ "$g" -gt "$d" ]; then
        echo "FAIL: $fn: module_path_allowed() is not ahead of dlopen()"; fail=1
    fi
    if [ "$u" -ne 0 ] && [ "$g" -gt "$u" ]; then
        echo "FAIL: $fn: module_path_allowed() comes after the unload ($unload)"; fail=1
    fi
}

M=src/host/shadow_chain_mgmt.c
check "$M" shadow_master_fx_slot_load_with_config shadow_master_fx_slot_unload
check "$M" shadow_send_fx_slot_load               shadow_send_fx_slot_unload
check "$M" shadow_move_fx_slot_load               shadow_move_fx_slot_unload
# the overtake loader tears the previous module down inline, starting here
check src/schwung_shim.c shadow_overtake_dsp_load shadow_overtake_rui_reset

# Nothing else in the FX-bus file dlopen()s an outside value: the only other
# dlopen there opens the host's own compiled-in chain path.
n=$(grep -cE '= *dlopen\(' "$M")
if [ "$n" -ne 4 ]; then
    echo "FAIL: $M has $n dlopen() calls, expected 4 (3 guarded loaders + the chain DSP)."
    echo "      A new loader of a handed-in path must call module_path_allowed() and be added above."
    fail=1
fi

[ "$fail" -eq 0 ] && echo "PASS: path-taking module loaders check the path before unload and dlopen"
exit "$fail"
