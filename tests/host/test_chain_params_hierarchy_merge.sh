#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."

# See the header comment in test_chain_params_hierarchy_merge.c.

work="$(mktemp -d "${TMPDIR:-/tmp}/schwung-cp-merge.XXXXXX")"
trap 'rm -rf "$work"' EXIT

# chain_internal.h includes <malloc.h>, which is glibc-only (same shim as
# test_chain_params_max_param.sh).
mkdir -p "$work/shim"
cat > "$work/shim/malloc.h" <<'EOT'
#include <stdlib.h>
EOT

bin="build/tests/test_chain_params_hierarchy_merge"
mkdir -p "$(dirname "$bin")"

cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
  -I"$work/shim" -Isrc -Isrc/modules/chain/dsp -Isrc/host \
  tests/host/test_chain_params_hierarchy_merge.c src/modules/chain/dsp/chain_params.c \
  src/modules/chain/dsp/chain_json.c -o "$bin"

"$bin"

