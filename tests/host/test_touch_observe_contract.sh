#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."

# capabilities.touch_observe: knob/jog touch edges reach the opted-in SYNTH,
# and nothing else. Ported from upstream's test of the same name.
#
# The predicate (which slots are a touch) is a compiled unit below, and the
# chain half runs for real in test_chain_touch_observe.sh. The rest is shape,
# pinned at source level because the callers run on the SPI callback and
# cannot be built here:
#
#   1. The shim scans the RAW hardware mailbox for touches before every mode
#      gate, so the copy reaches a slot in a dAVEBOx session (overtake) as
#      well as with the shadow UI up, and publishes NOTHING to the UI from
#      there (no cable test, every mode -- an external keyboard's note 9 would
#      become a jog touch).
#   2. The dispatcher owns the cable-0 test, dedups, tags TOUCH, and reads the
#      cached per-slot flag, which a per-frame tick refreshes from the chain.
#   3. The chain reads the capability as a flag, answers it as get_param
#      "touch_observe", and hands a TOUCH message to the synth and returns
#      BEFORE every path that would read a note 0-9 as a played note.
#
# Adapted from upstream: this fork's UI walks are unchanged (jog touch reaches
# a module UI by the fork's own canvas_input route), so upstream's pin on the
# display-mode walk is not carried; this fork's v2_on_midi has its own knob
# intercept and DIRECT branch, which join the "after TOUCH" list.

fail() { echo "FAIL: $1"; exit 1; }
strip_comments() { perl -0pe 's{/\*.*?\*/}{}gs; s{//[^\n]*}{}g' "$1"; }

bin="build/tests/test_touch_observe"
mkdir -p "$(dirname "$bin")"
cc -std=gnu11 -Wall -Wextra -Isrc/host tests/host/test_touch_observe.c -o "$bin"
"$bin"

grep -Eq "^#define MOVE_MIDI_SOURCE_TOUCH 5$" src/host/plugin_api_v1.h \
  || fail "plugin_api_v1.h does not define MOVE_MIDI_SOURCE_TOUCH as 5 (upstream's value)"
cmp -s src/host/plugin_api_v1.h davebox/dsp/host/plugin_api_v1.h \
  || fail "the two copies of plugin_api_v1.h differ"

# --- dispatcher ------------------------------------------------------------
disp=$(strip_comments src/host/shadow_midi.c | awk '/^void shadow_chain_dispatch_touch_to_slots/,/^}/')
[ -n "$disp" ] || fail "shadow_chain_dispatch_touch_to_slots is gone"
grep -q "touch_observe_is_edge(slot8)" <<<"$disp" || fail "dispatcher does not use touch_observe_is_edge"
grep -q "event_dedup_check_and_record" <<<"$disp" || fail "dispatcher does not dedup"
grep -q "\.touch_observe" <<<"$disp" || fail "dispatcher does not read the per-slot touch_observe flag"
grep -q "MOVE_MIDI_SOURCE_TOUCH" <<<"$disp" || fail "dispatcher does not tag touches MOVE_MIDI_SOURCE_TOUCH"
grep -q "MOVE_MIDI_SOURCE_HOST" <<<"$disp" && fail "dispatcher sends touches as HOST -- the chain cannot tell them from clock"
grep -q "shadow_ui_midi_publish" <<<"$disp" && fail "dispatcher publishes to the UI"
# This host parks silent slots; a touch to a parked synth must wake it, or a
# touch-driven sound starts up to half a second late (adapted from upstream).
grep -q "host_slot_idle\[i\] = 0;" <<<"$disp" || fail "dispatcher does not wake a parked slot it sends a touch to"

tick=$(strip_comments src/host/shadow_chain_mgmt.c | awk '/^void shadow_chain_refresh_touch_observe_tick/,/^}/')
[ -n "$tick" ] || fail "shadow_chain_refresh_touch_observe_tick is gone"
grep -q '"touch_observe"' <<<"$tick" || fail "the refresh tick does not ask the chain for touch_observe"

# --- shim: per-frame refresh; raw scan before the gates, publishing nothing --
shim=$(strip_comments src/schwung_shim.c)
grep -q "shadow_chain_refresh_touch_observe_tick();" <<<"$shim" \
  || fail "the shim never refreshes the per-slot touch_observe flag"
post=$(awk '/^static void shim_post_transfer\(/,/^}/' <<<"$shim")
scan_ln=$(grep -n "shadow_chain_dispatch_touch_to_slots(&tsrc\[j\])" <<<"$post" | sed -n 1p | cut -d: -f1 || true)
[ -n "$scan_ln" ] || fail "shim_post_transfer no longer scans for touches"
gate_ln=$(grep -n "int overtake_mode = shadow_control" <<<"$post" | sed -n 1p | cut -d: -f1 || true)
[ -n "$gate_ln" ] || fail "cannot find the overtake gate in shim_post_transfer -- update this test"
[ "$scan_ln" -lt "$gate_ln" ] || fail "the touch scan runs after the mode gates (a dAVEBOx session would miss it)"
scan=$(awk -v s="$scan_ln" 'NR>=s-8 && NR<=s+2' <<<"$post")
grep -q "hw + MIDI_IN_OFFSET" <<<"$scan" || fail "the touch scan does not read the raw hardware mailbox"
grep -q "shadow_ui_midi_publish" <<<"$scan" && fail "the raw touch scan publishes to the UI (no cable test, every mode)"

# --- chain: the flag, its answer, and TOUCH first in v2_on_midi -------------
host=$(strip_comments src/modules/chain/dsp/chain_host.c)
grep -q 'json_get_flag_in_section(json, "capabilities", "touch_observe")' <<<"$host" \
  || fail "v2_load_synth does not read capabilities.touch_observe as a flag"
grep -q 'strcmp(key, "touch_observe") == 0' <<<"$host" || fail "the chain does not answer get_param touch_observe"
[ "$(grep -c 'synth_touch_observe = 0' <<<"$host")" -ge 2 ] \
  || fail "synth_touch_observe is not cleared at both load and unload"

midi=$(strip_comments src/modules/chain/dsp/chain_midi.c | awk '/^void v2_on_midi\(/,/^}/')
[ -n "$midi" ] || fail "v2_on_midi is gone"
touch_ln=$(grep -n "source == MOVE_MIDI_SOURCE_TOUCH" <<<"$midi" | sed -n 1p | cut -d: -f1 || true)
[ -n "$touch_ln" ] || fail "v2_on_midi has no MOVE_MIDI_SOURCE_TOUCH branch"
for later in chain_update_clock_runtime lfo_process_midi pre_mode_is_echo KNOB_CC_START \
             "source == MOVE_MIDI_SOURCE_DIRECT" v2_process_midi_fx fx_on_midi; do
  ln=$(grep -n "$later" <<<"$midi" | sed -n 1p | cut -d: -f1 || true)
  [ -n "$ln" ] || fail "v2_on_midi no longer has $later -- update this test"
  [ "$touch_ln" -lt "$ln" ] || fail "the TOUCH branch runs after $later"
done
branch=$(awk -v s="$touch_ln" 'NR>=s{print} NR>s&&/^    }$/{exit}' <<<"$midi")
grep -q "synth_touch_observe" <<<"$branch" || fail "TOUCH branch does not check synth_touch_observe"
grep -q "return;" <<<"$branch" || fail "TOUCH branch falls through into the note paths"

echo "PASS: touch_observe reaches the opted-in synth only, from the raw mailbox in every mode"
