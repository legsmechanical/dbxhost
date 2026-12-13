#!/usr/bin/env bash
set -euo pipefail
# A bus effect's parameter list (key, range, step) comes from its DSP, else from
# its module.json: chain_params, or the first params array of its ui_hierarchy.
# Only Master read the second, so the same effect on a Send or a Move bus
# answered [] — a macro could be pointed at it and turning the knob did nothing.
cd "$(dirname "$0")/../.."
echo "test_bus_fx_chain_params"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
cat > "$work/t.c" <<'C'
#include "fx_chain_params.h"
#include <stdio.h>
static int fails = 0;
static char cache[MFX_CHAIN_PARAMS_CACHE_LEN];
static void check(const char *json, int cached, const char *want, const char *m) {
    master_fx_slot_t s; memset(&s, 0, sizeof(s)); cache[0] = 0; s.chain_params_cache = cache;
    fx_slot_cache_chain_params(&s, json);
    int ok = s.chain_params_cached == cached && strcmp(cache, want) == 0;
    printf("  %s %s\n", ok ? "ok  " : "FAIL", m); if (!ok) { printf("       got %d %s\n", s.chain_params_cached, cache); fails++; }
}
int main(void) {
    check("{\"ui_hierarchy\":{\"levels\":{\"root\":{\"params\":[{\"key\":\"mix\",\"options\":[\"a\"]}]}}}}", 1,
          "[{\"key\":\"mix\",\"options\":[\"a\"]}]", "no chain_params: the hierarchy's params array");
    check("{\"ui_hierarchy\":{\"params\":[{\"key\":\"no\"}]},\"chain_params\":[{\"key\":\"yes\"}]}", 1,
          "[{\"key\":\"yes\"}]", "an explicit chain_params wins");
    check("{\"id\":\"x\"}", 0, "", "neither: nothing cached");
    return fails ? 1 : 0;
}
C
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Isrc/host -Isrc "$work/t.c" -o "$work/t"
"$work/t"
# All three loaders call it: each one's body, from its name to its closing brace.
for fn in shadow_send_fx_slot_load shadow_move_fx_slot_load shadow_master_fx_slot_load_with_config; do
    awk -v f="^int $fn\\\\(" '$0 ~ f {on=1} on {print} on && /^}/ {exit}' src/host/shadow_chain_mgmt.c \
        | grep -F 'fx_slot_cache_chain_params(s, json);' >/dev/null \
        && echo "  ok   $fn reads the module's list" || { echo "  FAIL $fn does not read the module's list"; exit 1; }
done
echo "PASS: test_bus_fx_chain_params"
