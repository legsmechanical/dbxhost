#!/usr/bin/env bash
# The browser editor's "Launch quant" list sends the POSITION of the chosen
# label to the engine as launch_quant, and shows the engine's value by
# position too. So the labels must be in the engine's order: Now, 1/16, 1/8,
# 1/4, 1/2, 1 bar (QUANT_STEPS in dsp/seq8.c), the order the Move's own
# Launch row uses. The list used to run the other way round, so "1 bar" in the
# browser launched on the next 1/16 and "1/16" waited a whole bar.
#
# Checks each browser label against the step count the engine gives that
# position, and against the Move menu's label at the same position.
set -u
cd "$(dirname "$0")/.." || exit 2
command -v node >/dev/null 2>&1 || { echo "FAIL: node not found (test_web_launch_list_matches_engine)" >&2; exit 1; }
out="$(node - <<'JS'
const fs = require('fs');
const web = fs.readFileSync('web_ui_seq.js', 'utf8');
const menu = fs.readFileSync('ui/ui_menu.mjs', 'utf8');
const dsp = fs.readFileSync('dsp/seq8.c', 'utf8');
const list = (m) => m ? m[1].split(',').map((s) => s.trim().replace(/^["']|["']$/g, '')) : null;
const webList = list(web.match(/const QUANT=\[([^\]]*)\]/));
const a = menu.indexOf("createEnum('Launch'");
const menuList = a < 0 ? null : list(menu.slice(a, a + 600).match(/return \[([^\]]*)\]\[v\]/));
const sm = dsp.match(/QUANT_STEPS\[6\]\s*=\s*\{([^}]*)\}/);
const steps = sm ? sm[1].split(',').map((s) => +s.trim()) : null;
if (!webList || !menuList || !steps) { console.log('NOT FOUND: a Launch list moved — update this test'); process.exit(0); }
/* What a label promises, in sixteenth-note steps. "Off"/"Now" = at once,
 * which the engine runs as the next step. */
const means = (l) => { const k = l.toLowerCase().replace(/[ -]/g, '');
  return { off: 1, now: 1, '1/16': 1, '1/8': 2, '1/4': 4, '1/2': 8, '1bar': 16 }[k]; };
const same = (x, y) => { const n = (l) => l.toLowerCase().replace(/[ -]/g, '').replace(/^off$/, 'now'); return n(x) === n(y); };
const bad = [];
if (webList.length !== steps.length) bad.push('browser list has ' + webList.length + ' entries, engine has ' + steps.length);
webList.forEach((l, i) => {
  if (means(l) === undefined) bad.push('position ' + i + ': unknown label "' + l + '"');
  else if (means(l) !== steps[i]) bad.push('position ' + i + ': "' + l + '" means ' + means(l) + ' steps, engine runs ' + steps[i]);
  if (!same(l, menuList[i] || '')) bad.push('position ' + i + ': browser "' + l + '" vs the Move menu "' + menuList[i] + '"');
});
if (!/quant:g\[4\]\|0/.test(fs.readFileSync('web_ui_core.js', 'utf8'))) bad.push('the page no longer reads launch_quant by position (web_ui_core.js) — recheck this test');
console.log(bad.length ? bad.join('\n') : 'OK');
JS
)"
if [ "$out" != "OK" ]; then
    echo "FAIL: the browser editor's Launch list does not match the engine:" >&2
    echo "$out" >&2
    exit 1
fi
echo "PASS: the browser editor's Launch list is in the engine's order"
