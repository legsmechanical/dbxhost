#!/usr/bin/env bash
# Upstream's overtake-tool globals a module may call, as this host answers them.
#
#   - shadow_set_overtake_suppress_master_volume(v) (upstream #291) is the
#     same claim as host_vol_block: one flag, two names, so a tool written for
#     either takes CC 79 and the master-touch note 8 from Move;
#   - the claim holds both back at overtake mode 1 too (upstream's flag does),
#     and beats a static button_passthrough of CC 79 there as at mode 2;
#   - shadow_overtake_move_inject_active() answers 1 (upstream #293): an
#     overtake DSP's midi_inject_to_move reaches Move during a takeover, which
#     holds here because the inject drain is never diverted by one;
#   - host_get_device_ip() exists, upstream's interface filter verbatim.
set -euo pipefail
cd "$(dirname "$0")/../.."
fail() { echo "FAIL: $*"; exit 1; }
U=src/shadow/shadow_ui.c; S=src/schwung_shim.c

grep -q 'JS_SetPropertyStr(ctx, global_obj, "shadow_set_overtake_suppress_master_volume", JS_NewCFunction(ctx, js_host_vol_block,' "$U" \
    || fail "shadow_set_overtake_suppress_master_volume is not host_vol_block's claim"
grep -q 'JS_SetPropertyStr(ctx, global_obj, "shadow_overtake_move_inject_active"' "$U" \
    || fail "shadow_overtake_move_inject_active is not registered"
awk '/^static JSValue js_shadow_overtake_move_inject_active\(/,/^}/' "$U" | grep >/dev/null 'return JS_NewInt32(ctx, 1);' \
    || fail "shadow_overtake_move_inject_active must answer 1"
grep -q 'JS_SetPropertyStr(ctx, global_obj, "host_get_device_ip"' "$U" || fail "host_get_device_ip is not registered"
B=$(awk '/^static JSValue js_host_get_device_ip\(/,/^}/' "$U")
for pat in 'IFF_LOOPBACK' '0xa9fe0000u' 'strncmp(name, "usb", 3)' 'strncmp(name, "wlan", 4)'; do
    grep -F >/dev/null "$pat" <<<"$B" || fail "host_get_device_ip lost upstream's filter: $pat"
done

# The inject drain is not diverted during a takeover (what makes the 1 true).
D=$(awk '/^void shadow_drain_midi_inject\(void\)/,/^}/' src/host/shadow_midi.c)
grep >/dev/null 'overtake_mode' <<<"$D" && ! grep >/dev/null 'exit_hold_frames' <<<"$D" \
    && fail "the inject drain now gates on overtake_mode other than the exit hold — recheck shadow_overtake_move_inject_active"

# Mode 1: the claim holds back the volume CC, the touch, and a passthrough 79.
M1=$(awk '/} else if \(overtake_mode == 1\) \{/{p=1} p{print} p && /^                } else \{/{exit}' "$S")
[ -n "$M1" ] || fail "could not find the mode-1 filter block"
grep >/dev/null 'int vol_claimed1 = shadow_control && shadow_control->vol_block;' <<<"$M1" || fail "mode 1 does not read the claim"
grep >/dev/null 'd1 == CC_MASTER_KNOB && !vol_claimed1' <<<"$M1" || fail "mode 1 passes CC 79 under a claim"
grep >/dev/null 'd1 == 8 && !vol_claimed1' <<<"$M1" || fail "mode 1 passes the master touch under a claim"
grep >/dev/null '!(vol_claimed1 && d1 == CC_MASTER_KNOB)' <<<"$M1" || fail "mode 1's passthrough list beats the claim"
echo "PASS: upstream's overtake-tool globals answer, and the volume claim holds at modes 1 and 2"
