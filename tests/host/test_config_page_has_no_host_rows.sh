#!/usr/bin/env bash
# The web manager's Settings page (/config) shows module settings only.
#
# The host's own settings (display, audio, screen reader, file browser) are
# offered on the Move: in a dAVEBOx session its menu's Host Settings row opens
# the host's Global Settings screen. This host's web pages offer only what
# dAVEBOx offers on the device, and a second switch on the page could not be
# kept in step with the device's own (writes the host never read, values the
# host saved back over). So the page has no host rows, and nothing on the
# manager can write them.
set -uo pipefail
cd "$(dirname "$0")/../.."

fail=0
die() { echo "FAIL: $*" >&2; fail=1; }

[ -e src/shared/settings-schema.json ] &&
  die "src/shared/settings-schema.json is back: the manager has no host settings to describe."

main="schwung-manager/main.go"
for route in '"GET /config/values"' '"POST /config/set"'; do
  grep -qF "$route" "$main" && die "$main registers $route again: the manager must not write host settings."
done
grep -q 'loadSettingsSchema\|applyShmSetting' "$main" &&
  die "$main reads the host settings schema or writes host settings to SHM again."
grep -q 'mux.HandleFunc("GET /config", app.handleConfig)' "$main" ||
  die "$main no longer serves /config (the module settings page)."

page="schwung-manager/templates/config.html"
grep -q 'data-setting-key\|setSetting(\|/config/set' "$page" &&
  die "$page carries a host settings form again."
grep -q 'Host Settings' "$page" ||
  die "$page no longer tells the user where the host settings are."

# The device side keeps them: the on-device list is the only home.
grep -q 'const GLOBAL_SETTINGS_SECTIONS = \[' src/shadow/shadow_ui.js ||
  die "the on-device Global Settings list is gone from src/shadow/shadow_ui.js."
grep -q "createAction('Host Settings'" davebox/ui/ui_menu.mjs ||
  die "dAVEBOx's menu has no Host Settings row: the host settings would be unreachable."

[ "$fail" -eq 0 ] && echo "PASS: config_page_has_no_host_rows"
exit "$fail"
