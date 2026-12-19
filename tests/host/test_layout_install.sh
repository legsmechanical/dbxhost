#!/usr/bin/env bash
# tests/host/test_layout_install.sh — the device-side layout (2026-09-05): one
# script lays a payload into $DBX_DIR by the rules install-host.sh used to carry
# inline. Fixture: a fake stock tree, a payload, an existing install with the
# things a real one has (a stale help page, a file the payload does not ship, a
# shared dir that became a real copy, a private file that became a link, a bare
# modules symlink).
set -u
cd "$(dirname "$0")/../.." || exit 2
fail=0; ok(){ echo "  ok   — $1"; }; bad(){ echo "  FAIL — $1"; fail=1; }
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
STOCK="$T/stock"; DBX="$T/dbx"; SRC="$T/payload"
mkdir -p "$STOCK/presets" "$STOCK/patches" "$STOCK/modules/audio_fx/verb" "$STOCK/modules/tools/movy" \
         "$STOCK/modules/tools/davebox-sound" "$STOCK/modules/chain"
mkdir -p "$SRC/scripts" "$SRC/bin" "$SRC/shadow" "$SRC/help" "$SRC/presets" "$SRC/modules/tools/davebox-sound" "$SRC/modules/audio_fx/verb"
cp standalone/scripts/layout-install.sh "$SRC/scripts/"; cp standalone/config.sh "$SRC/scripts/config.sh"
printf 'host\n' > "$SRC/schwung"; chmod 755 "$SRC/schwung"
printf 'ui\n' > "$SRC/shadow/shadow_ui"
printf '# ch1\n' > "$SRC/help/ch1.md"
printf 'stock heal\n' > "$SRC/bin/schwung-heal"
printf 'payload preset\n' > "$SRC/presets/p.json"        # must NOT be copied (shared name)
printf 'mine\n' > "$SRC/modules/tools/davebox-sound/module.json"
printf 'payload verb\n' > "$SRC/modules/audio_fx/verb/x"  # must NOT be copied (not owned)
# an existing install with history
mkdir -p "$DBX/bin" "$DBX/help" "$DBX/presets"
printf 'old\n' > "$DBX/bin/keepme"                        # not in the payload: must survive (merge)
touch "$DBX/bin/davebox-heal" "$DBX/bin/davebox-heal.new"   # the pre-09-05 helper path
mkdir -p "$DBX/lib/jack" "$DBX/host/fonts" "$STOCK/bin"      # files the 2026-09-24 cleanup stopped shipping
touch "$DBX/bin/filebrowser" "$DBX/lib/jack/jack_shadow.so" "$DBX/host/fonts/tamzen-9.png" "$DBX/host/logo-text.png"
printf 'stock\n' > "$STOCK/bin/display_ctl"; ln -s "$STOCK/bin/display_ctl" "$DBX/bin/display_ctl"   # a LINK: must survive
mkdir -p "$DBX/stt/lib" "$DBX/stt/model" "$DBX/stt/bin" "$DBX/addons/dictation/model" "$DBX/licenses"   # dictation before its add-on
touch "$DBX/stt/lib/libonnxruntime.so" "$DBX/stt/model/encoder_model.ort" "$DBX/stt/bin/schwung-stt" \
      "$DBX/licenses/MOONSHINE_LICENSE.txt" "$DBX/addons/dictation/model/encoder.int8.onnx"
mkdir -p "$DBX/espeak-ng-data/voices" "$DBX/lib"           # eSpeak NG, dropped after 2.4.1
touch "$DBX/espeak-ng-data/voices/en" "$DBX/lib/libespeak-ng.so.1" "$DBX/lib/libespeak-ng.so.1.1.51" \
      "$DBX/lib/libsonic.so.0" "$DBX/lib/libsonic.so.0.2.0" "$DBX/lib/libpcaudio.so.0" \
      "$DBX/licenses/ESPEAK_NG_LICENSE.txt" "$DBX/licenses/SONIC_LICENSE.txt" "$DBX/licenses/GPL-3.0.txt" \
      "$DBX/lib/libflite.so.1"
printf 'stale\n' > "$DBX/help/old.md"                     # help is MIRRORED: must go
printf 'copy\n' > "$DBX/presets/local.json"               # a real copy of a shared dir: moved aside
ln -s "$STOCK/active_set.txt" "$DBX/active_set.txt"       # private state as a link: un-linked
ln -s "$STOCK/modules" "$DBX/modules"                     # bare symlink: replaced by a real dir

echo "layout-install.sh:"
sh "$SRC/scripts/layout-install.sh" "$SRC" "$DBX" "$STOCK" > "$T/out" 2>&1 || { bad "exit $?: $(tail -3 "$T/out")"; }
[ -x "$DBX/schwung" ] && ok "payload files land (schwung, executable)" || bad "schwung missing"
[ -f "$DBX/bin/keepme" ] && ok "MERGE: a file the payload does not ship survives" || bad "bin/ was replaced"
[ ! -e "$DBX/bin/davebox-heal" ] && [ ! -e "$DBX/bin/davebox-heal.new" ] && ok "RETIRE: the old bin/davebox-heal[.new] is removed (helper lives in the module dir now)" || bad "stale davebox-heal survived"
[ ! -e "$DBX/bin/filebrowser" ] && [ ! -e "$DBX/lib/jack" ] && [ ! -e "$DBX/host/fonts" ] && [ ! -e "$DBX/host/logo-text.png" ] \
    && ok "RETIRE: files the cleanup stopped shipping are removed from an existing install" || bad "a retired file survived: $(ls "$DBX/bin" "$DBX/host" 2>/dev/null | tr '\n' ' ')"
[ ! -e "$DBX/stt/lib" ] && [ ! -e "$DBX/stt/model" ] && [ ! -e "$DBX/licenses/MOONSHINE_LICENSE.txt" ] && [ -e "$DBX/stt/bin/schwung-stt" ] \
    && ok "RETIRE: the speech runtime + model the release used to carry go (the add-on has them); the helper stays" || bad "old stt/lib|model survived: $(ls "$DBX/stt" 2>/dev/null | tr '\n' ' ')"
[ -f "$DBX/addons/dictation/model/encoder.int8.onnx" ] && ok "...and an installed add-on (addons/) is never touched by an update" || bad "layout-install removed the dictation add-on"
left=""; for f in espeak-ng-data lib/libespeak-ng.so.1 lib/libespeak-ng.so.1.1.51 lib/libsonic.so.0 \
    lib/libsonic.so.0.2.0 lib/libpcaudio.so.0 licenses/ESPEAK_NG_LICENSE.txt licenses/SONIC_LICENSE.txt licenses/GPL-3.0.txt; do
    [ -e "$DBX/$f" ] && left="$left $f"
done
[ -z "$left" ] && [ -e "$DBX/lib/libflite.so.1" ] && ok "RETIRE: eSpeak NG's data, libraries and notices leave an existing install; Flite stays" \
    || bad "eSpeak leftovers survived:$left (or Flite was removed)"
[ -L "$DBX/bin/display_ctl" ] && [ -f "$STOCK/bin/display_ctl" ] && ok "...but a retired NAME that is a symlink is left alone, and its target untouched" || bad "retire followed or removed a symlink"
[ -f "$DBX/bin/schwung-heal" ] && ok "bin/ gained the payload's files beside it" || bad "bin merge failed"
[ ! -f "$DBX/help/old.md" ] && [ -f "$DBX/help/ch1.md" ] && ok "help/ is MIRRORED (stale page gone, new page in)" || bad "help mirror"
[ -L "$DBX/presets" ] && [ "$(readlink "$DBX/presets")" = "$STOCK/presets" ] && ok "presets is a link into stock" || bad "presets not linked"
ls "$DBX" | grep -q "^presets.unshared-" && ok "...and the real copy was moved aside, not deleted" || bad "real presets copy vanished"
[ ! -e "$STOCK/presets/p.json" ] && ok "the payload's presets/ was NOT copied through the link into stock" || bad "payload wrote into stock's presets"
[ ! -L "$DBX/active_set.txt" ] && ok "private state un-linked" || bad "active_set.txt still a link"
[ -d "$DBX/slot_state" ] && ok "private dirs created" || bad "slot_state missing"
[ -d "$DBX/modules" ] && [ ! -L "$DBX/modules" ] && ok "modules/ is a REAL dir (bare link replaced)" || bad "modules still a link"
[ -L "$DBX/modules/audio_fx" ] && ok "a stock category is one link" || bad "audio_fx not linked"
[ ! -e "$STOCK/modules/audio_fx/verb/x" ] && ok "the payload's unowned module was NOT copied through into stock" || bad "wrote into stock modules"
[ -d "$DBX/modules/tools" ] && [ ! -L "$DBX/modules/tools" ] && ok "tools/ is SPLIT (real dir)" || bad "tools not split"
[ -L "$DBX/modules/tools/movy" ] && ok "...stock tools linked one by one" || bad "movy not linked"
[ -d "$DBX/modules/tools/davebox-sound" ] && [ ! -L "$DBX/modules/tools/davebox-sound" ] && ok "...the owned tool is real" || bad "davebox-sound not real"
[ -f "$DBX/modules/tools/davebox-sound/module.json" ] && ok "...and got its payload" || bad "owned payload not copied"
[ -d "$DBX/modules/chain" ] && [ ! -L "$DBX/modules/chain" ] && ok "chain is ours (whole)" || bad "chain not real"
# Link Audio: with no features.json the host leaves it OFF and every Move
# track's bus (volume, pan, sends, FX) acts on silence — 2026-09-29, every
# release install shipped that way. The file is written; the shim reads that
# path and that key.
F="$DBX/config/features.json"
grep -q '"link_audio_enabled": true' "$F" 2>/dev/null && ok "config/features.json turns Link Audio ON" || bad "no Link Audio flag: $(cat "$F" 2>&1)"
python3 -c 'import json,sys; json.load(open(sys.argv[1]))' "$F" 2>/dev/null && ok "...and is valid JSON" || bad "features.json is not JSON"
grep -qF 'SCHWUNG_INSTALL_DIR "/config/features.json"' src/schwung_shim.c && grep -qF '"\"link_audio_enabled\""' src/schwung_shim.c \
    && ok "...at the path and key the shim reads" || bad "the shim no longer reads config/features.json link_audio_enabled"
echo "idempotent:"
printf '{ "link_audio_enabled": false, "mine": 1 }\n' > "$F"      # the user's own file
sh "$SRC/scripts/layout-install.sh" "$SRC" "$DBX" "$STOCK" > "$T/out2" 2>&1 && ok "second run exits 0" || bad "second run failed"
grep -q '"mine": 1' "$F" && ok "an existing features.json is left alone" || bad "features.json overwritten: $(cat "$F")"
[ "$(ls "$DBX" | grep -c "^presets.unshared-")" = 1 ] && ok "nothing moved aside twice" || bad "moved aside again"
[ $fail = 0 ] && echo "PASS: $(basename "$0")" || { echo "FAIL: $(basename "$0")"; cat "$T/out"; }
exit $fail
