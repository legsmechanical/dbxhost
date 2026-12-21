#!/usr/bin/env bash
# tests/host/test_davebox_heal_native_host.sh — davebox-heal installs the
# stand-in that native projects run instead of Move, with Move's own
# capabilities, and repairs it. What matters:
#   - owner, mode and capabilities end up right, and are put right again when
#     any one of them is lost with the bytes intact;
#   - a failure here never fails the run: Move projects must still launch;
#   - nothing planted in its way is followed.
# Linux only, as root: it sets file capabilities.
set -u
cd "$(dirname "$0")/../.." || exit 2
[ "$(uname -s)" = Linux ] || { echo "SKIP: $(basename "$0") (Linux-only)"; exit 0; }
if [ "$(id -u)" != 0 ]; then
    sudo -n true 2>/dev/null && exec sudo -n bash "$0" "$@"
    echo "SKIP: $(basename "$0") (needs root)"; exit 0
fi
fail=0; ok(){ echo "  ok   — $1"; }; bad(){ echo "  FAIL — $1"; fail=1; }
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
mkdir -p "$T/dbx" "$T/heal" "$T/usr"
gcc -O0 -std=c11 -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE -Wall -Wextra -Werror \
    -DHEAL_TESTING -DDBX_DIR="\"$T/dbx\"" -DHEAL_DIR="\"$T/heal\"" \
    -DDST_SHIM="\"$T/usr/davebox-shim.so\"" -DNATIVE_DIR="\"$T/usr/davebox-native\"" \
    -DSYSTEMCTL=\"/bin/true\" -o "$T/heal-bin" standalone/src/davebox-heal.c || { echo "FAIL: build"; exit 1; }
SRC="$T/dbx/davebox-native-host"; DIR="$T/usr/davebox-native"; DST="$DIR/MoveOriginal"
echo shim > "$T/dbx/schwung-shim.so"
# MoveOriginal's own value, read off a Move.
WANT=0100000200408001000000000000000000000000
caps() { python3 -c 'import os,sys
try: print(os.getxattr(sys.argv[1], "security.capability", follow_symlinks=False).hex())
except OSError: print("none")' "$1"; }
whole() { [ "$(stat -c '%F %u:%g %a' "$DST" 2>/dev/null)" = "regular file 0:0 755" ] && cmp -s "$SRC" "$DST" && [ "$(caps "$DST")" = "$WANT" ]; }
heal() { "$T/heal-bin" 2>"$T/err"; }

echo "a payload without one:"
heal; rc=$?
[ "$rc" = 0 ] && [ ! -e "$DIR" ] && ok "nothing installed, no complaint" || bad "rc=$rc $(cat "$T/err")"
grep -q WARNING "$T/err" && bad "it warned: $(cat "$T/err")" || ok "no warning"

echo "installing:"
echo "stand-in v1" > "$SRC"; chown 1000:100 "$SRC"
(umask 077; heal); rc=$?
[ "$rc" = 0 ] && whole && ok "root:root 0755 with Move's capabilities" || bad "rc=$rc $(stat -c '%F %u:%g %a' "$DST") caps $(caps "$DST"): $(cat "$T/err")"
[ "$(stat -c '%u %a' "$DIR")" = "0 755" ] && ok "in a root-owned directory others can enter, whatever the umask" || bad "dir $(stat -c '%u %a' "$DIR")"
[ -z "$(ls "$DIR" | grep -v '^MoveOriginal$')" ] && ok "no temporary file left" || bad "left: $(ls "$DIR")"
i0=$(stat -c %i "$DST"); heal
[ "$(stat -c %i "$DST")" = "$i0" ] && ok "a second run leaves it alone" || bad "rewritten for nothing"

echo "repairing, bytes intact:"
python3 -c 'import os,sys; os.removexattr(sys.argv[1], "security.capability")' "$DST"
heal; whole && ok "lost capabilities" || bad "caps $(caps "$DST")"
python3 -c 'import os,sys; os.setxattr(sys.argv[1], "security.capability", bytes.fromhex("01000002ffffffff00000000ffffffff00000000"))' "$DST"
heal; whole && ok "wider capabilities than Move's" || bad "caps $(caps "$DST")"
chown 1000:100 "$DST"; heal; whole && ok "wrong owner" || bad "$(stat -c %u:%g "$DST")"
chmod 4777 "$DST"; heal; whole && ok "wrong mode" || bad "$(stat -c %a "$DST")"
echo "stand-in v2" > "$SRC"; heal; whole && ok "a new version in the payload" || bad "not updated"

echo "things in the way:"
echo precious > "$T/victim"; chmod 0600 "$T/victim"
rm -f "$DST"; ln -s "$T/victim" "$DST"; ln -s "$T/victim" "$DST.heal-tmp"
heal; whole && [ "$(cat "$T/victim")" = precious ] && [ "$(stat -c %a "$T/victim")" = 600 ] && [ "$(caps "$T/victim")" = none ] \
    && ok "links are replaced, never followed" || bad "victim: $(cat "$T/victim") $(stat -c %a "$T/victim")"
rm -f "$SRC" "$DST"; echo "root-only secret" > "$T/secret"; chmod 0600 "$T/secret"; ln -s "$T/secret" "$SRC"
heal; rc=$?
[ "$rc" = 0 ] && [ ! -e "$DST" ] && grep -q "WARNING: the native host is not installed" "$T/err" \
    && ok "a linked source is refused, and the run still succeeds" || bad "rc=$rc: $(cat "$T/err")"
rm -f "$SRC"; echo "stand-in" > "$SRC"; rm -rf "$DIR"; echo file > "$DIR"
heal; rc=$?
[ "$rc" = 0 ] && grep -q "WARNING: the native host is not installed" "$T/err" && cmp -s "$T/dbx/schwung-shim.so" "$T/usr/davebox-shim.so" \
    && ok "it cannot be installed: said, and the shim is still mirrored" || bad "rc=$rc: $(cat "$T/err")"

echo "uninstalling:"
rm -f "$DIR"; heal; whole || bad "setup"
"$T/heal-bin" --uninstall-root 2>"$T/err"; rc=$?
[ "$rc" = 0 ] && [ ! -e "$DIR" ] && ok "the file and its directory are removed" || bad "rc=$rc: $(cat "$T/err")"
"$T/heal-bin" --uninstall-root 2>"$T/err"; rc=$?
[ "$rc" = 0 ] && ok "again, with nothing left" || bad "rc=$rc: $(cat "$T/err")"

[ $fail = 0 ] && echo "PASS: $(basename "$0")" || echo "FAIL: $(basename "$0")"
exit $fail
