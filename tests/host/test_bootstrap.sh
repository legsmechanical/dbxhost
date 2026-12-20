#!/usr/bin/env bash
# tests/host/test_bootstrap.sh — the zero-SSH first install (2026-09-05): BLESS
# FIRST via stock's heal, then the payload and its stamp — and a stock host that
# cannot bless leaves the device untouched. No boot unit: it was retired after a
# tester's 0.0.3 refused every launch installing one (2026-09-29).
# Stock heal and our heal are stubs: the stock stub "blesses" by chmod u+s on the
# staged file (a non-root owner may set the bit on its own file, which is what
# `test -u` reads); ours logs its verb.
set -u
cd "$(dirname "$0")/../.." || exit 2
fail=0; ok(){ echo "  ok   — $1"; }; bad(){ echo "  FAIL — $1"; fail=1; }
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
mk() {  # a fresh fixture: stock tree with (or without) a blessing heal, module dir with payload
    rm -rf "$T/f"; mkdir -p "$T/f/stock/bin" "$T/f/stock/modules/tools" "$T/f/mod/payload/scripts" "$T/f/mod/payload/bin" "$T/f/mod/payload/shadow"
    cp standalone/scripts/bootstrap.sh standalone/scripts/layout-install.sh "$T/f/mod/payload/scripts/"
    cp standalone/config.sh "$T/f/mod/payload/scripts/config.sh"
    printf 'host\n' > "$T/f/mod/payload/schwung"; printf 'ui\n' > "$T/f/mod/payload/shadow/shadow_ui"
    printf 'v-test\n' > "$T/f/mod/payload/sa-version.txt"
    # our heal: a stub that logs its verb (it is what gets blessed and then called)
    cat > "$T/f/mod/payload/bin/heal" <<'H'
#!/bin/sh
echo "$*" >> "$(dirname "$0")/heal.log"
exit 0
H
    chmod 755 "$T/f/mod/payload/bin/heal"
    if [ "$1" = blesses ]; then
        cat > "$T/f/stock/bin/schwung-heal" <<'S'
#!/bin/sh
d="$(dirname "$0")/../modules/tools"
for id in "$d"/*/; do [ -f "$id/bin/heal.new" ] && mv -f "$id/bin/heal.new" "$id/bin/heal" && chmod 4755 "$id/bin/heal"; done
exit 0
S
    else
        printf '#!/bin/sh\nexit 0\n' > "$T/f/stock/bin/schwung-heal"     # pre-#419: does nothing
    fi
    chmod 755 "$T/f/stock/bin/schwung-heal"
    ln -s "$T/f/mod" "$T/f/stock/modules/tools/davebox-sa"
}
run() { MOD_DIR="$T/f/mod" DBX_DIR="$T/f/dbx" STOCK_DIR="$T/f/stock" STOCK_HEAL="$T/f/stock/bin/schwung-heal" \
        sh "$T/f/mod/payload/scripts/bootstrap.sh" > "$T/out" 2>&1; echo $?; }

echo "a stock heal that blesses (schwung#419):"
mk blesses
rc=$(run)
[ "$rc" = 0 ] && ok "bootstrap exits 0" || { bad "rc=$rc"; cat "$T/out"; }
[ -u "$T/f/mod/bin/heal" ] && ok "the helper is blessed (setuid), staged from the payload" || bad "not blessed"
[ ! -f "$T/f/mod/bin/heal.new" ] && ok "the stage is consumed" || bad "heal.new left behind"
[ -x "$T/f/dbx/schwung" ] && ok "the payload is laid into DBX_DIR" || bad "no install"
grep -q -- "restore-unit" "$T/f/mod/bin/heal.log" 2>/dev/null && bad "bootstrap asked the helper for a boot unit: $(cat "$T/f/mod/bin/heal.log")" || ok "no boot unit is installed"
grep -q "^bootstrap: done (v-test)$" "$T/out" && grep -q '"version":"v-test"' "$T/f/dbx/sa-build.json" && ok "...and the install finishes, stamped" || bad "not finished: $(cat "$T/out")"
grep -q '"version":"v-test"' "$T/f/dbx/sa-build.json" && ok "sa-build.json stamped with the payload version" || bad "no stamp"
echo "  order:"; grep -n "blessed\|installing payload\|done" "$T/out" | cut -c1-80
b=$(grep -n "blessed:" "$T/out" | cut -d: -f1); p=$(grep -n "installing payload" "$T/out" | cut -d: -f1)
[ -n "$b" ] && [ -n "$p" ] && [ "$b" -lt "$p" ] && ok "BLESS happens before the payload" || bad "order wrong"
echo "second launch:"
: > "$T/f/mod/bin/heal.log"
rc=$(run)
[ "$rc" = 0 ] && grep -q "install present (v-test)" "$T/out" && ok "install present → payload not re-laid" || bad "re-laid or failed: $(cat "$T/out")"
echo "a DEV install is never replaced (device, 2026-09-06):"
printf '{"version":"3b281910","host":1,"davebox":1,"installed":"x","by":"install-sa"}\n' > "$T/f/dbx/sa-build.json"
printf 'dev-host\n' > "$T/f/dbx/schwung"; chmod 755 "$T/f/dbx/schwung"
rc=$(run)
[ "$rc" = 0 ] && [ "$(cat "$T/f/dbx/schwung")" = "dev-host" ] && grep -q '"version":"3b281910"' "$T/f/dbx/sa-build.json" && ok "a sha-stamped install stays, stamp untouched" || bad "the dev install was replaced: $(cat "$T/out")"
echo "a NEWER release is never downgraded; an OLDER one is upgraded:"
printf '{"version":"9.9.9","host":1,"davebox":1,"installed":"x","by":"bootstrap"}\n' > "$T/f/dbx/sa-build.json"; printf 'newer\n' > "$T/f/dbx/schwung"
printf '0.2.0\n' > "$T/f/mod/payload/sa-version.txt"
rc=$(run)
[ "$rc" = 0 ] && [ "$(cat "$T/f/dbx/schwung")" = "newer" ] && ok "9.9.9 kept against a 0.2.0 payload" || bad "downgraded: $(cat "$T/out")"
printf '{"version":"0.1.0","host":1,"davebox":1,"installed":"x","by":"bootstrap"}\n' > "$T/f/dbx/sa-build.json"
rc=$(run)
[ "$rc" = 0 ] && [ "$(cat "$T/f/dbx/schwung")" = "host" ] && grep -q '"version":"0.2.0"' "$T/f/dbx/sa-build.json" && ok "0.1.0 upgraded to the 0.2.0 payload" || bad "not upgraded: $(cat "$T/out")"
echo "the LAUNCHER re-blesses an existing install in place, then hands it to bootstrap for the guarded upgrade:"
L=standalone/scripts/launch.sh
grep -q 're-blessing in place (no payload)' "$L" && ok "launch.sh re-blesses without the payload" || bad "no in-place re-bless"
awk '/no install at \$DBX_DIR -- bootstrap/{f=1} f&&/bootstrap.sh/{print; exit}' "$L" | grep -q 'bootstrap.sh' && ok "bootstrap.sh runs on the no-install branch" || bad "no bootstrap with no install"
# ⚠ 2026-09-29: with an install present the launcher only re-blessed, so a newer
# release tarball never reached the device — every update kept the FIRST release.
# The existing-install branch must reach bootstrap.sh too, AFTER the re-bless
# (bootstrap's own rule, pinned above, keeps dev builds and newer releases).
awk '/-x "\$DBX_DIR\/schwung" \] && \[ -f "\$DBX_DIR\/sa-build.json" \]; then/{f=1} f&&/re-blessed:/{r=1} f&&r&&/payload\/scripts\/bootstrap.sh" \|\|/{print; exit} f&&/^  else$/{exit}' "$L" \
    | grep -q 'bootstrap.sh' && ok "an existing install reaches bootstrap.sh after the re-bless (release upgrades are laid)" || bad "an existing install never reaches bootstrap: release upgrades are dropped"
echo "an install left UNSTAMPED by an unfinished bootstrap is laid again, not kept:"
mk blesses; rc=$(run); rm -f "$T/f/dbx/sa-build.json"; printf 'half\n' > "$T/f/dbx/schwung"
rc=$(run)
[ "$rc" = 0 ] && [ "$(cat "$T/f/dbx/schwung")" = "host" ] && grep -q '"version":"v-test"' "$T/f/dbx/sa-build.json" \
    && ok "no stamp → the payload is laid and stamped" || bad "kept the unfinished install: $(cat "$T/out")"
grep -q "never finished (no stamp)" "$T/out" && ok "...and says why" || bad "no reason: $(cat "$T/out")"
echo "a release upgrade over a BLESSED install carries the payload's helper with it:"
# The installed helper is an OLD build that self-updates the way davebox-heal
# does: a staged bin/heal.new replaces it (still setuid), then it re-runs.
old_heal() {
    cat > "$T/f/mod/bin/heal" <<'H'
#!/bin/sh
# old-helper
d="$(dirname "$0")"
echo "old:$*" >> "$d/heal.log"
[ -n "${HEAL_STUB_IGNORES_STAGE:-}" ] && exit 0
[ -f "$d/heal.new" ] && mv -f "$d/heal.new" "$d/heal" && chmod 4755 "$d/heal"
exit 0
H
    chmod 4755 "$T/f/mod/bin/heal"
}
mk blesses; rc=$(run)
printf '{"version":"0.1.0","host":1,"davebox":1,"installed":"x","by":"bootstrap"}\n' > "$T/f/dbx/sa-build.json"
printf '0.2.0\n' > "$T/f/mod/payload/sa-version.txt"
old_heal; : > "$T/f/mod/bin/heal.log"
rc=$(run)
[ "$rc" = 0 ] && grep -q '"version":"0.2.0"' "$T/f/dbx/sa-build.json" && ok "the upgrade is laid" || bad "not laid: $(cat "$T/out")"
cmp -s "$T/f/mod/bin/heal" "$T/f/mod/payload/bin/heal" && ok "the installed helper IS the payload's now" || bad "the old helper stayed: $(head -3 "$T/f/mod/bin/heal")"
[ -u "$T/f/mod/bin/heal" ] && ok "...still blessed" || bad "the helper lost its setuid bit"
[ ! -f "$T/f/mod/bin/heal.new" ] && ok "...and the stage is consumed" || bad "heal.new left behind"
grep -qx "old:" "$T/f/mod/bin/heal.log" && ok "...by the OLD helper's own self-update (it was run with no verb)" || bad "the old helper was not asked: $(cat "$T/f/mod/bin/heal.log")"
grep -q "helper updated from the payload" "$T/out" && ok "...and the log says so" || bad "silent: $(cat "$T/out")"

echo "a helper that does not take the stage is reported, and the stage left for the launch:"
mk blesses; rc=$(run)
printf '{"version":"0.1.0","host":1,"davebox":1,"installed":"x","by":"bootstrap"}\n' > "$T/f/dbx/sa-build.json"
printf '0.2.0\n' > "$T/f/mod/payload/sa-version.txt"
old_heal
rc=$(HEAL_STUB_IGNORES_STAGE=1 run)
[ "$rc" = 0 ] && grep -q "staged but not installed" "$T/out" && [ -f "$T/f/mod/bin/heal.new" ] \
    && ok "a warning, exit 0, and bin/heal.new kept" || bad "rc=$rc: $(cat "$T/out")"

echo "the same helper is not re-staged, and a dev install never stages one:"
mk blesses; rc=$(run); : > "$T/f/mod/bin/heal.log"
printf '{"version":"0.1.0","host":1,"davebox":1,"installed":"x","by":"bootstrap"}\n' > "$T/f/dbx/sa-build.json"
printf '0.2.0\n' > "$T/f/mod/payload/sa-version.txt"
rc=$(run)
[ "$rc" = 0 ] && [ ! -s "$T/f/mod/bin/heal.log" ] && [ ! -f "$T/f/mod/bin/heal.new" ] \
    && ok "identical helper: nothing staged, nothing run" || bad "rc=$rc log=$(cat "$T/f/mod/bin/heal.log")"
printf '{"version":"3b281910","host":1,"davebox":1,"installed":"x","by":"install-sa"}\n' > "$T/f/dbx/sa-build.json"
old_heal; : > "$T/f/mod/bin/heal.log"
rc=$(run)
[ "$rc" = 0 ] && [ ! -f "$T/f/mod/bin/heal.new" ] && grep -q "old-helper" "$T/f/mod/bin/heal" \
    && ok "dev stamp: the payload is not laid and its helper is not staged" || bad "rc=$rc: $(cat "$T/out")"

echo "the install records the owned-file manifest the launch preflight checks (a catalog install had none):"
mk blesses
cp standalone/scripts/record-manifest.sh standalone/scripts/preflight.sh "$T/f/mod/payload/scripts/"
mkdir -p "$T/f/mod/payload/modules/tools/davebox-sound" "$T/f/mod/payload/modules/chain"
printf 'ui-1\n' > "$T/f/mod/payload/modules/tools/davebox-sound/ui.js"
printf 'chain\n' > "$T/f/mod/payload/modules/chain/dsp.so"
printf '#!/bin/sh\n# launcher stub for %s\n' "$T/f/dbx" > "$T/f/mod/standalone"; chmod 755 "$T/f/mod/standalone"
printf '0.1.0\n' > "$T/f/mod/payload/sa-version.txt"
rc=$(run); M="$T/f/dbx/.owned-manifest"
ui="$T/f/dbx/modules/tools/davebox-sound/ui.js"
[ "$rc" = 0 ] && [ -s "$M" ] && ok "a fresh install writes .owned-manifest" || bad "rc=$rc, no manifest: $(cat "$T/out")"
grep -q "^$(md5sum < "$ui" | cut -d' ' -f1) $ui\$" "$M" 2>/dev/null && ok "...pinning the laid module files by hash" || bad "ui.js not pinned: $(cat "$M" 2>/dev/null)"
grep -q " $T/f/stock/modules/tools/davebox-sa/standalone\$" "$M" 2>/dev/null && ok "...and the launcher stub in stock's tree" || bad "stub not pinned: $(cat "$M" 2>/dev/null)"
[ "$(cat "$T/f/dbx/.owned-dirs" 2>/dev/null)" = "$(. standalone/config.sh && echo "$DBX_OWNED_MODULE_DIRS")" ] \
    && ok "...over the owned dirs config.sh declares" || bad ".owned-dirs: $(cat "$T/f/dbx/.owned-dirs" 2>/dev/null)"
grep -q "recorded the owned-file manifest" "$T/out" && ok "...and the log says so" || bad "silent: $(cat "$T/out")"
# The real preflight against that install: the manifest is found and every pin holds.
DBX_DIR="$T/f/dbx" STOCK_DIR="$T/f/stock" sh "$T/f/dbx/scripts/preflight.sh" "$T/pf.log" > /dev/null 2>&1
if grep -q "no owned-file manifest" "$T/pf.log"; then bad "the preflight still finds no manifest"
elif grep -qE "manifest names a missing file|changed since install" "$T/pf.log"; then bad "the preflight fails a pin: $(grep -E 'missing file|changed since' "$T/pf.log")"
else ok "the launch preflight finds the manifest and every pin holds"; fi
echo "  an upgrade records the NEW files; a dev install's manifest is left alone:"
printf 'ui-2\n' > "$T/f/mod/payload/modules/tools/davebox-sound/ui.js"; printf '0.2.0\n' > "$T/f/mod/payload/sa-version.txt"
rc=$(run)
[ "$rc" = 0 ] && grep -q "^$(printf 'ui-2\n' | md5sum | cut -d' ' -f1) $ui\$" "$M" && ok "0.1.0 -> 0.2.0: the manifest pins the upgraded ui.js" || bad "stale manifest after the upgrade: $(cat "$M")"
printf '{"version":"3b281910","host":1,"davebox":1,"installed":"x","by":"install-sa"}\n' > "$T/f/dbx/sa-build.json"
printf 'dev-manifest\n' > "$M"
rc=$(run)
[ "$rc" = 0 ] && [ "$(cat "$M")" = "dev-manifest" ] && ok "dev stamp: nothing laid, the manifest untouched" || bad "a dev install's manifest was rewritten"

echo "a stock heal that cannot bless (pre-#419):"
mk cannot
rc=$(run)
[ "$rc" = 1 ] && ok "bootstrap REFUSES" || bad "rc=$rc"
[ ! -e "$T/f/dbx" ] && ok "...and touched nothing: no DBX_DIR was created" || bad "a half-install was created"
grep -q "bless.sh" "$T/out" && ok "...and names the manual root step" || bad "no manual instruction: $(cat "$T/out")"
[ -f "$T/f/mod/bin/heal.new" ] && ok "...the stage is left for the manual bless" || bad "stage gone"
[ $fail = 0 ] && echo "PASS: $(basename "$0")" || echo "FAIL: $(basename "$0")"
exit $fail
