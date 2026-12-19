#!/usr/bin/env bash
# tests/host/test_license_consistency.sh — the licence statements agree with
# what is actually built and shipped.
#   - LICENSE is MIT, and no document claims CC BY-NC-SA any more (the old
#     THIRD_PARTY_LICENSES.md did, beside an MIT LICENSE; NC is incompatible
#     with every GPL component shipped here).
#   - ONE third-party document: an extensionless THIRD_PARTY_LICENSES copy had
#     diverged (it listed external modules this repo does not ship).
#   - eSpeak NG (GPL-3.0-or-later) is not built, linked, bundled or shipped:
#     linking it made the shim, which loads into MoveOriginal and every native
#     module, a GPL-3.0 combined work. The doc says the shim is MIT. The GPL-2.0
#     text (Ableton Link) still ships.
#   - JackShadowDriver.cpp is GPL-2.0-or-later, not MIT.
set -u
cd "$(dirname "$0")/../.." || exit 2
fail=0; ok(){ echo "  ok   — $1"; }; bad(){ echo "  FAIL — $1"; fail=1; }

head -1 LICENSE | grep -q "MIT License" && ok "LICENSE is MIT" || bad "LICENSE is not MIT"
[ ! -e THIRD_PARTY_LICENSES ] && ok "no extensionless THIRD_PARTY_LICENSES duplicate" || bad "THIRD_PARTY_LICENSES (no extension) is back"
hits=$(git grep -l -i "CC BY-NC-SA\|BY-NC-SA" -- ':!tests/host/test_license_consistency.sh' ':!*.png' 2>/dev/null)
[ -z "$hits" ] && ok "no CC BY-NC-SA claim anywhere" || bad "CC BY-NC-SA claimed in: $hits"

grep -q -- "-lespeak-ng" scripts/build.sh && bad "the shim links eSpeak NG (-lespeak-ng in build.sh)" || ok "the shim does not link eSpeak NG"
grep -q "tts_engine_espeak" scripts/build.sh && bad "build.sh compiles an eSpeak engine" || ok "no eSpeak engine is compiled"
[ ! -e src/host/tts_engine_espeak.c ] && ok "no eSpeak engine source" || bad "src/host/tts_engine_espeak.c is back"
grep -E '^[^#]*cp .*(libespeak|libsonic|espeak-ng-data|ESPEAK_NG_LICENSE)' scripts/build.sh \
  && bad "build.sh bundles eSpeak NG or its helpers" || ok "build.sh bundles no eSpeak NG, sonic or eSpeak data"
grep -n -i 'espeak' Dockerfile scripts/bootstrap-build-deps.sh >/dev/null \
  && bad "a build image still installs eSpeak NG" || ok "no build image installs eSpeak NG"
hits=$(git grep -n -i '"espeak"\|eSpeak-NG' -- src schwung-manager ':!*.build-arm' | grep -v '^src/host/tts_engine_dispatch.c:[0-9]*: \*')
[ -z "$hits" ] && ok "nothing offers or reports eSpeak as an engine (settings, menus, bindings, manager)" \
  || bad "eSpeak is still offered or reported: $hits"
grep -q '^| `schwung-shim.so` → `/usr/lib/davebox-shim.so` | MIT |' THIRD_PARTY_LICENSES.md \
  && ok "the doc conveys the shim as MIT" || bad "THIRD_PARTY_LICENSES.md does not say the shim is MIT"
grep -q "^## eSpeak NG" THIRD_PARTY_LICENSES.md && bad "the doc still has an eSpeak NG section for a library not shipped" || ok "no eSpeak NG section"
grep -q "^## Ableton Link" THIRD_PARTY_LICENSES.md && ok "Ableton Link section" || bad "no Ableton Link section"

[ -s licenses/GPL-2.0.txt ] && ok "licenses/GPL-2.0.txt present" || bad "licenses/GPL-2.0.txt missing"
grep -q 'cp licenses/GPL-2.0.txt ./build/licenses/' scripts/build.sh \
  && ok "build.sh stages the GPL-2.0 text" || bad "build.sh does not stage the GPL-2.0 text"
grep -q 'cp "$REPO_ROOT/LICENSE" "$REPO_ROOT/THIRD_PARTY_LICENSES.md" "$P/"' standalone/scripts/build-sa-release.sh \
  && ok "the release tarball carries LICENSE + THIRD_PARTY_LICENSES.md" || bad "build-sa-release.sh does not ship the licence files"
grep -E '^cp (LICENSE|licenses/GPL)' scripts/build.sh | grep -q '|| true' \
  && bad "a licence copy in build.sh is allowed to fail silently" || ok "licence staging cannot fail silently"

# The speech-to-text runtime: sherpa-onnx is Apache-2.0, which requires its
# text to travel with the binary.
grep -q "^## sherpa-onnx, ONNX Runtime, Parakeet" THIRD_PARTY_LICENSES.md && ok "speech-to-text section" || bad "no speech-to-text section"
[ -s licenses/Apache-2.0.txt ] && grep -q "Apache License" licenses/Apache-2.0.txt && ok "licenses/Apache-2.0.txt present" || bad "licenses/Apache-2.0.txt missing"
grep -q 'cp licenses/Apache-2.0.txt ./build/licenses/' scripts/build.sh && ok "build.sh stages the Apache text" || bad "build.sh does not stage the Apache text"
grep -q 'licenses/Apache-2.0.txt" "$P/licenses/"' standalone/scripts/build-sa-release.sh && ok "the release ships the Apache text" || bad "the release does not ship the Apache text"
# The add-on (scripts/build-stt-addon.sh) carries the runtime's and the model's
# texts itself: Parakeet is CC-BY-4.0, which needs its attribution and licence.
for f in NOTICE.txt ONNXRUNTIME_LICENSE.txt; do
    [ -s "src/stt/addon-licenses/$f" ] && ok "add-on licence text $f" || bad "src/stt/addon-licenses/$f missing"
done
grep -q "Creative Commons Attribution 4.0" src/stt/addon-licenses/NOTICE.txt && grep -q "Changes:" src/stt/addon-licenses/NOTICE.txt \
    && ok "the add-on's notice attributes Parakeet (CC-BY-4.0) and says what changed" || bad "NOTICE.txt lacks the CC-BY attribution"
for f in PARAKEET_LICENSE.txt SILERO_VAD_LICENSE.txt Apache-2.0.txt ONNXRUNTIME_LICENSE.txt NOTICE.txt; do
    grep -q "$f" scripts/build-stt-addon.sh && ok "the add-on ships $f" || bad "build-stt-addon.sh does not ship $f"
done
grep -q '^### Silero VAD' THIRD_PARTY_LICENSES.md && ok "voice detector section" || bad "no Silero VAD section"

# The vendored GPL-2.0 text is the licence itself (gnu.org's gpl-2.0.txt), not
# a Markdown rendering of it.
head -1 licenses/GPL-2.0.txt | grep -q "^ *GNU GENERAL PUBLIC LICENSE$" \
  && ! grep -q '^====\|^_Version' licenses/GPL-2.0.txt \
  && ok "licenses/GPL-2.0.txt is the plain licence text" || bad "licenses/GPL-2.0.txt is not the verbatim licence text"

# The libraries redistributed in build/lib carry their own notice: Flite (BSD).
# A copy that may fail silently produces a release missing it that looks
# identical to a good one.
for want in FLITE_LICENSE.txt; do
  line=$(grep -E "^ *cp .*build/licenses/$want" scripts/build.sh || true)
  if [ -z "$line" ]; then
    bad "build.sh does not stage licenses/$want"
  elif printf '%s' "$line" | grep -q '|| true\|2>/dev/null'; then
    bad "build.sh stages licenses/$want so that it may fail silently -- a missing notice must fail the build"
  else
    ok "build.sh stages licenses/$want unconditionally"
  fi
  grep -q "$want" standalone/scripts/build-sa-release.sh \
    && ok "the release refuses to build without $want" || bad "build-sa-release.sh does not check for $want"
done

# schwung-manager ships in the release and statically links the Go standard
# library (BSD-3-Clause: a binary must reproduce the notice) and
# nhooyr.io/websocket (ISC).
grep -q '^| `schwung-manager`' THIRD_PARTY_LICENSES.md && ok "schwung-manager is in the artifact table" || bad "schwung-manager missing from the artifact table"
grep -q "^## Go standard library" THIRD_PARTY_LICENSES.md && grep -q "Copyright 2009 The Go Authors" THIRD_PARTY_LICENSES.md \
  && ok "Go standard library section with its notice" || bad "no Go standard library section / notice"
for dep in $(sed -n 's/^require \([^ ]*\) .*/\1/p; /^require (/,/^)/{s/^[[:space:]]*\([^ (][^ ]*\) v.*/\1/p;}' schwung-manager/go.mod); do
  grep -q "^## $dep" THIRD_PARTY_LICENSES.md && ok "Go dependency $dep has a section" || bad "Go dependency $dep (schwung-manager/go.mod) has no section in THIRD_PARTY_LICENSES.md"
done

sed -n 1,30p src/lib/jack2/shadow/JackShadowDriver.cpp | grep -q "License: MIT" \
  && bad "JackShadowDriver.cpp claims MIT (it is GPL-2.0-or-later)" \
  || ok "JackShadowDriver.cpp does not claim MIT"
sed -n 1,30p src/lib/jack2/shadow/JackShadowDriver.cpp | grep -q "GNU General Public License" \
  && ok "JackShadowDriver.cpp carries the GPL header" || bad "JackShadowDriver.cpp has no GPL header"

[ $fail = 0 ] && echo "PASS: $(basename "$0")" || echo "FAIL: $(basename "$0")"
exit $fail
