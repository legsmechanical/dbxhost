#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."

# External (cable-2) MIDI reaches every active slot's audio FX and Master FX,
# once, with or without a THRU slot (upstream 403a1f6d9). The real
# shadow_midi.c, driven through midi_routing_init with fake slots and a fake
# MIDI_IN buffer. See test_cable2_fx_broadcast.c.

bin="build/tests/test_cable2_fx_broadcast"
mkdir -p "$(dirname "$bin")"
cc -std=gnu11 -D_GNU_SOURCE -Wall -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable \
  -Isrc -Isrc/host \
  tests/host/test_cable2_fx_broadcast.c src/host/shadow_midi.c src/host/shadow_midi_filter.c \
  -o "$bin" -lm
"$bin"
