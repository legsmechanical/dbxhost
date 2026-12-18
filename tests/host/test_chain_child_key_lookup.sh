#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."

# See the header comment in test_chain_child_key_lookup.c.

work="$(mktemp -d "${TMPDIR:-/tmp}/schwung-chain-child-key.XXXXXX")"
trap 'rm -rf "$work"' EXIT

# chain_internal.h includes <malloc.h>, which is glibc-only (same shim as
# test_chain_params_max_param.sh).
mkdir -p "$work/shim"
cat > "$work/shim/malloc.h" <<'EOT'
#include <stdlib.h>
EOT

bin="build/tests/test_chain_child_key_lookup"
mkdir -p "$(dirname "$bin")"

cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
  -I"$work/shim" -Isrc -Isrc/modules/chain/dsp -Isrc/host \
  tests/host/test_chain_child_key_lookup.c src/modules/chain/dsp/chain_params.c \
  src/modules/chain/dsp/chain_json.c -o "$bin"

"$bin"

# The WIRING: the unit above runs the loader, but only a module load that calls
# it gives a slot templates. Every synth and audio-FX parse in chain_host.c goes
# through parse_position_params (a bare parse_chain_params there would load a
# module with no rack), and the MIDI FX load reads its templates beside its
# parse.
dsp=src/modules/chain/dsp
fail() { echo "FAIL: $*" >&2; exit 1; }
if command grep -q 'parse_chain_params(' "$dsp/chain_host.c"; then
  fail "chain_host.c parses a position's params without its rack templates (use parse_position_params)"
fi
n=$(command grep -c 'parse_position_params(synth_path, inst->synth_params, &inst->synth_param_count, &inst->synth_child_keys)' "$dsp/chain_host.c" || true)
[ "$n" -eq 2 ] || fail "both synth loads must read the rack templates (found $n)"
n=$(command grep -c 'parse_position_params(fx_dir, inst->fx_params\[slot\], &inst->fx_param_counts\[slot\], &inst->fx_child_keys\[slot\])' "$dsp/chain_host.c" || true)
[ "$n" -eq 2 ] || fail "both audio-FX loads must read the rack templates (found $n)"
command grep -q 'chain_child_keys_load(&inst->midi_fx_child_keys\[slot\], fx_dir);' "$dsp/chain_midi.c" \
  || fail "the MIDI FX load does not read its rack templates"
echo "PASS: every slot module load reads its rack templates"
