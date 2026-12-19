#!/usr/bin/env bash
# No installer writes stock Schwung's launch-standalone.sh.
#
# It is the script the Tools menu runs to launch dAVEBOx SA, it lives in the
# stock tree (which we never modify), and it is what every user's launch goes
# through. The developer installer used to replace it with this repo's copy,
# so the test Move launched by a path no user has.
set -uo pipefail
cd "$(dirname "$0")/../.."

fail=0
for f in standalone/scripts/install-sa.sh standalone/scripts/install-host.sh \
         standalone/scripts/layout-install.sh standalone/scripts/bootstrap.sh \
         davebox/scripts/install_sound.sh; do
  [ -f "$f" ] || continue
  # Any non-comment line that names the stock launcher with a copy or a write.
  if grep -nE 'launch-standalone\.sh' "$f" | grep -vE '^[0-9]+:[[:space:]]*#' \
       | grep -qE 'scp|cp |mv |> *"?[^ ]*launch-standalone|tee|install '; then
    echo "FAIL: $f writes stock's launch-standalone.sh:" >&2
    grep -nE 'launch-standalone\.sh' "$f" | grep -vE '^[0-9]+:[[:space:]]*#' >&2
    fail=1
  fi
done
[ "$fail" -eq 0 ] && echo "PASS: install_leaves_stock_launcher"
exit "$fail"
