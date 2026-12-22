#!/usr/bin/env bash
set -euo pipefail

# Saved project templates (project-cmd.sh template-set / template-clear, and
# new-at from a template; standalone/scripts/project_template.py).
#
# A template is a SEPARATE COPY of a project's setup: its settings, its
# instruments and effects, its track settings — no clips, no notes, no
# automation, every sequencer bank at its default. It must outlive its source,
# and a module the template uses that this device does not have leaves that
# slot empty and is named, never a failed New.

cd "$(dirname "$0")/../.."
export PYTHONDONTWRITEBYTECODE=1
CMD=standalone/scripts/project-cmd.sh
fails=0
# The project a New just made: the one folder that was not there before
# (the pad index is an xattr, which the native macOS run cannot read back).
newest() { python3 - "$PROJECTS_DIR" "$1" <<'PY'
import os, sys
seen = set(open(sys.argv[2]).read().split()) if os.path.exists(sys.argv[2]) else set()
now = sorted(d for d in os.listdir(sys.argv[1]) if not d.startswith("."))
new = [d for d in now if d not in seen]
open(sys.argv[2], "w").write("\n".join(now))
assert len(new) == 1, new
print(new[0])
PY
}
check() { local d="$1"; shift; if "$@"; then echo "  ok   $d"; else echo "  FAIL $d" >&2; fails=1; fi; }
py() { local d="$1"; shift; if python3 - "$@"; then echo "  ok   $d"; else echo "  FAIL $d" >&2; fails=1; fi; }

T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
export DBX_DIR="$T/dbx" PROJECTS_DIR="$T/projects" SETTINGS_JSON="$T/Settings.json"
export LIBRARY_DIR="$T/library"
mkdir -p "$PROJECTS_DIR" "$LIBRARY_DIR" "$DBX_DIR/sets/template/Project 1"
printf '{"currentSongIndex": 0}\n' > "$SETTINGS_JSON"
python3 standalone/scripts/make-template.py "$DBX_DIR/sets/template/Project 1/Song.abl" >/dev/null

echo "test_saved_project_template"

# ---- the source project: settings, sequences, chains, snapshots -------------
U1=11111111-aaaa-4bbb-8ccc-000000000001
P1="$PROJECTS_DIR/$U1"
mkdir -p "$P1/Move-Set-11111111" "$P1/dAVEBOx/host" "$P1/dAVEBOx/snapshots/0"
python3 - "$DBX_DIR/sets/template/Project 1/Song.abl" "$P1/Move-Set-11111111/Song.abl" <<'PY'
import json, sys
s = json.load(open(sys.argv[1]))
s["tracks"][0]["clipSlots"][0]["clip"] = {"notes": [1, 2, 3], "fixture": "a clip"}
s["tracks"][1]["devices"] = [{"kind": "fixture-instrument"}]
json.dump(s, open(sys.argv[2], "w"))
PY
python3 - "$P1/dAVEBOx/seq8sa-state.json" <<'PY'
import json, sys
st = {"v": 36, "playing": 1, "t0_ac": 3, "t0_wr": 1,
      # project settings
      "key": 4, "scale": 2, "lq": 1, "bpm": 97.5, "saw": 0, "mic": 1, "metro_on": 1,
      "metro_vol": 60, "_swa": 30, "_swr": 1, "_cf": 1, "_cs": 1, "iq": 5,
      # the groove and input quantize (kept since 2026-11-21)
      "_gk": 2, "_ga": 60, "_gt": 90, "_gq": 10, "_gr": 5, "_gv": 20,
      "_gtab": "24 16 0 100 3 90", "_gn": "Swing Feel",
      "t0_goa": 30, "t2_got": 40, "t4_gov": 15, "t5_gor": 7, "t3diq": 4,
      "cndt": 7,
      # track config
      "t0_ch": 9, "t0_rt": 0, "t0_pm": 1, "t0_tr": -3, "t0_tvo": 90, "t0_lp": 0,
      "t4_ch": 2, "t4_rt": 2, "t4_mt": 1,
      # banks (must NOT survive)
      "t0_tast": 3, "t0c0_nfoc": 2, "t1c0_arst": 4, "t0c0_dp0": 5,
      # sequences (must NOT survive)
      "t1c0_len": 64, "t1c0_n": "0:60:100:24;", "t1c2_n": "0:62:100:24;",
      "t0c0l2_len": 32, "t0c0_lg": "32:0:24", "pa": [1, 2], "t1c0at0": "x",
      "mute": 3, "solo": 1, "sn0_x": 1,
      # clip A's program (MIDI track 4) and a custom kit map (drum track 0)
      "t4c0_pg": 12, "t4c0_bm": 1, "t4c0_bl": 3, "t4c5_pg": 99,
      "t0c0l0_mn": 60, "t0c0l1_g": "16:0:24:61:0:0", "t0c0l2_mn": 38,
      # (a lane note saved per TRACK wins over clip A's)
      "t0l5mn": 70, "t0c0l5_mn": 72}
json.dump(st, open(sys.argv[1], "w"))
PY
echo 'Source Project' > "$P1/dAVEBOx/name.txt"
echo '{"key":1,"scale":1}' > "$P1/dAVEBOx/new-project.json"
echo '{"snap":1}' > "$P1/dAVEBOx/snapshots/0/davebox.json"
echo '{"v":9,"snap":1}' > "$P1/dAVEBOx/seq8sa-snap-1-state.json"
cat > "$P1/dAVEBOx/host/slot_0.json" <<'J'
{"name": "Lead", "version": 1, "chain": {"synth": {"module": "obxd", "config": {"state": "abc"}},
 "audio_fx": [{"module": "freeverb"}], "knob_mappings": [{"target": "synth"}]}}
J
cat > "$P1/dAVEBOx/host/slot_1.json" <<'J'
{"name": "Gone", "version": 1, "chain": {"synth": {"module": "notonthisdevice"}}}
J
# ⚠ The chain names a MIDI or audio effect in "type" (chain_patch.c), not
# "module" — the form a real slot file has. Instrument here, effects gone.
cat > "$P1/dAVEBOx/host/slot_2.json" <<'J'
{"name": "FX", "version": 1, "chain": {"synth": {"module": "obxd"},
 "midi_fx": [{"type": "gonearp", "params": {}}], "audio_fx": [{"type": "gonefx", "params": {}}]}}
J
echo '{"id": "tapedelay", "path": "/x/dsp.so"}' > "$P1/dAVEBOx/host/master_fx_0.json"
cat > "$P1/dAVEBOx/host/shadow_chain_config.json" <<'J'
{"slots": [{"name": "Lead", "channel": 1, "volume": 0.7, "muted": 1, "soloed": 1},
           {"name": "", "channel": 2, "volume": 1.0, "muted": 0, "soloed": 1}]}
J
echo '{"strips": [{"volume": 0.5, "muted": 1, "soloed": 1}]}' > "$P1/dAVEBOx/host/move_fx_meta.json"
# The module's template sidecar (ui_persistence templateSidecar writes it).
UI="$DBX_DIR/templates-incoming-ui.json"
mkdir -p "$DBX_DIR"
echo '{"v": 9, "am": [1,0,0,0,0,0,0,0], "at": 0}' > "$UI"

# ---- take it ----------------------------------------------------------------
SRC_SUM_BEFORE="$(cd "$P1" && find . -type f -exec shasum {} \; | sort | shasum)"
sh "$CMD" template-set default "$U1" "$UI" seq8sa >/dev/null
TD="$DBX_DIR/templates/default"
check "template-set: the template exists" test -f "$TD/Song.abl"
check "template-set: the source project is untouched (hash)" \
    test "$SRC_SUM_BEFORE" = "$(cd "$P1" && find . -type f -exec shasum {} \; | sort | shasum)"
py "the DSP state is the whitelist exactly (+ clip A's program and kit map on every clip)" "$TD/state.json" <<'PY'
import json, sys
st = json.load(open(sys.argv[1]))
want = {"v": 37, "key": 4, "scale": 2, "lq": 1, "bpm": 97.5, "saw": 0, "mic": 1, "metro_on": 1,
        "metro_vol": 60, "_swa": 30, "_swr": 1, "_cf": 1, "_cs": 1, "cndt": 7,
        "iq": 5, "_gk": 2, "_ga": 60, "_gt": 90, "_gq": 10, "_gr": 5, "_gv": 20,
        "_gtab": "24 16 0 100 3 90", "_gn": "Swing Feel",
        "t0_goa": 30, "t2_got": 40, "t4_gov": 15, "t5_gor": 7, "t3diq": 4,
        "t0_ch": 9, "t0_rt": 0, "t0_pm": 1, "t0_tr": -3, "t0_tvo": 90, "t0_lp": 0,
        "t4_ch": 2, "t4_rt": 2, "t4_mt": 1}
for c in range(16):
    want["t4c%d_pg" % c] = 12; want["t4c%d_bm" % c] = 1; want["t4c%d_bl" % c] = 3
    want["t0c%dl0_mn" % c] = 60; want["t0c%dl1_mn" % c] = 61; want["t0c%dl5_mn" % c] = 70
want["t0l0mn"] = 60; want["t0l1mn"] = 61; want["t0l5mn"] = 70
assert st == want, "extra %s / missing %s / differ %s" % (
    sorted(set(st) - set(want)), sorted(set(want) - set(st)),
    sorted(k for k in st if k in want and st[k] != want[k]))
PY
py "the song keeps its instruments and loses every clip" "$TD/Song.abl" <<'PY'
import json, sys
s = json.load(open(sys.argv[1]))
assert all(cs.get("clip") is None for t in s["tracks"] for cs in t.get("clipSlots") or [])
assert s["tracks"][1]["devices"] == [{"kind": "fixture-instrument"}]
PY
py "the chains come along; mute and solo are off" "$TD/host" <<'PY'
import json, os, sys
h = sys.argv[1]
assert json.load(open(os.path.join(h, "slot_0.json")))["chain"]["synth"]["module"] == "obxd"
cfg = json.load(open(os.path.join(h, "shadow_chain_config.json")))
assert [ (s["muted"], s["soloed"]) for s in cfg["slots"] ] == [(0, 0), (0, 0)], cfg
assert cfg["slots"][0]["volume"] == 0.7
m = json.load(open(os.path.join(h, "move_fx_meta.json")))
assert m["strips"][0]["muted"] == 0 and m["strips"][0]["soloed"] == 0 and m["strips"][0]["volume"] == 0.5
for n in ["slot_3.json", "send_fx_b_3.json", "move_fx_3_3.json", "master_fx_3.json"]:
    assert open(os.path.join(h, n)).read() == "{}\n", n
PY
check "the module's sidecar is the template's" python3 -c "import json,sys; assert json.load(open(sys.argv[1]))['am'][0] == 1" "$TD/ui.json"
check "no snapshots, name or new-project seed in the template" \
    test -z "$(find "$TD" -name 'snapshots' -o -name 'name.txt' -o -name 'new-project.json' -o -name '*snap*')"
py "projects.json lists the template, named after its source" "$DBX_DIR/projects.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
assert d["templates"] == [{"id": "default", "name": "Template", "source_name": "Source Project", "mode": "move"}], d["templates"]
PY

# ---- it outlives its source ------------------------------------------------
rm -rf "$P1"
newest "$T/seen" >/dev/null 2>&1 || true
printf 'obxd\nfreeverb\ntapedelay\n' > "$T/have.txt"
DBX_TEMPLATE=default DBX_STATE_PREFIX=seq8sa DBX_HAVE_MODULES="$T/have.txt" DBX_MISSING_OUT="$T/missing.json" \
    sh "$CMD" new-at 3 >"$T/new3.log" 2>&1 || { cat "$T/new3.log"; exit 1; }
NEWP="$(newest "$T/seen")"
N="$PROJECTS_DIR/$NEWP"
NS="$(python3 -c "import sys; sys.path.insert(0,'standalone/scripts'); import state_subdir as ss; print(ss.state_subdir(sys.argv[1]))" "$N")"
check "new from template, source deleted: the state is the template's" cmp -s "$TD/state.json" "$N/$NS/seq8sa-state.json"
check "…and the sidecar" cmp -s "$TD/ui.json" "$N/$NS/seq8sa-ui-state.json"
check "…and the chains" cmp -s "$TD/host/slot_0.json" "$N/$NS/host/slot_0.json"
check "…and the song (no clips)" cmp -s "$TD/Song.abl" "$N/$(python3 -c "import sys; sys.path.insert(0,'standalone/scripts'); import state_subdir as ss; print(ss.song_folder(sys.argv[1]))" "$N")/Song.abl"
check "no random key/instruments from New's dice" test ! -e "$N/$NS/new-project.json"
# Born with a random two-word name (project_name.py), never the template's.
check "it is named as a new project" sh -c 'grep -Eq "^[A-Z][a-z]+ [A-Z][a-z]+$" "$1"' _ "$N/$NS/name.txt"
check "a module this device lacks: that slot starts empty" test "$(cat "$N/$NS/host/slot_1.json")" = "{}"
check "…and is named" python3 -c "import json,sys; assert json.load(open(sys.argv[1]))['missing'] == ['notonthisdevice', 'gonearp', 'gonefx']" "$T/missing.json"
check "a MIDI / audio effect this device lacks (named in \"type\"): that slot starts empty too" test "$(cat "$N/$NS/host/slot_2.json")" = "{}"
check "…and the template itself still has it (it is the device that lacks it)" grep -q notonthisdevice "$TD/host/slot_1.json"

# ---- a template that cannot be used: a blank project, never no project ------
cp "$TD/Song.abl" "$T/song.bak"; echo 'not json' > "$TD/Song.abl"
DBX_TEMPLATE=default DBX_STATE_PREFIX=seq8sa sh "$CMD" new-at 5 >/dev/null 2>&1
NB="$(newest "$T/seen")"
check "a broken template: the project is born blank (the random-key seed is there)" \
    test -n "$(find "$PROJECTS_DIR/$NB" -name new-project.json)"
cp "$T/song.bak" "$TD/Song.abl"

# ---- another format: that half is skipped -----------------------------------
python3 -c "import json,sys; p=sys.argv[1]; d=json.load(open(p)); d['v']=39; json.dump(d,open(p,'w'))" "$TD/state.json"
DBX_TEMPLATE=default DBX_STATE_PREFIX=seq8sa sh "$CMD" new-at 6 >/dev/null
NV="$(newest "$T/seen")"
check "a template state of a newer version is not written (the DSP would refuse it)" \
    test -z "$(find "$PROJECTS_DIR/$NV" -name 'seq8sa-state.json')"
check "…while the chains still come along" test -n "$(find "$PROJECTS_DIR/$NV" -path '*host/slot_0.json')"

# ---- a swap in flight is never listed ---------------------------------------
mkdir -p "$DBX_DIR/templates/.default.tmp"
cp "$TD/Song.abl" "$TD/meta.json" "$DBX_DIR/templates/.default.tmp/"
sh "$CMD" list >/dev/null
check "a half-written template (.<id>.tmp) is not listed" \
    python3 -c "import json,sys; assert [t['id'] for t in json.load(open(sys.argv[1]))['templates']] == ['default']" "$DBX_DIR/projects.json"
rm -rf "$DBX_DIR/templates/.default.tmp"

# ---- taken from a project saved in another format: no state half ------------
U2=22222222-aaaa-4bbb-8ccc-000000000002
mkdir -p "$PROJECTS_DIR/$U2/Move-Set-22222222" "$PROJECTS_DIR/$U2/dAVEBOx"
cp "$DBX_DIR/sets/template/Project 1/Song.abl" "$PROJECTS_DIR/$U2/Move-Set-22222222/Song.abl"
echo '{"v":35,"bpm":80,"t1c0_n":"0:60:100:24;"}' > "$PROJECTS_DIR/$U2/dAVEBOx/seq8sa-state.json"
sh "$CMD" template-set default "$U2" "$UI" seq8sa >/dev/null
check "a source state of another version gives a template with no state (never a stale one)" test ! -e "$TD/state.json"
sh "$CMD" list >/dev/null; newest "$T/seen" >/dev/null

# ---- several named templates (Save as Template..., the Templates screen) ----
sh "$CMD" template-set tzed "$U2" "$UI" seq8sa "Zed Kit" >/dev/null
sh "$CMD" template-set talpha "$U2" "$UI" seq8sa "Josh's  Alpha" >/dev/null
check "two named templates sit beside the old one" test -f "$DBX_DIR/templates/tzed/Song.abl" -a -f "$DBX_DIR/templates/talpha/Song.abl" -a -f "$TD/Song.abl"
py "projects.json lists all three by name (spaces folded, quotes kept); the old one is still \"Template\"" "$DBX_DIR/projects.json" <<'PY'
import json, sys
t = json.load(open(sys.argv[1]))["templates"]
assert [(x["id"], x["name"]) for x in t] == [("talpha", "Josh's Alpha"), ("default", "Template"), ("tzed", "Zed Kit")], t
PY
hash_but_meta() { (cd "$1" && find . -type f ! -name meta.json | sort | xargs cksum); }
hash_but_meta "$DBX_DIR/templates/tzed" > "$T/tzed.before"
sh "$CMD" template-rename tzed "Beta Kit" >/dev/null
check "template-rename changes the name" python3 -c "import json,sys; assert json.load(open(sys.argv[1]))['name'] == 'Beta Kit'" "$DBX_DIR/templates/tzed/meta.json"
check "…and nothing else in the template (hash)" sh -c 'cmp -s "$1" "$2"' _ "$T/tzed.before" "$(hash_but_meta "$DBX_DIR/templates/tzed" > "$T/tzed.after"; echo "$T/tzed.after")"
check "…and projects.json follows" python3 -c "import json,sys; assert [x['name'] for x in json.load(open(sys.argv[1]))['templates']] == ['Beta Kit', \"Josh's Alpha\", 'Template']" "$DBX_DIR/projects.json"
check "an empty name is refused" sh -c '! sh "$1" template-rename tzed "  " >/dev/null 2>&1' _ "$CMD"
check "a bad id is refused" sh -c '! sh "$1" template-rename "../x" "N" >/dev/null 2>&1' _ "$CMD"
sh "$CMD" template-set tzed "$U2" "$UI" seq8sa >/dev/null
check "a replace (no name) keeps the template's name" python3 -c "import json,sys; assert json.load(open(sys.argv[1]))['name'] == 'Beta Kit'" "$DBX_DIR/templates/tzed/meta.json"
python3 -c "import json,sys; p=sys.argv[1]; d=json.load(open(p)); d['pick_marker']='tzed'; json.dump(d,open(p,'w'))" "$DBX_DIR/templates/tzed/ui.json"
DBX_TEMPLATE=tzed DBX_STATE_PREFIX=seq8sa sh "$CMD" new-at 9 >/dev/null
NZ="$(newest "$T/seen")"
check "New with DBX_TEMPLATE=<id> takes THAT template" test -n "$(grep -rl pick_marker "$PROJECTS_DIR/$NZ" --include='seq8sa-ui-state.json')"
sh "$CMD" template-clear tzed >/dev/null; sh "$CMD" template-clear talpha >/dev/null
check "clearing one leaves the others" python3 -c "import json,sys; assert [x['id'] for x in json.load(open(sys.argv[1]))['templates']] == ['default']" "$DBX_DIR/projects.json"

# ---- clear it: New is blank again -------------------------------------------
sh "$CMD" template-clear default >/dev/null
check "template-clear removes it" test ! -e "$TD"
check "…and projects.json lists none" python3 -c "import json,sys; assert json.load(open(sys.argv[1]))['templates'] == []" "$DBX_DIR/projects.json"
DBX_TEMPLATE=default DBX_STATE_PREFIX=seq8sa sh "$CMD" new-at 7 >/dev/null 2>&1
NC="$(newest "$T/seen")"
check "after a clear, New is blank again (random-key seed)" test -n "$(find "$PROJECTS_DIR/$NC" -name new-project.json)"
sh "$CMD" new-at 8 >/dev/null
N8="$(newest "$T/seen")"
check "without DBX_TEMPLATE, New is today's New" test -n "$(find "$PROJECTS_DIR/$N8" -name new-project.json)"

# ---- the formats are pinned to the writers ----------------------------------
py "STATE_V is the DSP serializer's version; SIDECAR_V is writeSidecar's" <<'PY'
import re, sys
sys.path.insert(0, "standalone/scripts")
import project_template as pt
dsp = open("davebox/dsp/seq8_state.c").read()
assert 'const int v38 = state_needs_v38(inst);' in dsp and 'v38 ? SEQ8_STATE_V_SONG : SEQ8_STATE_V, inst->playing' in dsp
core = open("davebox/dsp/seq8.c").read()
m = re.search(r'#define SEQ8_STATE_V (\d+)', core)
assert m and int(m.group(1)) == pt.STATE_V, (m and m.group(1), pt.STATE_V)
m = re.search(r'#define SEQ8_STATE_V_SONG (\d+)', core)
assert m and int(m.group(1)) == pt.STATE_V_SONG, (m and m.group(1), pt.STATE_V_SONG)
gate = re.search(r'if \(sv != (\d+) && sv != SEQ8_STATE_V && sv != SEQ8_STATE_V_SONG\)', dsp)
assert gate and tuple(sorted({int(gate.group(1)), pt.STATE_V, pt.STATE_V_SONG})) == tuple(pt.STATE_V_READS), (gate and gate.group(1), pt.STATE_V_READS)
ui = open("davebox/ui/ui_constants.mjs").read()
assert re.search(r'STATE_VERSION\s*=\s*%d;' % pt.STATE_V_SONG, ui)
# a project with a song makes a real template, written in the format with no song
t = pt.filter_state({"v": pt.STATE_V_SONG, "t0_pm": 0, "song_0": "0:1:0:x", "t0c0_notes": "x"})
assert t and t["v"] == pt.STATE_V and not any(k.startswith("song") for k in t), t
assert 'STATE_VERSIONS_READ = [%s];' % ', '.join(map(str, pt.STATE_V_READS)) in ui
js = open("davebox/ui/ui_persistence.mjs").read()
m = re.search(r"return \{\s*v: (\d+), at:", js)
assert m and int(m.group(1)) == pt.SIDECAR_V, (m and m.group(1), pt.SIDECAR_V)
PY

# ---- a project that runs without Move, and its templates --------------------
# A template starts projects of its own mode and no other. The tags are read
# as project_mode.py reads them.
mode_of() { python3 -c "import sys; sys.path.insert(0, 'standalone/scripts')
import project_mode as pm; print(pm.mode_of(sys.argv[1]))" "$PROJECTS_DIR/$1"; }
new() { newest "$T/seen" >/dev/null 2>&1 || true; env "$@" sh "$CMD" new-at "$PAD" >"$T/new.log" 2>&1 || true; N="$(newest "$T/seen" 2>/dev/null)" || N=""; }
PAD=20; new A=1; check "New makes a Move project, with no tag" test "$(mode_of "$N") $(ls "$PROJECTS_DIR/$N"/dAVEBOx*/mode.txt 2>/dev/null)" = "move "
PAD=21; new DBX_MODE=native; NAT="$N"
check "DBX_MODE=native makes one that runs without Move" test "$(mode_of "$N")" = native
check "...with a song and one state folder, as every project has" test "$(ls "$PROJECTS_DIR/$N" | wc -l | tr -d ' ')" = 2
check "...listed as native" grep -q "\"uuid\": \"$N\"[^}]*\"mode\": \"native\"" "$DBX_DIR/projects.json"
PAD=22; new DBX_MODE=both; check "a third mode makes nothing" test -z "$N"
echo '{"v": 9, "at": 0}' > "$UI"
sh "$CMD" template-set tnat "$NAT" "$UI" seq8sa "Native one" >/dev/null
sh "$CMD" template-set tmov "$U1" "$UI" seq8sa "Move one" >/dev/null 2>&1 || sh "$CMD" template-set tmov "$(ls "$PROJECTS_DIR" | grep -v "$NAT" | sed -n 1p)" "$UI" seq8sa "Move one" >/dev/null
python3 - "$DBX_DIR/templates/tmov/meta.json" <<'PY'
import json, sys
m = json.load(open(sys.argv[1])); assert m.pop("mode") == "move"; json.dump(m, open(sys.argv[1], "w"))   # as one saved before modes
PY
sh "$CMD" list >/dev/null
py "each template is listed with its mode; one saved before modes is Move's" "$DBX_DIR/projects.json" <<'PY'
import json, sys
got = {t["id"]: t["mode"] for t in json.load(open(sys.argv[1]))["templates"]}
assert got["tnat"] == "native" and got["tmov"] == "move", got
PY
rm -f "$PROJECTS_DIR/$NAT"/dAVEBOx*/seq8sa-ui-state.json
PAD=23; new DBX_MODE=native DBX_TEMPLATE=tnat DBX_STATE_PREFIX=seq8sa
check "a native project from a native template" test "$(mode_of "$N") $(ls "$PROJECTS_DIR/$N"/dAVEBOx*/seq8sa-ui-state.json 2>/dev/null | wc -l | tr -d ' ')" = "native 1"
PAD=24; new DBX_TEMPLATE=tnat DBX_STATE_PREFIX=seq8sa
check "a template of the other mode is not used: blank, and Move's" test "$(mode_of "$N") $(ls "$PROJECTS_DIR/$N"/dAVEBOx*/seq8sa-ui-state.json 2>/dev/null | wc -l | tr -d ' ')" = "move 0"
check "...and the log says so" grep -q 'template "tnat" unusable' "$T/new.log"
sh "$CMD" template-rename tnat "Renamed" >/dev/null
check "a rename keeps the mode" grep -q '"mode": "native"' "$DBX_DIR/templates/tnat/meta.json"

[ "$fails" -eq 0 ] && echo "PASS: test_saved_project_template" || echo "FAIL: test_saved_project_template"
exit "$fails"
