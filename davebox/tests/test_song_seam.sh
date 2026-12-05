#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

# The engine reaches the song only through its declared seam,
# dsp/seq8_song_api.h.
#
#   1. Every song_*() the engine calls is declared in seq8_song_api.h, or is
#      the engine's own (defined in an engine file: song_carry_*).
#   2. No engine file reads or writes a song_t field (`->song.x`, `.song.x`):
#      a question the engine needs answered is a function in the seam.
#
# "The song" is seq8_song*.{c,h}, seq8_unroll.c, seq8_flatten.c and
# seq8_record.c; every other dsp/seq8*.{c,h} and dsp/setparam/*.c is the
# engine. Comments and string literals are not code and are not read.
#
# Why a test: everything is one compile unit (seq8.c #includes it all), so
# the compiler lets any file call any static function and touch any field.
# The seam exists only as long as something refuses the shortcut.

fails=0
ok()  { echo "  ok   $1"; }
bad() { echo "FAIL: $1" >&2; fails=$((fails+1)); }

scan() {   # $1 = a dsp/ tree; prints one line per breach, nothing when clean
    python3 -I - "$1" <<'PY'
import glob, os, re, sys
d = sys.argv[1]
SONG = re.compile(r'^(seq8_song[^/]*\.[ch]|seq8_unroll\.c|seq8_flatten\.c|seq8_record\.c)$')
def strip(src):
    src = re.sub(r'/\*.*?\*/', lambda m: '\n' * m.group(0).count('\n'), src, flags=re.S)
    src = re.sub(r'//[^\n]*', '', src)
    src = re.sub(r"'(\\.|[^'\\\n])*'", "''", src)
    return re.sub(r'"(\\.|[^"\\\n])*"', '""', src)
api_path = os.path.join(d, 'seq8_song_api.h')
if not os.path.exists(api_path):
    print('dsp/seq8_song_api.h is missing'); sys.exit(0)
api = set(re.findall(r'^static[^;{(]*\b(song_\w+)\s*\(', strip(open(api_path).read()), flags=re.M))
if not api:
    print('seq8_song_api.h declares nothing (the scan reads no names from it)'); sys.exit(0)
engine = [f for f in sorted(glob.glob(os.path.join(d, 'seq8*.[ch]')) + glob.glob(os.path.join(d, 'setparam', '*.c')))
          if not SONG.match(os.path.basename(f))]
if len(engine) < 10:
    print(f'only {len(engine)} engine files found (the glob is wrong)'); sys.exit(0)
srcs = {f: strip(open(f).read()) for f in engine}
own = set()
for s in srcs.values():
    own |= set(re.findall(r'^static[^;{(]*\b(song_\w+)\s*\([^;{]*\)\s*\{', s, flags=re.M))
calls = 0
for f, s in srcs.items():
    rel = os.path.relpath(f, d)
    for i, line in enumerate(s.split('\n'), 1):
        for n in re.findall(r'\b(song_\w+)\s*\(', line):
            calls += 1
            if n not in api and n not in own:
                print(f'dsp/{rel}:{i}: calls {n}(), which is not in seq8_song_api.h')
        if re.search(r'(->|\.)song\.\w', line):
            print(f'dsp/{rel}:{i}: reads a song field: {line.strip()}')
if calls == 0:
    print('found no song_*() call in the engine at all (the scan reads nothing)')
PY
}

out=$(scan dsp)
if [ -z "$out" ]; then
    ok "the engine calls the song only through seq8_song_api.h, and reads no song field"
else
    bad "the engine goes around the song's seam:"
    echo "$out" >&2
fi

# Positive controls: plant each kind of breach in a copy of dsp/ and require
# the SAME scan to report it, or a clean result above means nothing.
ctl=$(mktemp -d)
trap 'rm -rf "$ctl"' EXIT
plant() {   # $1 = what, $2 = file under dsp/, $3 = the line to append
    rm -rf "$ctl/dsp"; cp -R dsp "$ctl/dsp"
    printf '%s\n' "$3" >> "$ctl/dsp/$2"
    if scan "$ctl/dsp" | grep -q "$2"; then ok "control: the scan reports $1"
    else bad "control: the scan cannot see $1 — this pin proves nothing"; fi
}
plant "a call to a song internal" seq8_render.c \
    'static void planted(seq8_instance_t *inst) { song_rg_set(&inst->song, 0, 0, 0); }'
plant "a song field read" setparam/sp_track_clip.c \
    'static int planted(seq8_instance_t *inst) { return (int)inst->song.gen; }'
plant "a song internal the engine declares for itself" seq8_state.c \
    'static void song_planted(seq8_instance_t *inst); static void planted(seq8_instance_t *i) { song_planted(i); }'
# ...and one it must NOT report: the same call inside a comment
rm -rf "$ctl/dsp"; cp -R dsp "$ctl/dsp"
printf '%s\n' '/* song_rg_set(&inst->song, 0, 0, 0); inst->song.gen */' >> "$ctl/dsp/seq8_render.c"
if [ -z "$(scan "$ctl/dsp")" ]; then ok "control: a comment naming a song internal is not a call"
else bad "control: the scan reads comments as code"; fi

[ "$fails" -eq 0 ] && echo "PASS: test_song_seam" || { echo "FAIL: test_song_seam ($fails)"; exit 1; }
