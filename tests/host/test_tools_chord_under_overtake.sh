#!/usr/bin/env bash
# The host's Tools chord (Step 13) needs the Volume TOUCH while an overtake
# module runs, so bare Shift + Step 13 reaches the module (dAVEBOx opens a song
# region with Shift + step). Off overtake it stays Shift + Step 13.
set -euo pipefail
cd "$(dirname "$0")/../.."
F=src/schwung_shim.c
block=$(awk '/if \(d1 == 28 && type == 0x90 && d2 > 0 &&/{p=1} p{print} p&&/\{$/{exit}' "$F")
[ -n "$block" ] || { echo "FAIL: the Step 13 intercept was not found"; exit 1; }
echo "$block" | grep -q 'overtake_mode == 0 || shadow_volume_knob_touched' \
    || { echo "FAIL: the Step 13 intercept does not require the Volume touch under overtake"; exit 1; }
echo "PASS: Tools is Shift+Vol+Step13 under an overtake module"
