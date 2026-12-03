#!/bin/sh
# Pin the copies of the install-dir contract that cannot source config.sh.
#
# config.sh is authoritative, but three consumers must carry a literal:
#   - launch.sh, because it is installed as one self-contained file
#   - install-privileged.sh, which is deployed as $DBX_DIR/bless.sh at the ROOT of
#     the install tree, so a relative source would land outside the payload
#   - davebox-heal.c, whose fallback #define must match (it is setuid-root, so
#     the value must stay a compile-time constant and never come from input)
#
# Without this check "one source of truth" is a comment, not a property. Run it
# from CI and from the build scripts.

set -e

HERE="$(cd "$(dirname "$0")/.." && pwd)"
. "$HERE/config.sh"

fail=0

check() {
    # check <description> <file> <expected-literal-line>
    if grep -qF -- "$3" "$2"; then
        echo "  ok   $1"
    else
        echo "  FAIL $1"
        echo "       $2 does not contain: $3"
        echo "       config.sh says DBX_DIR=$DBX_DIR"
        fail=1
    fi
}

echo "checking the install-dir contract against config.sh (DBX_DIR=$DBX_DIR)"
check "launch.sh carries DBX_DIR"      "$HERE/scripts/launch.sh"   "DBX_DIR=$DBX_DIR"
check "davebox-heal.c fallback define" "$HERE/src/davebox-heal.c"  "\"$DBX_DIR\""
check "launch.sh LD_PRELOAD soname"    "$HERE/scripts/launch.sh"   "LD_PRELOAD=$DBX_SHIM_SONAME"
check "heal.c installs that soname"    "$HERE/src/davebox-heal.c"  "/usr/lib/$DBX_SHIM_SONAME"
check "bless.sh carries DBX_DIR"       "$HERE/scripts/install-privileged.sh" "DBX_DIR=$DBX_DIR"
check "bless.sh heal name"             "$HERE/scripts/install-privileged.sh" "DBX_HEAL_NAME=$DBX_HEAL_NAME"
check "bless.sh heal dir"              "$HERE/scripts/install-privileged.sh" "DBX_HEAL_DIR=$DBX_HEAL_DIR"
check "bless.sh soname"                "$HERE/scripts/install-privileged.sh" "DBX_SHIM_SONAME=$DBX_SHIM_SONAME"
# The helper's HOME (2026-09-05): the launcher module's bin/ in stock's tools tree,
# where schwung#419 blesses a staged heal.new. Every caller hardcodes it.
check "heal.c fallback HEAL_DIR"       "$HERE/src/davebox-heal.c"  "\"$DBX_HEAL_DIR\""
check "heal.c installs as heal"        "$HERE/src/davebox-heal.c"  'HEAL_DIR "/heal"'
check "launch.sh heal path"            "$HERE/scripts/launch.sh"   "HEAL=$DBX_HEAL"
check "launch.sh module dir"           "$HERE/scripts/launch.sh"   "MOD=$DBX_STOCK_DIR/modules/tools/$DBX_LAUNCHER_ID"
check "set-swap heal path"             "$HERE/scripts/set-swap.sh" "$DBX_HEAL"

# The bind-mount swap (Phase A, 2026-08-12). set-swap.sh asks davebox-heal to
# mount/unmount, and heal hardcodes BOTH paths — so a DBX_DIR change that misses
# heal's SA_LIBRARY leaves the helper binding the wrong directory over the user's
# set library, which is the one operation here that can hide their sets. The verb
# names are pinned too: heal rejects an unknown argument, so a rename would turn
# every swap into a silent refusal to launch.
# heal COMPOSES this from its DBX_DIR define (pinned above), so pin the suffix.
check "heal SA library path"           "$HERE/src/davebox-heal.c"   'DBX_DIR "/sets/library"'
check "heal mount verb"                "$HERE/src/davebox-heal.c"   "--mount-sets"

# The uninstaller (2026-09-27): a separate stock Tools module whose script and
# screen carry their paths as literals (they run under STOCK, beside no
# config.sh). A DBX_DIR change that missed them would "uninstall" the wrong
# directory — or none — while the user's real install stayed put.
check "uninstall.sh DBX_DIR"           "$HERE/uninstall/uninstall.sh" "DBX_DIR:-$DBX_DIR}"
check "uninstall.sh stock dir"         "$HERE/uninstall/uninstall.sh" "STOCK_DIR:-$DBX_STOCK_DIR}"
check "uninstall.sh launcher module"   "$HERE/uninstall/uninstall.sh" "modules/tools/$DBX_LAUNCHER_ID\""
check "uninstall.sh session lock"      "$HERE/uninstall/uninstall.sh" "\$SHM_DIR/$(basename "$DBX_SESSION_LOCK")"
check "uninstall.sh shim path"         "$HERE/uninstall/uninstall.sh" "/usr/lib/$DBX_SHIM_SONAME"
check "uninstall.sh verb"              "$HERE/uninstall/uninstall.sh" "--uninstall-root"
check "heal uninstall verb"            "$HERE/src/davebox-heal.c"     "\"--uninstall-root\""
check "ui.js module dir"               "$HERE/uninstall/ui.js"        "'$DBX_STOCK_DIR/modules/tools/$DBX_UNINSTALL_ID'"
check "uninstaller module id"          "$HERE/uninstall/module.json"  "\"id\": \"$DBX_UNINSTALL_ID\""
check "heal umount verb"               "$HERE/src/davebox-heal.c"   "--umount-sets"
# The unmount verbs' second signal reads the kernel's mount table; the tests
# point it at a fixture, so only this pin says the shipped build reads the real one.
check "heal reads the mount table"     "$HERE/src/davebox-heal.c"   '#define MOUNTINFO_PATH "/proc/self/mountinfo"' 
check "set-swap calls the mount verb"  "$HERE/scripts/set-swap.sh"  "--mount-sets"
check "set-swap calls the umount verb" "$HERE/scripts/set-swap.sh"  "--umount-sets"

# ⭑ THE PROJECT STORE. Projects live in $DBX_DIR/projects/; the set library
# heal mounts is a VIEW of it, through two slot links. Three scripts spell that
# root, and a slip in any one of them is silent in the worst way: the verb
# enumerates an empty directory and reports zero projects, which is exactly
# what a fresh install looks like. Pin all three, and pin that the rule they
# share is imported rather than re-spelled. (select-hook reads the LIBRARY:
# it is handed a slot, and resolves the project through that slot's link.)
check "project-cmd store root"         "$HERE/scripts/project-cmd.sh"  'PROJECTS_DIR="${PROJECTS_DIR:-$DBX_DIR/projects}"'
check "select-list store root"         "$HERE/scripts/select-list.sh"  'PROJECTS_DIR="${PROJECTS_DIR:-$DBX_DIR/projects}"'
check "select-hook library root"       "$HERE/scripts/select-hook.sh"  'LIBRARY_DIR="${LIBRARY_DIR:-$DBX_DIR/sets/library}"'
check "launch.sh seeds via new-at"     "$HERE/scripts/launch.sh"       'project-cmd.sh" new-at 0 ||'
check "project-cmd library root"       "$HERE/scripts/project-cmd.sh"  'LIBRARY_DIR="${LIBRARY_DIR:-$DBX_DIR/sets/library}"'
check "project-cmd imports the slots"  "$HERE/scripts/project-cmd.sh"  "import library_slots as sl"
check "launch.sh syncs the library"    "$HERE/scripts/launch.sh"       'project-cmd.sh" library-sync'

# ⭑ THE PICKER PAD. dAVEBOx's own pad (0-31) and Move's ordering index used to
# be one xattr; they are two now, and the split only stays split if exactly one
# file spells the new name. That file is project_pad.py — pinned here, and
# tests/host/test_project_pad_readers.sh fails if a second speller appears
# anywhere in the tree. The shell verbs must IMPORT it, never re-spell it —
# and select-list and select-hook must not read it at all: they are handed a
# SLOT, so they resolve through library_slots.
check "the picker-pad xattr name"      "$HERE/scripts/project_pad.py"  'PAD_XATTR = "user.dbx-pad"'
check "project-cmd reads the pad"      "$HERE/scripts/project-cmd.sh"  "import project_pad as pp"
check "select-list names by slot"     "$HERE/scripts/select-list.sh"  "import library_slots as sl"
check "select-hook resolves by slot"   "$HERE/scripts/select-hook.sh"  "import library_slots as sl"

# ⭑ THE TWO SLOTS. Move sees exactly these and never a project id. They are
# fixtures, not projects: nothing may mint one, and nothing may spell them
# anywhere but their home. A drifted id here is silent in the worst way — the
# library would carry a third entry and the old one would never be reclaimed.
check "slot A id"                      "$HERE/scripts/library_slots.py" '"5107a000-0000-4000-8000-000000000000"'
check "slot B id"                      "$HERE/scripts/library_slots.py" '"5107b000-0000-4000-8000-000000000001"'
check "the slots own Move's index"     "$HERE/scripts/library_slots.py" 'SONG_INDEX_XATTR = "user.song-index"'
check "set-swap clamps the boot index" "$HERE/scripts/set-swap.sh"      "slot(s) this library has"

# ⭑ The reserved per-project state subdir (Phase B, state-co-location): the ONE
# name every consumer must agree on. The C side and JS side WRITE state under
# it; the shell sites SKIP it when hunting the inner set dir. A case slip in any
# one of them silently re-opens the one-child bug for that site (listdir order
# is arbitrary, so it passes most of the time — the worst kind).
REPO="$(cd "$HERE/.." && pwd)"
DBX_SUBDIR_NAME=dAVEBOx
# The shell side's naming RULE (set-folder order fix): project-cmd.sh imports it.
check "state_subdir.py base name"      "$HERE/scripts/state_subdir.py"       "STATE_BASE = \"$DBX_SUBDIR_NAME\""
check "state_subdir.py name pattern"   "$HERE/scripts/state_subdir.py"       "^$DBX_SUBDIR_NAME(~[0-9]+)?\$"
check "state_subdir.py retry bound"    "$HERE/scripts/state_subdir.py"       "STATE_MAX_TRIES = 256"
check "project-cmd imports the rule"   "$HERE/scripts/project-cmd.sh"        "import state_subdir as ss"
check "select-list names by the tag"   "$HERE/scripts/select-list.sh"        "import project_name as pn"

# ⭑ THE PROJECT NAME IS A TAG. Move's song folder has a fixed name and the
# user's name is one line in <state>/name.txt. project_name.py is the only
# Python speller of both; dAVEBOx's reader spells the file name once more (JS
# cannot import Python) and is pinned to the same literal here.
check "song folder prefix"             "$HERE/scripts/project_name.py"       'SONG_PREFIX = "Move-Set-"'
check "name tag file (python)"         "$HERE/scripts/project_name.py"       'NAME_FILE = "name.txt"'
check "name tag file (davebox)"        "$REPO/davebox/ui/ui_persistence.mjs" "PROJECT_NAME_FILE = 'name.txt'"
check "project-cmd names by the tag"   "$HERE/scripts/project-cmd.sh"        "import project_name as pn"

# An unreadable song: project-cmd's list says WHY in three words, and the
# picker turns each into its notice line. Spelled once on each side, pinned here.
check "song missing (python)"          "$HERE/scripts/state_subdir.py"       'SONG_MISSING = "missing"'
check "song empty (python)"            "$HERE/scripts/state_subdir.py"       'SONG_EMPTY = "empty"'
check "song invalid (python)"          "$HERE/scripts/state_subdir.py"       'SONG_INVALID = "invalid"'
check "song missing (davebox)"         "$REPO/davebox/ui/ui_dialogs.mjs"     "missing: 'Song file missing'"
check "song empty (davebox)"           "$REPO/davebox/ui/ui_dialogs.mjs"     "empty:   'Song file empty'"
check "song invalid (davebox)"         "$REPO/davebox/ui/ui_dialogs.mjs"     "invalid: 'Song file damaged'"
check "switch-slot refusal prefix"     "$HERE/scripts/project-cmd.sh"        'why="unreadable:%s"'
check "picker reads that prefix"       "$REPO/davebox/ui/ui_dialogs.mjs"     "a.why.indexOf('unreadable:') === 0"

# SONG MODE: the step list's limits are declared on both sides — the SONG
# screen bounds what it sends (ui_constants.mjs), the engine bounds what it
# accepts (seq8.c). The DSP clamps, so a drift is not a crash: it is a list
# that silently stops at a number the screen did not predict.
check "song steps (davebox DSP)"       "$REPO/davebox/dsp/seq8.c"            '#define SEQ8_SONG_MAX        32'
check "song steps (davebox UI)"        "$REPO/davebox/ui/ui_constants.mjs"   'export const SONG_MAX            = 32;'
check "song bars (davebox DSP)"        "$REPO/davebox/dsp/seq8.c"            '#define SONG_BARS_MAX        64'
check "song bars (davebox UI)"         "$REPO/davebox/ui/ui_constants.mjs"   'export const SONG_BARS_MAX       = 64;'
# A song is one chain PER TRACK, so the track count is part of the same shape.
check "song tracks (davebox DSP)"      "$REPO/davebox/dsp/seq8.c"            '#define NUM_TRACKS          8'
check "song tracks (davebox UI)"       "$REPO/davebox/ui/ui_constants.mjs"   'export const NUM_TRACKS          = 8;'

# Ableton export: the UI and the DSP both spell the staging dir (the DSP writes
# the render + automation files the UI reads). Both under OUR install.
check "export dir (davebox UI)"        "$REPO/davebox/ui/ui_export.mjs"      "EXPORT_OUT_DIR    = DAVEBOX_HOST_DIR + '/davebox-exports'"
check "export render (davebox DSP)"    "$REPO/davebox/dsp/seq8_bake.c"       'SEQ8_DBX_DIR "/davebox-exports/staging/render.txt"'
check "export automation (davebox DSP)" "$REPO/davebox/dsp/seq8_bake.c"      'SEQ8_DBX_DIR "/davebox-exports/staging/automation.txt"'
# set-swap.sh used to import this too, for newest_autosave_uuid()'s state-dir
# glob — deleted (project-identity-design §3A A10): it was a live second guess
# at session identity that could override active_set.txt, which the host now
# writes only on a Move-confirmed open. set-swap.sh no longer hunts state dirs
# by name at all, so there is nothing left here to pin.
# The C side's copy of the SAME rule (dbx_state_subdir.h): the shim, the JS
# binding host_state_subdir (host UI + dAVEBOx UI) and the DSP. The DSP builds
# in a container that cannot see src/, so it carries a copy — pinned
# BYTE-IDENTICAL, then the name, pattern and retry bound against the shell's.
check "C rule base name"               "$REPO/src/host/dbx_state_subdir.h"   "#define DBX_STATE_BASE       \"$DBX_SUBDIR_NAME\""
check "C rule pattern"                 "$REPO/src/host/dbx_state_subdir.h"   "\"^$DBX_SUBDIR_NAME(~[0-9]+)?\$\""
check "C rule retry bound"             "$REPO/src/host/dbx_state_subdir.h"   "#define DBX_STATE_MAX_TRIES  256"
# The project-path seam (dbx_project_path.h) is duplicated the same way and for
# the same reason: the DSP's Docker build cannot see src/.
if cmp -s "$REPO/src/host/dbx_project_path.h" "$REPO/davebox/dsp/dbx_project_path.h"; then
    echo "  ok   davebox/dsp/dbx_project_path.h is byte-identical to src/host/'s"
else
    echo "  FAIL davebox/dsp/dbx_project_path.h differs from src/host/dbx_project_path.h"
    fail=1
fi

if cmp -s "$REPO/src/host/dbx_state_subdir.h" "$REPO/davebox/dsp/dbx_state_subdir.h"; then
    echo "  ok   davebox/dsp/dbx_state_subdir.h is byte-identical to src/host/'s"
else
    echo "  FAIL davebox/dsp/dbx_state_subdir.h differs from src/host/dbx_state_subdir.h"
    fail=1
fi
check "host JS resolves via the rule"  "$REPO/src/shadow/shadow_ui.js"       "const setDir = dbxProjectDir(SETS_LIBRARY_DIR, uuid);"
check "davebox JS resolves via rule"   "$REPO/davebox/ui/ui_persistence.mjs" "const dir = dbxProjectDir(SETS_DIR, uuid);"
check "seq8.c resolves via the seam"   "$REPO/davebox/dsp/seq8.c"            "dbx_project_dir(SEQ8_SET_STATE_ROOT, uuid"
check "shim boot resolves via the seam" "$REPO/src/host/shadow_chain_mgmt.c" "dbx_project_dir(SAMPLER_SETS_DIR, boot_uuid"
check "seq8.c uses the rule"           "$REPO/davebox/dsp/seq8.c"            "dbx_state_subdir_resolve(uuid_dir, create"
check "shim boot read uses the rule"   "$REPO/src/host/shadow_chain_mgmt.c"  "dbx_state_subdir_resolve(set_root, 0"
check "JS binding uses the rule"       "$REPO/src/host/js_host_common.c"     "dbx_state_subdir_resolve(dir, create"
check "shadow_ui.js resolves"          "$REPO/src/shadow/shadow_ui.js"       "host_state_subdir(setDir, !!create)"
check "ui_persistence resolves"        "$REPO/davebox/ui/ui_persistence.mjs" "host_state_subdir(dir, !setUuidIsProvisional(uuid))"

# The HOST's own copy. shadow_ui.js owns the Shift+Back exit, so a DBX_DIR
# change that misses this line breaks exit-to-stock from the host side with
# nothing failing. This one is in-repo and was simply overlooked.
check "shadow_ui.js STANDALONE_DIR"    "$HERE/../src/shadow/shadow_ui.js" "STANDALONE_DIR = \"$DBX_DIR\""

# The session-liveness lock (P4b). Three consumers carry the literal: the
# launcher takes the flock, the host's shadow_ui.js probes the PID payload,
# and install-host.sh's deploy guard does the same over ssh. A path drift
# here silently splits "is a session live" into two different answers.
check "launch.sh session lock"         "$HERE/scripts/launch.sh"   "9>>$DBX_SESSION_LOCK"
# The JS-side probe moved to a shared module when the file browsers started
# asking the same question — one definition of "a session is live".
check "session_state.mjs lock path"    "$HERE/../src/shared/session_state.mjs" "\"$DBX_SESSION_LOCK\""
check "install-host.sh session lock"   "$HERE/scripts/install-host.sh" "cat $DBX_SESSION_LOCK"

# The DAVEBOX half. These carry the literal for a real reason — the same ui.js
# also runs under stock Schwung, where $DBX_DIR does not exist, so the path must
# be a well-known constant rather than something discovered from the host. What
# was NOT justified is that they went unchecked: while davebox was a separate
# repo this script could not see them, so config.sh's own warning could only say
# "grep the module repo before you assume you are done". They are in this tree
# now, so they are pinned like everything else.
#
# The failure they guard is quiet in the worst way: exit-to-stock and project
# switch are `host_system_cmd` calls, so a wrong path is a command that does
# nothing, with no error anywhere.
DBX="$HERE/../davebox"
check "davebox ui_engine host dir"     "$DBX/ui/ui_engine.mjs"   "'$DBX_DIR'"
check "davebox ui_dialogs project cmd" "$DBX/ui/ui_dialogs.mjs"  "'$DBX_DIR/scripts/project-cmd.sh'"
check "davebox ui_dialogs projects"    "$DBX/ui/ui_dialogs.mjs"  "'$DBX_DIR/projects.json'"
check "davebox ui_tick exit-to-stock"  "$DBX/ui/ui_tick.mjs"     "sh $DBX_DIR/scripts/exit-to-stock.sh"
# (A "seq8.c set_pages dir" pin lived here until 2026-08-12. The 8-page set
# stash died in P3 and nothing writes one, so seq8.c no longer carries that
# literal — the pin outlived the path it was pinning.)
# The select marker is now read only by the JS half — the DSP stopped resolving
# its own identity, so its copy of this literal went with the read. The marker
# itself is unchanged: the launcher still writes it and ui.js still consumes it.
check "davebox ui.js select marker"    "$DBX/ui/ui.js"           "DAVEBOX_HOST_DIR + '/fresh_session'"
# ⭐ THE REQUEST RECORD TRAVELS BETWEEN THREE FILES IN TWO LANGUAGES, and the
# whole mechanism is silent when they disagree: dAVEBOx writes one path, the
# shim consumes another, launch.sh carries the first to the second. A typo in
# any one of them reads exactly like the bug this fixed — Move opens the right
# project and nobody confirms it. Pin all three literals.
check "davebox intended-set request"   "$DBX/ui/ui_dialogs.mjs"  "'$DBX_DIR/intended_set.txt'"
check "davebox relaunch request"       "$DBX/ui/ui_dialogs.mjs"  "'$DBX_DIR/relaunch_request.txt'"
check "launch.sh carries the request"  "$HERE/scripts/launch.sh" '$DBX_DIR/relaunch_request.txt'
# The DSP's own files — its log and the quarantine a no-identity save parks in —
# must hang off THIS install dir. The log lived in the STOCK tree until
# 2026-09-16 and was the last dAVEBOx file there; nothing pinned it, which is
# why it survived every other pass over this list.
check "davebox seq8.c install dir"     "$DBX/dsp/seq8.c"         "\"$DBX_DIR\""
check "davebox seq8.c log path"        "$DBX/dsp/seq8.c"         'SEQ8_DBX_DIR "/" SEQ8_STATE_PREFIX ".log"'
check "davebox seq8.c quarantine"      "$DBX/dsp/seq8.c"         'SEQ8_DBX_DIR "/quarantine"'

# The SHM namespace, not just the install dir. launch.sh clears the namespace on
# both edges; if DBX_SHM_PREFIX changes and these do not, the host builds with a
# new namespace that launch.sh then never cleans -- reproducing exactly the stale
# -ring hang the prefix exists to prevent.
check "launch.sh clears SHM namespace" "$HERE/scripts/launch.sh" "/dev/shm/${DBX_SHM_PREFIX#/}*"

# The Go schwung-manager gets the prefix as a link-time stamp, not a -D flag.
# Three pins hold that seam together:
#   1. build-host.sh must export the env var that feeds the stamp;
#   2. scripts/build.sh must actually apply it in the ldflags;
#   3. shmconfig.go's compiled-in default must stay the STOCK prefix, so an
#      unstamped/stale binary under SA fails loudly (ENOENT on every segment)
#      instead of silently attaching to the wrong host's segments. Do NOT
#      "fix" that default to $DBX_SHM_PREFIX — that re-opens the silent-skew
#      hole the stamp exists to close.
check "build-host.sh exports Go shm prefix" "$HERE/scripts/build-host.sh" "SCHWUNG_SHM_PREFIX=\"\$DBX_SHM_PREFIX\""
check "build.sh stamps manager shm prefix"  "$HERE/../scripts/build.sh" "-X main.shmPrefix=\${SCHWUNG_SHM_PREFIX"
check "manager default prefix is STOCK"     "$HERE/../schwung-manager/shmconfig.go" "var shmPrefix = \"/schwung-\""

# preflight.sh runs on the DEVICE from $DBX_DIR/scripts and cannot source
# config.sh, so it carries its own copy of the owned-module list as a fallback
# default. Pin the two together: a category added to config.sh but not here
# would simply never be checked, and the check going quiet is exactly the
# failure mode the preflight exists to prevent.
check "preflight owned-module list" "$HERE/scripts/preflight.sh" "${DBX_OWNED_MODULE_DIRS:-chain tools/davebox-sound}"

# ⭑ THE UMBRELLA FOLDER RENAME (2026-10). Every script that runs on the device
# beside no config.sh carries DBX_DIR as a default or a literal; a copy that
# missed the rename keeps writing into a folder the launcher just moved away,
# and creates it again — silently, as a second, partial tree.
check "launch.sh quit marker"          "$HERE/scripts/launch.sh"            "_qts=$DBX_DIR/quit-to-stock"
check "launch.sh quit log"             "$HERE/scripts/launch.sh"            "_qts_log=$DBX_DIR/launch.log"
check "launch.sh boot-exit log"        "$HERE/scripts/launch.sh"            "exec >>$DBX_DIR/launch.log 2>&1"
check "boot-target entry log"          "$HERE/boot-target/entry.sh"         "LOG=$DBX_DIR/launch.log"
check "bootstrap default"              "$HERE/scripts/bootstrap.sh"         "DBX_DIR=\"\${DBX_DIR:-$DBX_DIR}\""
for f in set-swap.sh preflight.sh record-manifest.sh project-cmd.sh select-list.sh select-hook.sh; do
    check "$f default"                 "$HERE/scripts/$f"                   "DBX_DIR=\"\${DBX_DIR:-$DBX_DIR}\""
done
check "quiesce LED blank path"         "$HERE/scripts/quiesce-stock.sh"     "BLANK_LEDS=$DBX_DIR/scripts/blank-leds.py"
check "pick-splash default"            "$HERE/scripts/pick-splash.py"       "else \"$DBX_DIR\""
check "module installer target"        "$REPO/davebox/scripts/install_sound.sh" "INSTALL_DIR=\"$DBX_DIR/modules/tools/\${MODULE_ID}\""
# The migration itself: the launcher, the uninstaller and the module installer
# name the PRE-RENAME folder. A drift there moves nothing and finds nothing.
check "launch.sh migrates the legacy"  "$HERE/scripts/launch.sh"            "DBX_DIR_OLD=$DBX_DIR_LEGACY"
check "launch.sh migration lock"       "$HERE/scripts/launch.sh"            "_mig_lock=$DBX_SESSION_LOCK"
check "launch.sh old MIDI folder"      "$HERE/scripts/launch.sh"            '_mig_midi_old="/data/UserData/dAVEBOx MIDI"'
check "uninstall.sh legacy default"    "$HERE/uninstall/uninstall.sh"       "DBX_DIR_OLD=\"\${DBX_DIR_OLD:-$DBX_DIR_LEGACY}\""
check "install_sound.sh legacy guard"  "$REPO/davebox/scripts/install_sound.sh" "DBX_DIR_OLD=$DBX_DIR_LEGACY "
# MIDI exports live in the install now, and the manager links to them.
check "MIDI export dir (davebox UI)"   "$REPO/davebox/ui/ui_midi_export.mjs" "MIDI_EXPORT_DIR = DAVEBOX_HOST_DIR + '/MIDI'"
check "launch.sh MIDI shortcut"        "$HERE/scripts/launch.sh"            "dAVEBOx MIDI=\$DBX_DIR/MIDI"

if [ "$fail" != "0" ]; then
    echo "config drift — fix the file above, or config.sh if the new value is intended" >&2
    exit 1
fi
echo "config contract ok"
