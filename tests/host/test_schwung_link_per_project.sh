#!/usr/bin/env bash
set -euo pipefail

# Schwung->Link is a PER-PROJECT setting (Josh, 2026-12-05).
#
# It used to be a device-wide Host Settings row (master_fx:link_audio_publish,
# saved in the host's shadow_config.json). It now lives in dAVEBOx's own
# Project Settings, is saved in each project's UI sidecar (`sl`), defaults Off,
# and is pushed to the host on every restore. That last part is what keeps it
# per project: without the push on load, the host keeps whatever the PREVIOUS
# project set, and the next save writes that into this one.
#
# A second switch on the host's screen would fight the project's value (the
# next load silently undoes it), so the host row must stay gone.

host_js="src/shadow/shadow_ui.js"
schema="src/shared/settings-schema.json"
menu="davebox/ui/ui_menu.mjs"
engine="davebox/ui/ui_engine.mjs"
persist="davebox/ui/ui_persistence.mjs"
bridge="davebox/ui/ui_dsp_bridge.mjs"
state="davebox/ui/ui_state.mjs"
fail=0
die() { echo "FAIL: $*" >&2; fail=1; }

# 1. No host row, in either mirror of the schema.
grep -qE '\{ *key: *"link_audio_publish"' "$host_js" &&
  die "the Schwung->Link row is back in $host_js; it is a Project Setting now."
grep -q '"key": *"link_audio_publish"' "$schema" &&
  die "link_audio_publish is back in $schema (the web-manager mirror)."
# ...but the mechanism stays: the module drives the host flag.
grep -q 'master_fx:link_audio_publish' "$engine" ||
  die "$engine no longer writes master_fx:link_audio_publish."

# 2. The row exists in Project Settings and pushes to the host on change.
grep -q "createToggle('Schwung->Link'" "$menu" ||
  die "$menu has no Schwung->Link row."
awk "/createToggle\('Schwung->Link'/{f=1} f&&/setSchwungLinkPublish\(/{ok=1} f&&/createDivider/{exit} END{exit !ok}" "$menu" ||
  die "the Schwung->Link row does not push its value to the host."

# 3. Default Off, saved in the sidecar, reset with the session.
grep -qE 'schwungLink: *false' "$state" || die "$state: Schwung->Link must default Off."
grep -qE "sl: *S\.schwungLink \? *1 *: *0" "$persist" || die "$persist no longer saves Schwung->Link (sl)."
grep -qE 'S\.schwungLink *= *false;' "$persist" || die "$persist: Clear Sess no longer resets Schwung->Link."

# 4. Restore: Off unless this sidecar says 1, then pushed to the host. A test
#    for `!== 0` here would turn every project without the key ON.
grep -qE 'S\.schwungLink = us\.sl === 1;' "$bridge" ||
  die "$bridge must restore Schwung->Link as 'us.sl === 1' (absent or damaged = Off)."
awk '/S\.schwungLink = us\.sl === 1;/{getline; exit !/setSchwungLinkPublish\(S\.schwungLink\)/}' "$bridge" ||
  die "$bridge restores Schwung->Link without pushing it to the host: the previous project's value would stick."

[ "$fail" -eq 0 ] && echo "PASS: Schwung->Link is per project (row in Project Settings, saved, Off by default, pushed on restore)"
exit "$fail"
