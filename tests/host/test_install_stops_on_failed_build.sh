#!/usr/bin/env bash
set -euo pipefail

# A failed host build must stop the install before anything reaches the device.
#
# A failed build leaves the previous binaries in build/, so every later check
# (present, right namespace, matching hash) passes on the stale file. A full
# Docker disk fails without printing any compiler error, so the exit status has
# to count on its own.
#
# This runs the installer's REAL build block against a stub build.

cd "$(dirname "$0")/../.."

inst=standalone/scripts/install-host.sh
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

mkdir -p "$T/scripts"
{
  echo 'set -euo pipefail'
  echo 'say() { printf "%s\n" "$*"; }'
  echo 'DBX_HEAL_NAME=stub DO_BUILD=1 HERE="$1"'
  sed -n '/^# --- build -/,/^for a in build\/schwung/p' "$inst" | sed '$d'
  echo 'echo reached-deploy'
} > "$T/block.sh"

grep -q 'build-host.sh' "$T/block.sh" || fail "could not find the build block in $inst"

cat > "$T/scripts/build-heal.sh" <<'EOF'
#!/bin/sh
exit 0
EOF

run_case() {  # <stub body>  -> sets rc and out
  printf '#!/bin/sh\n%s\n' "$1" > "$T/scripts/build-host.sh"
  chmod +x "$T/scripts/build-host.sh" "$T/scripts/build-heal.sh"
  rc=0
  out="$(bash "$T/block.sh" "$T" 2>&1)" || rc=$?
}

# Control: a good build must get through, or the refusals below prove nothing.
run_case 'echo built; exit 0'
[ "$rc" -eq 0 ] || fail "a successful build was refused (rc=$rc): $out"
case "$out" in *reached-deploy*) ;; *) fail "a successful build did not reach the deploy step" ;; esac

# The case that shipped a stale host: fails, with no compiler wording.
run_case 'echo "write failed: no space left on device"; exit 1'
[ "$rc" -ne 0 ] || fail "a silently failed build did not stop the install"
case "$out" in *reached-deploy*) fail "a failed build reached the deploy step" ;; esac
case "$out" in *"nothing deployed"*) ;; *) fail "a failed build did not say nothing was deployed" ;; esac

# The older guard still holds: compiler errors in a build that exits 0.
run_case 'echo "foo.c:1:1: error: bad"; exit 0'
[ "$rc" -ne 0 ] || fail "a compiler error with a clean exit did not stop the install"
case "$out" in *reached-deploy*) fail "a compiler error reached the deploy step" ;; esac

echo "PASS: a failed host build stops the install"
