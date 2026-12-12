#!/usr/bin/env bash
# host_patch_modules(index): what a saved patch loads where. The real function
# is lifted out of shadow_ui.js and run over saved files in their real shape.
set -euo pipefail
cd "$(dirname "$0")/../.."
command -v node >/dev/null || { echo "FAIL: node not found" >&2; exit 1; }
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
fn=$(awk '/^globalThis.host_patch_modules = /,/^};/' src/shadow/shadow_ui.js)
[ -n "$fn" ] || { echo "FAIL: host_patch_modules not found" >&2; exit 1; }
{
cat <<'J'
import assert from 'node:assert';
const files = {
  'a.json': JSON.stringify({ name: 'A', chain: { synth: { module: 'plank', config: { state: { synth: { module: 'no' } } } },
     audio_fx: [{ type: 'plank-amp' }, { type: 'nam' }], midi_fx: [{ type: 'plank-player' }] } }),
  'b.json': JSON.stringify({ name: 'B', chain: { synth: null, audio_fx: [{ type: 'verb', slot: 2 }, { type: 'nam', slot: 0 }] } }),
  'c.json': '{ broken',
};
const PATCH_DIR = '/p';
const std = { loadFile: (p) => files[p.slice(3)] ?? null };
const patches = [{ name: '[New Slot Preset]', file: null }, { name: 'A', file: 'a.json' }, { name: 'B', file: 'b.json' },
                 { name: 'C', file: 'c.json' }, { name: 'D', file: 'gone.json' }];
const loadPatchList = () => {};
J
printf '%s\n' "$fn"
cat <<'J'
const f = globalThis.host_patch_modules;
assert.deepEqual(f(0), { synth: 'plank', midi_fx1: 'plank-player', fx1: 'plank-amp', fx2: 'nam' }, 'a file without positions');
assert.deepEqual(f(1), { fx1: 'nam', fx3: 'verb' }, 'saved positions');
for (const i of [2, 3, 9, -1]) assert.equal(f(i), null, 'unreadable or absent: ' + i);
console.log('PASS: host_patch_modules names what each position loads, and null when it cannot tell');
J
} > "$work/t.mjs"
node "$work/t.mjs"
