#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."

# capabilities.touch_observe, the chain half, run for real: a
# MOVE_MIDI_SOURCE_TOUCH message reaches the opted-in synth unchanged with its
# source intact, and nothing else in the slot. DIRECT keeps its meaning at its
# new value. See test_chain_touch_observe.c.

work="$(mktemp -d "${TMPDIR:-/tmp}/schwung-touch-observe.XXXXXX")"
trap 'rm -rf "$work"' EXIT
# chain_internal.h includes <malloc.h>, which is glibc-only.
printf '#include <stdlib.h>\n' > "$work/malloc.h"

dl_flag=""
if ! cc -std=gnu11 -x c -o /dev/null - <<'C' >/dev/null 2>&1
#include <dlfcn.h>
int main(void) { return dlopen("", 0) != 0; }
C
then
  dl_flag="-ldl"
fi

bin="build/tests/test_chain_touch_observe"
mkdir -p "$(dirname "$bin")"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable \
  -I"$work" -Isrc -Isrc/modules/chain/dsp -Isrc/host \
  tests/host/test_chain_touch_observe.c src/modules/chain/dsp/chain_midi.c \
  -o "$bin" $dl_flag -lm
"$bin"
