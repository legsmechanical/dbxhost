#!/usr/bin/env bash
# host_get_device_ip() exists for modules, with upstream's interface filter
# verbatim: loopback, down interfaces, 169.254/16 and the USB-C gadget
# skipped, wlan* preferred.
set -euo pipefail
cd "$(dirname "$0")/../.."
fail() { echo "FAIL: $*"; exit 1; }
U=src/shadow/shadow_ui.c
grep -q 'JS_SetPropertyStr(ctx, global_obj, "host_get_device_ip"' "$U" || fail "host_get_device_ip is not registered"
B=$(awk '/^static JSValue js_host_get_device_ip\(/,/^}/' "$U")
for pat in 'IFF_LOOPBACK' 'IFF_RUNNING' '0xa9fe0000u' 'strncmp(name, "usb", 3)' 'strncmp(name, "wlan", 4)'; do
    grep -F >/dev/null "$pat" <<<"$B" || fail "host_get_device_ip lost upstream's filter: $pat"
done
echo "PASS: host_get_device_ip answers with upstream's interface filter"
