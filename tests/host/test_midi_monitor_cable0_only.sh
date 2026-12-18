#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."

# midi_monitor() TRACKS MOVE'S OWN CONTROLS, so it must read cable 0 only.
#
# It keeps Shift, the volume touch and the held-pad count -- every one a
# physical control, every one on cable 0. It had no cable test, so external
# MIDI on USB-A (cable 2) was read as those controls: a CC 49 of 127 latched
# Shift, note 8 touched the volume knob, notes 68-99 drove the pad counter.
#
# The gate must come BEFORE the first state write in the loop body. A gate
# placed after any of them leaves that one leaking, so each is checked by
# line order rather than by the gate merely existing.

fail() { echo "FAIL: $1"; exit 1; }

SHIM=src/schwung_shim.c
body=$(awk '/^void midi_monitor\(\)/,/^\}/' "$SHIM")
[ -n "$body" ] || fail "cannot find midi_monitor()"

gate=$(grep -n 'if (cable != 0x00) continue;' <<<"$body" | sed -n 1p | cut -d: -f1 || true)
[ -n "$gate" ] || fail "midi_monitor() has no cable-0 gate -- external MIDI reads as Move's own controls"

for pat in 'shadow_pads_held++' 'shadow_shift_held = 1' 'shadow_volume_knob_touched = 1'; do
  at=$(grep -nF "$pat" <<<"$body" | sed -n 1p | cut -d: -f1 || true)
  [ -n "$at" ] || fail "midi_monitor() no longer contains '$pat' -- update this pin"
  [ "$gate" -lt "$at" ] \
    || fail "'$pat' (line $at of midi_monitor) runs before the cable-0 gate (line $gate)"
done

echo "PASS: midi_monitor() tracks cable 0 only, ahead of every held-state write"
