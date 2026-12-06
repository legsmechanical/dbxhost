#!/usr/bin/env bash
set -uo pipefail
cd "$(dirname "$0")/.."

# The rest of the UI reaches Song mode only through its front, ui/ui_song.mjs.
#
#   1. A general UI file (ui/ui.js and every ui/*.mjs not named ui_song*)
#      imports the song only from ./ui_song.mjs, or from the two stand-alone
#      song files it owns a hook of (./ui_song_bake.mjs, ./ui_song_frame.mjs).
#   2. It reads no song state of its own: of S's song fields it names only
#      the two world flags, S.songView and S.songClipEd. A question it needs
#      answered is a function on the front.
#
# Read by a parser (acorn), so a comment or a string naming a song internal is
# not code. Why a test: esbuild bundles any module into any other and lets any
# file read any S field, so the seam exists only as long as something refuses
# the shortcut.

command -v node >/dev/null 2>&1 || { echo "FAIL: node not found (test_song_ui_seam)"; exit 1; }
fails=0
ok()  { echo "  ok   $1"; }
bad() { echo "FAIL: $1" >&2; fails=$((fails+1)); }

scan() {   # $1 = a ui/ tree; prints one line per breach, nothing when clean
    node --input-type=module - "$1" <<'JS'
import fs from 'fs';
import path from 'path';
import { createRequire } from 'module';
const require = createRequire(path.resolve('package.json'));
const acorn = require('acorn');
const dir = process.argv[2];
const FRONT = new Set(['./ui_song.mjs', './ui_song_bake.mjs', './ui_song_frame.mjs']);
const FLAGS = new Set(['songView', 'songClipEd']);
const files = fs.readdirSync(dir).filter((f) => (f === 'ui.js' || /^ui_.*\.mjs$/.test(f)) && !/^ui_song/.test(f));
if (files.length < 20) { console.log(`only ${files.length} general files found (the glob is wrong)`); process.exit(0); }
let flagReads = 0, frontImports = 0;
for (const f of files.sort()) {
    const src = fs.readFileSync(path.join(dir, f), 'utf8');
    let ast;
    try { ast = acorn.parse(src, { ecmaVersion: 2022, sourceType: 'module', locations: true }); }
    catch (e) { console.log(`ui/${f}: does not parse: ${e.message}`); continue; }
    for (const st of ast.body) {
        if (st.type !== 'ImportDeclaration' && !(st.type === 'ExportNamedDeclaration' && st.source)) continue;
        const from = st.source.value;
        if (!/ui_song/.test(from)) continue;
        if (FRONT.has(from)) frontImports++;
        else console.log(`ui/${f}:${st.loc.start.line}: imports ${from}, not the song's front`);
    }
    const walk = (n) => {
        if (!n || typeof n.type !== 'string') return;
        if (n.type === 'MemberExpression' && !n.computed && n.object.type === 'Identifier' && n.object.name === 'S'
            && n.property.type === 'Identifier' && /^song([A-Z]|$)/.test(n.property.name)) {
            if (FLAGS.has(n.property.name)) flagReads++;
            else console.log(`ui/${f}:${n.loc.start.line}: names song state S.${n.property.name}`);
        }
        for (const k in n) {
            if (k === 'loc') continue;
            const v = n[k];
            if (Array.isArray(v)) v.forEach(walk);
            else if (v && typeof v.type === 'string') walk(v);
        }
    };
    walk(ast);
}
if (!frontImports) console.log('found no import of the song front at all (the scan reads nothing)');
if (!flagReads) console.log('found no S.songView / S.songClipEd at all (the scan reads nothing)');
JS
}

out=$(scan ui)
if [ -z "$out" ]; then
    ok "the general UI files reach the song only through ui_song.mjs, and read only its two world flags"
else
    bad "the UI goes around the song's front:"
    echo "$out" >&2
fi

# Positive controls: plant each kind of breach in a copy of ui/ and require
# the SAME scan to report it, or a clean result above means nothing. (-L: the
# copy is of the files, so a ui/ that is a link is never written through.)
ctl=$(mktemp -d)
trap 'rm -rf "$ctl"' EXIT
plant() {   # $1 = what, $2 = file under ui/, $3 = the line to append
    rm -rf "$ctl/ui"; cp -RL ui "$ctl/ui"
    printf '%s\n' "$3" >> "$ctl/ui/$2"
    if scan "$ctl/ui" | grep -q "$2"; then ok "control: the scan reports $1"
    else bad "control: the scan cannot see $1 — this pin proves nothing"; fi
}
plant "an import of a song part, past the front" ui_tick.mjs \
    "import { songReread } from './ui_song_model.mjs';"
plant "a re-export of a song part" ui_leds.mjs \
    "export { songReread } from './ui_song_model.mjs';"
plant "a read of the song's own state" ui_render.mjs \
    'export function planted() { return S.songHeld; }'
plant "a read of the song mirror" ui_automation.mjs \
    'export function planted() { return S.song.rec; }'
# ...and one it must NOT report: the same read inside a comment and a string
rm -rf "$ctl/ui"; cp -RL ui "$ctl/ui"
printf '%s\n' "/* S.songHeld, import { x } from './ui_song_model.mjs' */ export const planted = 'S.song.rec';" >> "$ctl/ui/ui_render.mjs"
if [ "$(scan "$ctl/ui")" = "$out" ]; then ok "control: a comment or string naming song state is not code"
else bad "control: the scan reads comments or strings as code"; fi

[ "$fails" -eq 0 ] && echo "PASS: test_song_ui_seam" || { echo "FAIL: test_song_ui_seam ($fails)"; exit 1; }
