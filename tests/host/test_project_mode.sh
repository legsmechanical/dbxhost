#!/usr/bin/env bash
# tests/host/test_project_mode.sh — a project runs with Move or without it:
# the tag, the verbs, and what launch.sh does with the answer.
#
# The rule that matters most is the default. A project with no tag, a torn tag
# or a word nobody defined opens with MOVE: every project older than the tag is
# in that state, and Move is the host that can open anything.
#
# The pad lookups need user xattrs, which macOS's python has not got: there the
# set-mode checks are skipped, and said to be.
set -u
cd "$(dirname "$0")/../.." || exit 2
export PYTHONDONTWRITEBYTECODE=1
CMD=standalone/scripts/project-cmd.sh
fail=0; ok(){ echo "  ok   — $1"; }; bad(){ echo "  FAIL — $1" >&2; fail=1; }
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
export DBX_DIR="$T/dbx" SETTINGS_JSON="$T/Settings.json"
export PROJECTS_DIR="$DBX_DIR/projects" LIBRARY_DIR="$DBX_DIR/sets/library"
A=11111111-aaaa-4bbb-8ccc-000000000001; B=22222222-aaaa-4bbb-8ccc-000000000002
SA=5107a000-0000-4000-8000-000000000000; SB=5107b000-0000-4000-8000-000000000001
mkdir -p "$LIBRARY_DIR"
for p in $A $B; do
    mkdir -p "$PROJECTS_DIR/$p/Move-Set-${p%%-*}" "$PROJECTS_DIR/$p/dAVEBOx~3"
    echo '{"tracks":[]}' > "$PROJECTS_DIR/$p/Move-Set-${p%%-*}/Song.abl"
done
ln -s "$PROJECTS_DIR/$A" "$LIBRARY_DIR/$SA"; ln -s "$PROJECTS_DIR/$B" "$LIBRARY_DIR/$SB"
TAG="$PROJECTS_DIR/$B/dAVEBOx~3/mode.txt"
boot() { printf '{"a":1,"currentSongIndex": %s,"b":2}\n' "$1" > "$SETTINGS_JSON"; sh "$CMD" host-mode; }
is() { [ "$2" = "$3" ] && ok "$1" || bad "$1: got '$2', want '$3'"; }

echo "host-mode, what the next start opens:"
is "no tag is Move" "$(boot 0)" "move $SA Move-Set-11111111"
echo native > "$TAG"
is "the tag is read, through the slot" "$(boot 1)" "native $SB Move-Set-22222222"
is "...and only for the project it belongs to" "$(boot 0)" "move $SA Move-Set-11111111"
for w in "" "Native" "native-ish" "off"; do
    printf '%s\n' "$w" > "$TAG"; is "a tag of '$w' is Move" "$(boot 1)" "move $SB Move-Set-22222222"
done
printf '\xff\xfe\n' > "$TAG"; is "a tag that is not text is Move" "$(boot 1)" "move $SB Move-Set-22222222"
echo native > "$TAG"
is "an index past the slots answers nothing" "$(boot 2)" ""
is "so does a negative one" "$(boot -1)" ""
rm -f "$SETTINGS_JSON"; is "so does a missing settings file" "$(sh "$CMD" host-mode)" ""
: > "$PROJECTS_DIR/$B/Move-Set-22222222/Song.abl"; is "so does a project whose song cannot be opened" "$(boot 1)" ""
echo '{"tracks":[]}' > "$PROJECTS_DIR/$B/Move-Set-22222222/Song.abl"
rm "$LIBRARY_DIR/$SB"; is "so does an empty slot" "$(boot 1)" ""
ln -s "$PROJECTS_DIR/$B" "$LIBRARY_DIR/$SB"

echo "list:"
sh "$CMD" list >/dev/null
is "every project says its mode" "$(python3 -c 'import json,sys
print(sorted((p["uuid"][:4], p["mode"]) for p in json.load(open(sys.argv[1]))["projects"]))' "$DBX_DIR/projects.json")" "[('1111', 'move'), ('2222', 'native')]"

echo "set-mode:"
if python3 -c 'import os,sys; os.setxattr(sys.argv[1], "user.dbx-pad", b"4")' "$PROJECTS_DIR/$A" 2>/dev/null; then
    sh "$CMD" set-mode 4 native >/dev/null
    is "sets it" "$(boot 0)" "native $SA Move-Set-11111111"
    is "in the one state folder the project has" "$(ls "$PROJECTS_DIR/$A" | tr '\n' ' ')" "Move-Set-11111111 dAVEBOx~3 "
    [ -z "$(find "$PROJECTS_DIR/$A" -name '*.tmp')" ] && ok "no temporary file left" || bad "tmp left"
    sh "$CMD" copy 4 5 >/dev/null 2>&1
    is "a copy keeps it" "$(cat "$PROJECTS_DIR"/*/dAVEBOx*/mode.txt | sort | uniq -c | tr -s ' ' | tr '\n' ' ')" " 3 native "
    sh "$CMD" set-mode 4 move >/dev/null
    is "sets it back" "$(boot 0)" "move $SA Move-Set-11111111"
    sh "$CMD" set-mode 9 native >/dev/null 2>&1 && bad "a pad with no project succeeded" || ok "a pad with no project is an error"
else
    echo "  note: no user xattrs here (macOS) — set-mode's pad lookup not exercised"
fi
sh "$CMD" set-mode 4 both >/dev/null 2>&1 && bad "accepted a third mode" || ok "a third mode is refused"
sh "$CMD" set-mode x native >/dev/null 2>&1 && bad "accepted a pad that is no number" || ok "a pad that is no number is refused"

echo "launch.sh:"
# The real lines, run with both hosts replaced.
L=standalone/scripts/launch.sh
start=$(grep -n '^    _host_mode="\$(' "$L" | cut -d: -f1)
[ -n "$start" ] || { bad "the host choice is not where this test looks for it"; exit 1; }
tail -n "+$start" "$L" | awk '{print} /^    fi$/{exit}' > "$T/choose"
grep -q 'env LD_PRELOAD=davebox-shim.so /opt/move/MoveOriginal$' "$T/choose" || bad "the extracted block is not the whole choice"
mkdir -p "$DBX_DIR/scripts" "$T/native"
printf '#!/bin/sh\necho "move [$LD_PRELOAD]" > "%s/ran"\n' "$T" > "$T/move"
printf '#!/bin/sh\necho "native [$LD_PRELOAD] $(cat "%s/move_loaded_set.txt")" > "%s/ran"\n' "$DBX_DIR" "$T" > "$T/native/MoveOriginal"
chmod +x "$T/move" "$T/native/MoveOriginal"
sed -e "s#/usr/lib/davebox-native/#$T/native/#g" -e "s#/opt/move/MoveOriginal#$T/move#g" \
    -e 's#LD_PRELOAD=davebox-shim.so#LD_PRELOAD= PRE=davebox-shim.so#g' "$T/choose" > "$T/run"
sed -i.bak 's/\$LD_PRELOAD/$PRE/' "$T/move" "$T/native/MoveOriginal"
choose() { rm -f "$T/ran" "$DBX_DIR/move_loaded_set.txt"; printf '#!/bin/sh\n[ "$1" = host-mode ] && echo "%s"\n' "$1" > "$DBX_DIR/scripts/project-cmd.sh"
           bash -c "set -u; ts() { :; }; DBX_DIR='$DBX_DIR'; . '$T/run'" > "$T/out" 2>&1; cat "$T/ran" 2>/dev/null; }
is "a Move project starts Move" "$(choose "move $SA Move-Set-1")" "move [davebox-shim.so]"
[ ! -e "$DBX_DIR/move_loaded_set.txt" ] && ok "and leaves saying what was loaded to Move" || bad "it answered for Move"
is "a native project starts the stand-in, which finds its project already named" \
   "$(choose "native $SB Move-Set-22222222-1")" "native [davebox-shim.so] 1 $SB Move-Set-22222222-1"
is "no answer starts Move" "$(choose "")" "move [davebox-shim.so]"
chmod -x "$T/native/MoveOriginal"
is "a native project with no stand-in installed starts Move" "$(choose "native $SB Move-Set-2")" "move [davebox-shim.so]"
grep -q "WARNING.*not installed" "$T/out" && ok "and the log says so" || bad "silent: $(cat "$T/out")"
[ ! -e "$DBX_DIR/move_loaded_set.txt" ] && ok "and Move is left to say what it loaded" || bad "it answered for Move"

[ $fail = 0 ] && echo "PASS: $(basename "$0")" || echo "FAIL: $(basename "$0")"
exit $fail
