#!/bin/bash
# davebox host launcher.
#
# TWO DOORS, ONE BODY (Josh, 2026-09-11: "we need to also be able launch it from
# within schwung tools without issues"). This script is reached two ways:
#
#   (no argument)  the Schwung Tools menu, via stock's launch-standalone.sh —
#                  the original path, and the default.
#   --boot         the stock boot SELECTOR (schwung >= 1.3.0), via
#                  <stock>/modules/tools/davebox-sa/boot-entry.sh (the row
#                  the stock manager registers from the module.json boot_target).
#
# ⚠ An ARGUMENT, not an environment variable — see the note above the parse.
#
# ⭐ It is ONE script on purpose. The two entrances differ only in what is
# already RUNNING when we arrive, which is a handful of conditionals below —
# everything else (the FD sweep, the session lock, the zero-SSH install, the
# library bind-mount, heal, the supervisor loop) is identical and must STAY
# identical. A forked boot copy would drift, and the Tools door is the one that
# has to keep working.
#
# ⚠ Every boot-only difference is marked `# ENTRY:` — grep for it.
#
# Invoked from the Schwung Tools menu through the host's launch-standalone.sh:
# the launcher's ui.js asks first, then runs that script the way stock runs a
# "standalone": true module (2026-09-30).
#
# ⚠⚠ DO NOT WRITE ASSUMPTIONS ABOUT THAT SCRIPT INTO THIS ONE. Its behaviour has
# flipped twice under us, both times silently, and it lives in the stock tree
# which we do not modify and which stock updates rewrite:
#
#   through 2026-08-15   pre-killed the stack, restarted Move unconditionally
#   2026-08-16           stopped pre-killing; restart guarded by pidof
#   v1.0.0 (2026-08-29)  pre-kills AGAIN, and the pidof guard is GONE
#
# This script used to say "it hands us the stock stack ALIVE (it stopped
# pre-killing it 2026-08-15)" and was built around that. When v1.0.0 landed, the
# stack was already dead when we ran, the SIGSTOP freeze no longer held the
# surface, and — because we returned in 4 ms — stock started a Move that booted
# into its native set picker on top of our launch. So:
#
#   * we BLOCK until the session ends (setsid --wait). That is the contract the
#     stock script actually documents, "Run standalone binary (blocks until
#     exit)", so it cannot start a Move while we are running whichever variant
#     is installed.
#   * quiesce tolerates the stack being alive OR already gone.
#   * on the way out, the branch near the end decides whose Move comes back —
#     top of the supervised one, since we cannot remove its unconditional
#     restart.
#
# What this does: bring Move back up under the DAVEBOX Schwung build instead of
# the stock one. The official install is never modified — it stays on disk
# untouched, and a reboot always returns to it, so a broken davebox build cannot
# brick the device.
#
# Requires the one-time privileged install (scripts/install-privileged.sh).

# WHICH DOOR — AN ARGUMENT, NEVER AN ENVIRONMENT VARIABLE.
#
# ⚠⚠ This was an exported variable for exactly one hour, and it produced a
# device in a split state: Move native on the OLED, dAVEBOx on everything else
# (Josh, 2026-09-12). `export` survives exec, and the boot path ENDS in
# `exec /opt/move/Move` — so DBX_ENTRY=boot rode through the selector into
# stock Schwung, was inherited by every process in that session, and the next
# Tools-menu launch read it and took all the BOOT branches: no quiesce, no unit
# pause, no teardown. Confirmed on the device: shadow_ui holding
# DBX_ENTRY=boot, and a Tools launch logging "entry=boot".
#
# An argument cannot leak: it is not inherited, and the boot door is the only
# caller that passes one. Nothing in the environment is consulted, so a stale
# copy from any earlier session is inert by construction.
_dbx_entry=tools
case "${1:-}" in
    --boot) _dbx_entry=boot ;;
    "")     ;;
    *)      echo "unknown argument: $1 (expected --boot or nothing)"; exit 2 ;;
esac

# ══ QUIT ALWAYS LANDS IN STOCK ═══════════════════════════════════════════════
#
# Quitting a Tools-door session resumes move-launcher, whose selector then
# boots the DEFAULT target. That is stock unless the user has picked dAVEBOx in
# the boot picker -- which makes it the default, the picker has no boot-once --
# and then the quit came straight back up in dAVEBOx through this door, while a
# quit from a boot-door session (which execs stock directly, below) went to
# Move. Same gesture, two outcomes (Josh, 2026-10-09: "sometimes quit restarts
# to move and sometimes it restarts to davebox").
#
# So a Tools-door session leaves a dated marker as it ends, and a boot-door
# start that finds a FRESH one is that quit coming round: it hands the pid to
# stock, exactly as the boot exit at the bottom of this file does, and does not
# start a session. The marker is consumed either way, and an old one is only
# ever stale -- a power-on long after still boots whatever the default says.
#
# ⚠ The DEFAULT IS NEVER WRITTEN. That file is the user's choice and the
# selector's to keep; this only declines one start.
# ⚠ Before the signal-mask pass below: stock gets the process the selector
# would have given it, nothing of ours applied.
# QTS-BEGIN
_qts=/data/UserData/daveboxSA/quit-to-stock
_qts_stock=/data/UserData/schwung/schwung-entry.sh
_qts_log=/data/UserData/daveboxSA/launch.log
_qts_window=30
if [ "$_dbx_entry" = boot ] && [ -f "$_qts" ]; then
    _qts_then="$(head -n 1 "$_qts" 2>/dev/null)"
    rm -f "$_qts"
    case "$_qts_then" in ''|*[!0-9]*) _qts_then=0 ;; esac
    _qts_age=$(( $(date +%s) - _qts_then ))
    if [ "$_qts_age" -ge 0 ] && [ "$_qts_age" -le "$_qts_window" ] && [ -x "$_qts_stock" ]; then
        exec >>"$_qts_log" 2>&1
        echo "$(date +%H:%M:%S) boot entry: a Tools-door quit ${_qts_age}s ago -- handing the pid to stock, not starting a session"
        exec "$_qts_stock"
    fi
elif [ "$_dbx_entry" = tools ]; then
    rm -f "$_qts"
fi
# QTS-END

# ⚠ AN INHERITED SIGNAL MASK THAT BLOCKS TERM. MoveLauncher runs with TERM (and
# INT, USR1) blocked -- so does the MoveOriginal it starts -- and a blocked mask
# survives fork AND exec, so at the BOOT door every process below inherited it.
# A `kill` then queued a TERM nothing would ever act on: on a stock Move
# (AbletonOS v4.1, 2026-09-30) quitting a boot-door session hung for good on
# "dAVEBOx exiting", the launcher waiting on a set reader holding a pending,
# blocked TERM. The Tools door never inherits it (stock Schwung starts us), so
# clear it here and every door runs under the mask that door always had.
# bash cannot change its own mask; python3 can, and os.execv keeps this pid,
# which MoveLauncher supervises at boot. python3 IGNORES SIGPIPE and SIGXFSZ,
# and an ignored disposition survives exec too, so both go back to default.
# DBX_SIGMASK_CLEARED stops a second pass and is unset at once, so it never
# rides the boot exit into the next stock session (see DBX_ENTRY above).
if [ -z "${DBX_SIGMASK_CLEARED:-}" ] && command -v python3 >/dev/null 2>&1; then
    _blk="$(sed -n 's/^SigBlk:[[:space:]]*//p' /proc/$$/status 2>/dev/null)"
    if [ -n "$_blk" ] && [ $(( 0x$_blk & (1 << 14) )) -ne 0 ]; then
        DBX_SIGMASK_CLEARED=1 exec python3 -c '
import os, signal, sys
signal.pthread_sigmask(signal.SIG_SETMASK, [])
signal.signal(signal.SIGPIPE, signal.SIG_DFL)
signal.signal(signal.SIGXFSZ, signal.SIG_DFL)
os.execv("/bin/bash", ["bash"] + sys.argv[1:])' "$0" "$@"
    fi
fi
unset DBX_SIGMASK_CLEARED

setsid --wait bash -c '
  # ⚠ Which door, passed as a POSITIONAL ARGUMENT (see the note at the top).
  # NOT exported: an exported copy is inherited by MoveOriginal and everything
  # it spawns, and the boot path ends in an exec, which is how it escaped into
  # the next stock session and broke the Tools door.
  DBX_ENTRY="$1"
  DBX_DIR=/data/UserData/daveboxSA
  # Exported so every script below resolves the SAME install dir from it rather
  # than from its own fallback default.
  export DBX_DIR
  HEAL=/data/UserData/schwung/modules/tools/davebox-sa/bin/heal   # the blessed helper (2026-09-05: inside the launcher module dir; no apostrophes in this body)
  LOG=$DBX_DIR/launch.log

  # THE UMBRELLA FOLDER RENAME. An install made under the pre-rename name
  # (DBX_DIR_OLD) is MOVED here, once, before anything below can create a second,
  # empty install at the new path (the mkdir just below, and bootstrap, which
  # lays a fresh payload wherever DBX_DIR says there is none).
  #   * ONE rename(2): same filesystem, so it is atomic and keeps every inode.
  #     Never a copy. The setuid helper finds its bind mounts by the SOURCE
  #     inode, so a mount made from the old path is still recognised as ours.
  #   * Only while no session holds the lock: a live session runs from the old
  #     tree, and renaming it underneath would pull its files away mid-session.
  #   * NEW WINS whenever it is non-empty. The old tree is then left exactly as
  #     it is -- never merged, never deleted here (the uninstaller removes it).
  #   * No compatibility link is made at the old path (see RATIONALE.md); a
  #     dangling one is removed, a valid one left alone.
  #   * The MIDI export folder that used to sit at the top of user data is
  #     folded in as $DBX_DIR/MIDI, unless one is already there.
  # Lifted and run by tests/host/test_install_rename.sh. No apostrophes: this
  # whole body is one single-quoted string.
  # MIGRATE-BEGIN
  DBX_DIR_OLD=/data/UserData/dbx-host
  _mig_midi_old="/data/UserData/dAVEBOx MIDI"
  _mig_lock=/dev/shm/.dbxhost-session.lock
  _mig=""
  _mig_done=""
  _mig_hold=""
  if [ -d "$DBX_DIR_OLD" ] && [ ! -L "$DBX_DIR_OLD" ]; then
    if ( exec 8>>"$_mig_lock"; flock -n 8 ) 2>/dev/null; then
      _mig_go=""
      if [ ! -e "$DBX_DIR" ] && [ ! -L "$DBX_DIR" ]; then
        _mig_go=1
      elif [ -d "$DBX_DIR" ] && [ ! -L "$DBX_DIR" ] && [ -z "$(ls -A "$DBX_DIR" 2>/dev/null)" ]; then
        rmdir "$DBX_DIR" && _mig_go=1 || { _mig_hold=1; _mig="MIGRATION FAILED: could not remove the empty $DBX_DIR"; }
      else
        _mig="WARNING: both $DBX_DIR_OLD and $DBX_DIR exist -- keeping $DBX_DIR, leaving the old tree untouched (the uninstaller removes it)"
      fi
      if [ -n "$_mig_go" ]; then
        if mv "$DBX_DIR_OLD" "$DBX_DIR"; then
          _mig_done=1
          _mig="migrated $DBX_DIR_OLD -> $DBX_DIR"
          # The preflight manifest names each owned file by its full path. Re-
          # point those lines rather than re-record, so a file that changed
          # since install is still reported as changed.
          if [ -f "$DBX_DIR/.owned-manifest" ]; then
            sed "s# $DBX_DIR_OLD/# $DBX_DIR/#" "$DBX_DIR/.owned-manifest" > "$DBX_DIR/.owned-manifest.tmp" \
              && mv -f "$DBX_DIR/.owned-manifest.tmp" "$DBX_DIR/.owned-manifest"
          fi
        else
          _mig_hold=1
          _mig="MIGRATION FAILED: mv $DBX_DIR_OLD $DBX_DIR"
        fi
      fi
    else
      _mig_hold=1
      _mig="a session holds the lock -- the move of $DBX_DIR_OLD is deferred"
    fi
  elif [ -L "$DBX_DIR_OLD" ] && [ ! -e "$DBX_DIR_OLD" ]; then
    rm -f "$DBX_DIR_OLD" && _mig="removed the dangling $DBX_DIR_OLD link"
  fi
  # (An EMPTY MIDI folder does not count as one: the manager start below makes
  # it so its shortcut shows, and that must not block the fold-in for good.)
  if [ -z "$_mig_hold" ] && [ -d "$_mig_midi_old" ] && [ ! -L "$_mig_midi_old" ] && [ -d "$DBX_DIR/MIDI" ] && [ ! -L "$DBX_DIR/MIDI" ] \
     && [ -z "$(ls -A "$DBX_DIR/MIDI" 2>/dev/null)" ]; then
    rmdir "$DBX_DIR/MIDI" 2>/dev/null
  fi
  if [ -z "$_mig_hold" ] && [ -d "$_mig_midi_old" ] && [ ! -L "$_mig_midi_old" ] && [ -d "$DBX_DIR" ] && [ ! -e "$DBX_DIR/MIDI" ] && [ ! -L "$DBX_DIR/MIDI" ]; then
    mv "$_mig_midi_old" "$DBX_DIR/MIDI" && _mig="${_mig:+$_mig; }MIDI exports moved from $_mig_midi_old into $DBX_DIR/MIDI"
  fi
  # MIGRATE-END
  # A HELD migration (it failed, or a session was live) must not create the new
  # directory: the next launch would then find both and keep the empty one.
  # Log beside the old tree instead; the launch is refused once the log is up.
  if [ -n "$_mig_hold" ]; then LOG=$DBX_DIR_OLD/launch.log; fi
  # ON A FRESH INSTALL THIS DIRECTORY DOES NOT EXIST YET: the first-launch
  # bootstrap creates it further down. Without it the redirect below fails, and
  # this launch -- the launcher AND Move, which inherits this output -- logs
  # nowhere. That is not only a lost log: move-loaded-set-reader reads Move
  # lines out of launch.log to learn which set Move opened, so the first
  # project load of every fresh install timed out back to the picker (the
  # second launch, with the directory in place, worked).
  [ -n "$_mig_hold" ] || mkdir -p "$DBX_DIR"
  # Capped: Move prints a memory line every minute into this log for the whole
  # session, so past 1 MB it becomes launch.log.1 (one previous kept).
  [ "$(wc -c < "$LOG" 2>/dev/null || echo 0)" -gt 1048576 ] && mv -f "$LOG" "$LOG.1"
  exec >>"$LOG" 2>&1
  echo "=== davebox host launch $(date) ==="

  # Phase timestamps. The launch is a sequence of steps whose costs are not
  # obvious from reading it, and "the splash takes a while" is not a question
  # anyone can answer without them -- the only timestamps this log carried came
  # from quiesce and the reaper, which write their own.
  # BusyBox date (stock AbletonOS) has no %N and prints it literally, as
  # "19:01:56.%2N": there the stamp falls back to whole seconds.
  ts() { _t="$(date +%H:%M:%S.%N | cut -c1-11)"; case "$_t" in *N*) _t="${_t%.*}" ;; esac; echo "$_t phase: $*"; }
  ts "launcher entered (entry=$DBX_ENTRY)"
  [ -n "$_mig" ] && ts "umbrella folder: $_mig"
  # The mask this session runs under (TERM is bit 14, 0x4000): proof the
  # clearing at the top of this file ran, or was not needed.
  echo "signal mask: $(sed -n "s/^SigBlk:[[:space:]]*//p" /proc/$$/status 2>/dev/null)"

  # (The move_loaded_set.txt reader starts just before the Move loop below,
  # not here -- see the note there for why the position matters.)
  # ENTRY: at BOOT we are the boot selector target — MoveLauncher exec-ed the
  # selector, which exec-ed us, so this process IS move-launcher.service, not
  # something running alongside it. Three consequences, each handled below:
  #   * there is no stock stack to quiesce or sweep (nothing has started yet);
  #   * we must NOT pause the unit — that is US, and stopping it kills the
  #     session we are trying to start;
  #   * on the way out we simply EXIT. systemd re-runs the unit, the selector
  #     runs again and boots the DEFAULT target, which is stock. That is the
  #     same "a reboot always returns to stock" promise the Tools door makes.
  at_boot() { [ "$DBX_ENTRY" = boot ]; }

  # ⭐ ONE OWNER FOR THE UNIT RULE, not a guard at each call site. Pausing or
  # resuming move-launcher.service is ALWAYS wrong at boot — we are that unit —
  # and there are several call sites, on paths that are easy to add to. A
  # per-site guard is a rule you have to remember; this is one you cannot
  # forget, and a new call site inherits it. Every pause/resume goes through
  # here; test_boot_target_second_door.sh fails the build if a call goes
  # straight to the helper again (a bare HEAL pause/resume).
  # ⚠ STOCK ABLETONOS HAS NO SYSTEMD. There /etc/init.d/move starts MoveLauncher
  # ONCE with start-stop-daemon and nothing restarts it, so there is no
  # watchdog to stand down: once the sweep kills the stock stack it stays down,
  # and the caller (the stock launch-standalone.sh) restarts Move itself when
  # we exit. Asking the helper anyway ran systemctl, got "not found", and the
  # launcher refused to start -- on every stock Move (measured on AbletonOS
  # v3.18, firmware 2.1.0). Same path as the SYSTEMCTL constant in the helper.
  unit() {
    if at_boot; then echo "boot entry: skipping move-launcher $1 (the unit is us)"; return 0; fi
    if [ ! -x /usr/bin/systemctl ]; then
      echo "no systemd (stock AbletonOS): nothing supervises MoveLauncher -- skipping move-launcher $1"
      return 0
    fi
    $HEAL "$@"
  }

  # Close ALL inherited FDs 3+ — we inherit the SPI device from our parent, and
  # holding it open would keep the device busy for the host we are starting.
  i=3
  while [ $i -lt 1024 ]; do
    eval "exec ${i}>&-" 2>/dev/null
    i=$((i+1))
  done

  # Refuse to start on top of a live session — by LIVENESS, not a marker.
  # A second launch is not a harmless no-op: it tears the stack down under
  # the session that is already running, and it becomes a corruption path
  # where this script rewrites set routing (the second launch would record
  # launch one, already-patched values as the "originals" to restore).
  #
  # The guard is an exclusive flock on a /dev/shm dotfile, held on fd 9 for
  # the life of this supervisor (children inherit it, so the lock outlives
  # us only while session processes do). A crash releases it automatically
  # and a reboot clears /dev/shm by construction — no staleness protocol,
  # nothing to remember to delete. The PID payload is for observers (the
  # shadow UI and the installer check /proc/<pid>) and for humans.
  # ⚠ The path is a DOTFILE so the /dev/shm/dbxhost-* wipes below can never
  # delete the locked inode (a second launcher would then lock a fresh file
  # at the same path and the guard is gone). Must match DBX_SESSION_LOCK in
  # config.sh — pinned by check-config.sh.
  # NOTE: taken AFTER the FD-close loop above, which would close fd 9.
  # Open O_APPEND, not O_TRUNC: a REFUSED launch must not empty the live
  # session PID payload as a side effect of merely opening the file.
  exec 9>>/dev/shm/.dbxhost-session.lock
  if ! flock -n 9; then
    echo "a standalone session is already live (lock held) — refusing to launch"
    exit 1
  fi
  : > /dev/shm/.dbxhost-session.lock
  printf "%s\n" "$$" >&9

  # (The watchdog stand-down moved BELOW the kill sweep, 2026-08-15. It used
  # to run here — but the stock stack is alive at this point now that
  # launch-standalone.sh no longer pre-kills it, and `systemctl stop` TERMs
  # the whole cgroup: shadow_ui would die before quiesce ever saved it. The
  # sweep leaves the unit empty, so the stop below is instant and cancels any
  # restart systemd already scheduled.)

  # A refusal AFTER this point leaves the watchdog paused — and once the kill
  # loop below has run, the stock stack is dead too, so a bare exit strands
  # the device frozen on its last drawn frame with nothing supervising it.
  # Every later refuse path resumes the watchdog on the way out so systemd
  # revives stock Move. (Observed on hardware 2026-08-10: set-swap enter
  # failed and the bare-exit refusal froze the device until an SSH rescue.)
  refuse() {
    echo "$1 — refusing to launch"
    # ⚠ Undo the library swap on the way out, ALWAYS. Since 2026-08-12 the swap
    # is a bind mount, so a refusal after `enter` would otherwise strand the
    # user looking at OUR library instead of their own sets — with stock Move
    # about to be revived on top of it by the resume below. `exit` is
    # idempotent and converges from any state, so calling it unconditionally
    # here is both correct before `enter` (a no-op) and after it.
    # ⭑ Placed in refuse() rather than at each call site on purpose: a new
    # refusal path added later inherits the cleanup instead of forgetting it.
    sh "$DBX_DIR/scripts/set-swap.sh" exit >/dev/null 2>&1 || true
    # ENTRY: only the TOOLS door has a paused unit to put back. At boot the unit
    # was never paused (it is us), and resuming it here would ask systemd to
    # start a SECOND MoveLauncher alongside the one we are running inside.
    # Exiting is the restore path at boot: systemd re-runs the unit and the
    # selector boots the default target.
    # A refused Tools launch must fall back to stock too, not come round as a
    # boot-door session: date it like a quit (QUIT ALWAYS LANDS IN STOCK).
    at_boot || date +%s > "$DBX_DIR/quit-to-stock" 2>/dev/null || true
    # A refusal before the sweep leaves the MoveLauncher that quiesce HELD
    # stopped, and the resume below is a no-op on a unit that still has it.
    # Let it run again so it brings Move back.
    at_boot || pkill -CONT -x MoveLauncher 2>/dev/null || true
    unit --resume-launcher || true
    exit 1
  }

  # A held umbrella-folder move (MIGRATE-BEGIN above) refuses HERE, once the
  # log is up and refuse() exists: carrying on would let bootstrap lay a second,
  # empty install at the new path beside the real one. Nothing has been touched
  # yet, and the next launch tries the move again.
  [ -n "$_mig_hold" ] && refuse "umbrella folder not moved ($_mig)"

  # (The old /data marker standalone_active is retired — the lock above IS
  # the "session running" signal now, and readers probe its PID for
  # liveness. Clear any marker an older launcher left so no stale copy can
  # confuse a build that predates the retirement.)
  rm -f "$DBX_DIR/standalone_active"
  # A power-off request belongs to the session that wrote it. One a crashed
  # session left must never power the Move off at the end of THIS one.
  rm -f "$DBX_DIR/poweroff-request"

  # ZERO-SSH INSTALL (2026-09-05). If the helper is not blessed or the install
  # dir is not there, the launcher module payload installs it: bless first via
  # stock heal (schwung#419), then the payload. Runs
  # BEFORE anything touches the stock stack, so a refusal leaves stock exactly
  # as it was. Cheap stats on every other launch. A stock/catalog reinstall of
  # the module can un-setuid the helper, so this is not a first-run check.
  MOD=/data/UserData/schwung/modules/tools/davebox-sa
  # ⚠ TWO DIFFERENT SITUATIONS (device, 2026-09-06). An install that merely lost
  # its blessed helper (a stock reinstall resets the bit) is RE-BLESSED here,
  # in place, from the helper it already has -- the payload is NOT consulted:
  # the module dir may carry an old catalog payload, and handing it to
  # bootstrap.sh laid 0.1.0 over a developer build. With an install present,
  # bootstrap.sh runs only AFTER the re-bless, for its guarded upgrade rule.
  if [ -x "$DBX_DIR/schwung" ] && [ -f "$DBX_DIR/sa-build.json" ]; then
    if [ ! -u "$HEAL" ]; then
      ts "helper not blessed, install present -- re-blessing in place (no payload)"
      if [ ! -f "$MOD/bin/heal.new" ]; then
        if [ -f "$HEAL" ]; then cp -f "$HEAL" "$MOD/bin/heal.new"
        elif [ -f "$MOD/payload/bin/heal" ]; then mkdir -p "$MOD/bin" && cp -f "$MOD/payload/bin/heal" "$MOD/bin/heal.new"
        else refuse "no helper to re-bless ($HEAL missing and no payload/bin/heal)"; fi
      fi
      [ -x /data/UserData/schwung/bin/schwung-heal ] && /data/UserData/schwung/bin/schwung-heal >/dev/null 2>&1 || true
      [ -u "$HEAL" ] || refuse "this stock Schwung cannot bless the helper (predates schwung#419); as root: sh $DBX_DIR/bless.sh"
      ts "re-blessed: $(ls -la "$HEAL")"
    fi
    # A RELEASE UPGRADE is laid here (2026-09-29). Installing a newer release
    # tarball over an existing install only replaced the module dir: this
    # branch re-blessed and went on, so every update kept running the FIRST
    # release it was installed from. bootstrap.sh owns the decision and is safe
    # to hand an existing install: it lays the payload only when BOTH stamps
    # are releases and the payload is NEWER -- a dev stamp is never replaced
    # and a release never downgraded (the 2026-09-06 incident above).
    if [ -f "$MOD/payload/scripts/bootstrap.sh" ]; then
      sh "$MOD/payload/scripts/bootstrap.sh" || refuse "bootstrap refused -- see the lines above"
    fi
  else
    ts "no install at $DBX_DIR -- bootstrap (helper blessed: $([ -u "$HEAL" ] && echo yes || echo no))"
    if [ -f "$MOD/payload/scripts/bootstrap.sh" ]; then
      sh "$MOD/payload/scripts/bootstrap.sh" || refuse "bootstrap refused -- see the lines above"
    else
      refuse "no install and no payload to install from ($MOD/payload)"
    fi
    ts "bootstrap done"
  fi


  # OBSERVE the stack rather than assuming it, because which variant of
  # launch-standalone.sh is installed decides what we inherit (see the header).
  #
  #   ALIVE  -- quiesce first: shadow_ui saves host state only when it sees
  #             should_exit, and quiesce also SIGSTOPs MoveOriginal so native
  #             Move cannot repaint the surface once shadow_ui goes. The panel
  #             and LEDs then hold the stock menu until our splash.
  #   DEAD   -- stock pre-killed it. There is nothing to save and nothing to
  #             freeze, and move-launcher.service will RESPAWN the whole stack
  #             under us (Restart=on-failure) while we are still setting up --
  #             which boots native Move onto its set picker on top of our
  #             launch. So stand the watchdog down FIRST, before anything else,
  #             and let the sweep below clear whatever it already respawned.
  #
  # ⚠ The watchdog stand-down normally lives BELOW the sweep (moved there
  # 2026-08-15) precisely because stopping the unit TERMs its whole cgroup and
  # would kill shadow_ui before it saved. That reasoning only holds while
  # shadow_ui is ALIVE, which is why this branch is safe: there is no shadow_ui.
  if at_boot; then
    # ENTRY: nothing has started yet — no stack to save, nothing to freeze, and
    # no watchdog to stand down (see at_boot above). The sweep below is left to
    # run: at boot it finds nothing and costs one pidof.
    echo "entry: BOOT selector — no stock stack exists yet"
  elif pidof MoveOriginal >/dev/null 2>&1 || pidof shadow_ui >/dev/null 2>&1; then
    echo "entry: stock stack is alive -- quiesce then tear down"
    sh "$DBX_DIR/scripts/quiesce-stock.sh"
  else
    echo "entry: stock stack already gone (caller pre-killed it) -- pausing the watchdog before it respawns"
    unit --pause-launcher || \
      echo "WARNING: could not pause move-launcher early; a respawn may flash native Move"
  fi

  # NO DAVE ON A COLD LAUNCH, from ANY door (Josh 2026-09-27, after booting from
  # the picker: "daves should only unwrap on project load"). The host splash
  # deals a Dave unless it finds a fresh stage-1 marker, and only
  # quiesce-stock.sh used to write one -- so the boot door and the
  # stock-pre-killed Tools door (neither runs quiesce) both unwrapped a Dave.
  # Written HERE, after the entry branch, it covers all three. Only a cold
  # launch reaches this line: the project-load relaunch restarts Move from the
  # supervisor loop below and never passes here, so it still deals its Dave.
  printf "%s skip\n" "$(date +%s)" > "$DBX_DIR/splash-stage1.txt" 2>/dev/null || true

  # Check every seam we have on the stock tree and say so in this log. Runs
  # here, after the entry branch has settled the stack and before we build the
  # session, so its findings sit immediately above the launch they describe.
  # ⚠ It ALWAYS exits 0: it reports, it never refuses. A degraded session the
  # user can work in beats a correct one that will not start.
  # ⚠ BACKGROUNDED, and that is the point. It md5s every owned file, so it costs
  # real time on this hardware -- and it sits in front of the SPLASH, where the
  # user is watching nothing happen. Nothing in the launch depends on its result
  # (it reports, it never refuses), so there is no reason for it to be on the
  # critical path. Its findings land in this log a moment later.
  ts "preflight (background)"
  ( DBX_DIR="$DBX_DIR" sh "$DBX_DIR/scripts/preflight.sh" "$LOG" || true ) &

  # The one and only teardown of the stock stack (launch-standalone.sh no
  # longer pre-kills it). The frozen MoveOriginal ignores the TERM phase and
  # dies on the KILL phase -- that is expected, not a leak.
  # schwung-manager is in the list to catch the STOCK manager (same binary
  # name, spawned by shim-entrypoint.sh): it holds :7700 and reads the stock
  # /schwung-* segments, so left alive it answers the browser with the wrong
  # host. The stock pid file goes too, or the stock "already running" check
  # misfires on pid reuse when stock returns.
  # (NOTE for editors: this whole session body is ONE single-quoted bash -c
  # string -- a bare apostrophe anywhere in it, even in a comment, ends the
  # string and the script stops parsing.)
  SWEEP_NAMES="MoveMessageDisplay MoveLauncher Move MoveOriginal schwung shadow_ui link-subscriber schwung-manager display-server seq-midi-bridge schwung-stt"
  # ⚠⚠ ENTRY: AT BOOT, MoveLauncher IS OUR OWN SUPERVISOR — NEVER SWEEP IT.
  # The unit is Type=simple / KillMode=process / Restart=on-failure with
  # RestartSec=2s. MoveLauncher is still the unit main process when the selector
  # hands over, so killing it by name reads to systemd as the service failing:
  # two seconds later it starts a FRESH MoveLauncher, and because KillMode is
  # `process` our tree is NOT torn down with it. The result is two stacks on one
  # SPI device, which is the "communication error" then freeze Josh hit on the
  # first boot test (2026-09-12, device: our Move at 01:00:19.50, systemd
  # restart at 01:00:21, NRestarts=1, our launcher orphaned to init).
  # ⭑ The plan predicted "at boot the sweep finds nothing". It finds exactly the
  # one process that must survive.
  # `Move` goes too: /opt/move/Move is the selector, our own ancestor image.
  SWEEP_WAIT_NAMES="MoveMessageDisplay MoveLauncher Move MoveOriginal schwung shadow_ui"
  if at_boot; then
    SWEEP_NAMES="MoveMessageDisplay MoveOriginal schwung shadow_ui link-subscriber schwung-manager display-server seq-midi-bridge schwung-stt"
    SWEEP_WAIT_NAMES="MoveMessageDisplay MoveOriginal schwung shadow_ui"
    echo "boot entry: MoveLauncher and Move held OUT of the sweep (they are our own supervisor)"
  fi
  # ⭑ ASK ONCE before walking the list. Each per-name pidof is a process spawn,
  # and on this hardware nine of them cost real time -- in front of the splash,
  # where the user is watching nothing happen. When stock has already pre-killed
  # the stack (the v1.0.0 path) there is usually nothing here at all, so the
  # common case now costs ONE spawn instead of nine. The per-name walk is kept
  # for the case where there IS something, because its log line names what it
  # killed and that has been worth having.
  if pidof $SWEEP_NAMES >/dev/null 2>&1; then
  for name in $SWEEP_NAMES; do
    pids=$(pidof $name 2>/dev/null || true)
    if [ "$name" = MoveLauncher ] && [ -n "$pids" ]; then
      # quiesce-stock.sh HELD it (SIGSTOP) so it could not report the
      # graceful Move exit as "Move crashed". A held process only queues a
      # TERM, so end a held one with KILL, before it can run again.
      for p in $pids; do
        if [ "$(cut -d" " -f3 /proc/$p/stat 2>/dev/null)" = T ]; then
          echo "KILL MoveLauncher $p (held by quiesce)"; kill -9 $p 2>/dev/null || true
          pids=$(echo " $pids " | sed "s/ $p / /; s/^ *//; s/ *$//")
        fi
      done
    fi
    if [ -n "$pids" ]; then echo "TERM $name $pids"; kill $pids 2>/dev/null || true; fi
  done
  fi
  # ⭑ WAIT FOR THEM TO GO, do not sleep a flat second. This was `sleep 1`
  # unconditionally, which cost a full second on EVERY launch -- including the
  # now-common case where stock has already pre-killed the stack and the only
  # things here are our own sidecars, which exit immediately. That second sits
  # in front of the splash, where the user is watching nothing happen. The
  # ceiling is unchanged, so a process that will not die is still given exactly
  # as long as it always was.
  # ⚠ ONE pidof call for the whole list, not one per name. The first version of
  # this loop asked per-name -- nine process spawns per iteration, up to twenty
  # iterations -- and measured SLOWER than the flat `sleep 1` it replaced (2.2 s
  # of sweep on device). pidof takes multiple names and answers for all of them
  # in a single spawn.
  # ⚠ WAIT ONLY FOR THE ONES THAT ACTUALLY SHUT DOWN ON TERM. The grace period
  # exists for shadow_ui, whose main loop saves host state when it sees
  # should_exit, and for Move. The sidecars below do NOT handle SIGTERM at all
  # and only ever die on the KILL pass -- so waiting for them burned the FULL
  # budget on every launch (measured on device: swept=40, the ceiling, ~1.4 s,
  # sitting directly in front of the splash) to achieve nothing. They are
  # stateless: link-subscriber re-attaches, display-server serves the browser
  # mirror, schwung-manager is a web server. Nothing is lost by killing them.
  _swept=0
  while [ "$_swept" -lt 40 ]; do
    pidof $SWEEP_WAIT_NAMES >/dev/null 2>&1 || break
    sleep 0.025
    _swept=$((_swept + 1))
  done
  ts "processes gone (swept=$_swept)"
  if pidof $SWEEP_NAMES >/dev/null 2>&1; then
  for name in $SWEEP_NAMES; do
    pids=$(pidof $name 2>/dev/null || true)
    if [ -n "$pids" ]; then echo "KILL $name $pids"; kill -9 $pids 2>/dev/null || true; fi
  done
  fi
  # Reap ORPHANED crash handlers. XCrashpadHandler outlives the Move that
  # started it -- it is reparented to init and sits there forever, one per
  # swept Move, and it is not in the name list above because killing a LIVE
  # Move handler would take away crash reporting for the Move we are about to
  # run. Found 2026-08-25: a handler from the boot-era stock Move, still
  # resident after 19 hours.
  #
  # Safe HERE and only here: Move has just been killed, so every handler left
  # is an orphan by definition. PPid 1 is the test, so a handler belonging to
  # anything still running is never touched.
  for _cp in $(pidof XCrashpadHandler 2>/dev/null || true); do
    _pp=$(awk "{print \$4}" /proc/$_cp/stat 2>/dev/null || echo 0)
    if [ "$_pp" = "1" ]; then echo "reap orphan XCrashpadHandler $_cp"; kill -9 $_cp 2>/dev/null || true; fi
  done
  rm -f /data/UserData/schwung/schwung-manager.pid
  ts "stack swept"
  sleep 0.1

  # Stand the watchdog down NOW, tight behind the sweep. move-launcher.service
  # is systemd-supervised with Restart=on-failure, so the MoveLauncher kill
  # above already started its restart clock; `systemctl stop` on the emptied
  # unit is instant, cancels that pending restart, and keeps stock from
  # respawning alongside us on /dev/ablspi0.0. We are ableton and cannot stop
  # a unit, so davebox-heal (setuid root, hardcoded unit name) does it.
  # Runs AFTER quiesce by design: stopping the unit TERMs its whole cgroup,
  # which would have killed shadow_ui before it saved.
  # ENTRY: the TOOLS door only. At boot this process IS move-launcher.service
  # (MoveLauncher exec-ed the selector, the selector exec-ed us), so stopping
  # the unit stops US — the session would die here, and systemd would restart
  # the unit into the selector, giving a boot loop rather than a launch.
  # Nothing needs pausing either: the unit cannot respawn a stock stack
  # alongside us while we are the thing it is running.
  if ! unit --pause-launcher; then
    refuse "could not pause move-launcher (stock would respawn alongside us)"
  fi

  # DIRECT BOOT into the tool (v3 model): the session opens in the module on
  # the last project, and project selection is the modules OWN pad picker —
  # the set-select gate survives only as a headless actuator the module arms
  # for switches (shadow_select_arm(pad)). No boot-time picker: the earlier
  # boot select phase made the half-controlled native Move UI a user surface
  # and the seams showed. Two files because the mechanism is split: the shim
  # raises open_tool_cmd when boot_tool.json exists (which also turns the
  # shadow display ON), and the shadow UI reads the tool from
  # open_tool_cmd.json. Writing the latter under the STOCK tree is deliberate:
  # that path is a hardcoded literal in the shared UI code, and the file is a
  # transient command, which is exactly what stock uses it for.
  # WARNING: double quotes only, and no apostrophes anywhere in this block --
  # not even in a comment. The whole body is wrapped in a single-quoted
  # setsid bash -c argument, so one stray single quote closes it early and
  # everything after is reparsed as garbage. It fails silently, because the
  # launcher is detached. This exact comment has broken the block before.
  BOOT_JSON="{\"tool_id\": \"davebox-sound\", \"file_path\": \"\"}"
  rm -f "$DBX_DIR/select_list.json" "$DBX_DIR/select_hook_result.json"
  echo "$BOOT_JSON" > "$DBX_DIR/boot_tool.json"
  echo "$BOOT_JSON" > /data/UserData/schwung/open_tool_cmd.json
  # Fresh-session marker: the module opens its project picker over the boot
  # project when this is present (and consumes it). The relaunch branch
  # removes it so an in-session switch or rewire never re-asks.
  printf 1 > "$DBX_DIR/fresh_session"


  # Sidecar pid files name processes the sweep above just killed. Leaving them
  # is not harmless: the shim adopts a live pid it finds there instead of
  # starting its own sidecar, and a pid can outlive its session — a
  # link-subscriber from the STOCK stack survived into a session this way
  # (2026-08-13), so the session ran with no subscriber of its own, no
  # <prefix>-link-in segment, no Move audio in the mixer, and every Move FX bus
  # control inert with nothing in any log to say why.
  # ⚠ The relaunch and exit paths already did this; ENTRY did not, which is the
  # one that matters most — it is the only path that inherits another stack.
  rm -f "$DBX_DIR/shadow_ui.pid" "$DBX_DIR/link_sub.pid"

  pids=$(fuser /dev/ablspi0.0 2>/dev/null || true)
  if [ -n "$pids" ]; then echo "SPI holders $pids"; kill -9 $pids 2>/dev/null || true; sleep 0.5; fi

  # Both namespaces. launch-standalone.sh does NOT do this, and stale rings hang
  # slots on reattach — a partial teardown leaves pointers that outlive it.
  rm -f /dev/shm/schwung-* /dev/shm/dbxhost-*

  # Design-B project workspace: this session sees ITS OWN set library, never
  # the users native sets. Recover first (a hard reboot mid-session clears the
  # mounts but leaves the swap marker in a non-none phase; this is the ONE
  # recovery — there is no boot unit any more), then swap in. A failed swap refuses the launch — starting a
  # session over a half-swapped library would mix the two worlds.
  if [ -x "$DBX_DIR/scripts/set-swap.sh" ]; then
    sh "$DBX_DIR/scripts/set-swap.sh" recover || refuse "set-swap recover failed"
    # ⭐ Projects live in $DBX_DIR/projects/; the library is a view of symlinks
    # onto it. This moves anything still living IN the library into the store
    # (the one-time migration off the old layout, resumable and idempotent)
    # and then makes the library show exactly one slot per project. It runs
    # HERE — after recover, before enter — because that is the window where
    # Move is down and the library is at its own path, not under the mount.
    # ⚠ Not fatal: a library that cannot be synced still opens whatever slots
    # it already has, which is a better failure than refusing to launch.
    sh "$DBX_DIR/scripts/project-cmd.sh" library-sync || \
      echo "WARNING: library sync failed — continuing"
    # First run: seed the STORE with the wired-correctly template project.
    # ⚠ "First run" means NO PROJECT, not an empty directory — and it is asked
    # of the store, where a project is a real directory and nothing else lives.
    # (The library could never answer this: it also carries a DO-NOT-EDIT
    # notice for the file surfaces we cannot filter, and now symlinks too.)
    if [ -d "$DBX_DIR/sets/template" ] && [ -z "$(ls -d "$DBX_DIR/projects"/*/ 2>/dev/null)" ]; then
      # Born through new-at, the SAME path as a project made from the picker,
      # so the seed has the one project shape (a fixed song folder and a name
      # tag) with nothing hand-rolled here to drift from it. Pad 0; new-at
      # also gives it its slot (library-sync) before Move enumerates.
      # SETTINGS_JSON: this runs BEFORE enter binds the session settings, so
      # the default path is still the users own Move settings -- a new project
      # clears Full Velocity, and that must land in the session copy (absent on
      # a first launch; set-swap seeds it with Full Velocity off).
      SETTINGS_JSON="$DBX_DIR/settings/Settings.json" \
        sh "$DBX_DIR/scripts/project-cmd.sh" new-at 0 || \
        echo "WARNING: could not seed the first project — continuing"
      echo "seeded first project on pad 0 from template"
    fi
    sh "$DBX_DIR/scripts/set-swap.sh" enter || {
      echo "set-swap enter failed — restoring"
      sh "$DBX_DIR/scripts/set-swap.sh" recover || true
      refuse "set-swap enter failed"
    }
    # Move mixer invariant, swept over the whole library while Move is NOT
    # running — the only window where its set files can be rewritten without
    # being clobbered by its own save on exit. Every Move track ends up unity,
    # unmuted, unsoloed, because the session mixes those instruments through
    # its FX buses and a set-level mute is invisible there. Creation already
    # guarantees it; this repairs projects that predate the rule, and any track
    # muted from Move during an earlier session. Parse-only unless something is
    # actually wrong, so it costs nothing on a healthy library.
    sh "$DBX_DIR/scripts/project-cmd.sh" normalize || \
      echo "WARNING: Move mixer normalize failed — continuing"
    # S3: index-collision + orphan repair, same Move-not-running window as the
    # normalize sweep above (the only window a set dir can be re-indexed or
    # moved without a live Move clobbering it). Before normalize would also
    # work; after is chosen so a project about to be quarantined is never
    # normalized first for nothing. Never deletes; only re-indexes a
    # Move-born stray or moves an orphan into sets/quarantine/<date>/.
    sh "$DBX_DIR/scripts/project-cmd.sh" repair-indices || \
      echo "WARNING: repair-indices failed — continuing"
  fi

  ts "workspace ready"
  # Mirror the shim for THIS build into /usr/lib (setuid) first. We run as
  # ableton and cannot write /usr/lib; davebox-heal is setuid-root and hardcodes
  # both paths. Refusing to launch on failure is deliberate: without a valid
  # preload MoveOriginal comes up silently WITHOUT Schwung, which is a far more
  # confusing failure than not launching at all.
  # Its output captured and echoed: stderr of the helper does not reach this log
  # in a real launch (see bootstrap.sh, step 3).
  if ! _heal_out="$($HEAL 2>&1)"; then
    [ -n "$_heal_out" ] && echo "$_heal_out"
    echo "system partition: $(df -h / 2>/dev/null | tail -n 1)"
    refuse "davebox-heal failed"     # refuse() undoes the swap
  fi

  export LD_LIBRARY_PATH=$DBX_DIR/lib:$LD_LIBRARY_PATH

  # Web manager sidecar (browser UI on :7700). Started BEFORE the host on
  # purpose: every SHM attach in it is lazy-with-retry, so an early start is
  # free and the browser is reachable while Move boots. Restarted by the
  # relaunch branch below after each SHM wipe — its mappings die with the
  # segments, same rule as every other sidecar.
  # CARRY dAVEBOx REQUEST ACROSS A MOVE RESTART.
  #
  # A request NEVER survives a relaunch on its own, and believing it did cost a
  # user-visible bug that outlived two fixes (device, 2026-09-21): the still
  # live shim polls and CONSUMES intended_set.txt within ~1.4 s of the pick,
  # about a second before the relaunch below kills it. The next session then
  # starts with no request, never arms, and so can never confirm what Move
  # opened -- Move loaded exactly the right project and the host never said so,
  # which dAVEBOx reads as "nothing is open" and answers with the picker.
  #
  # So on the relaunch route dAVEBOx writes relaunch_request.txt instead, which
  # no shim reads, and this installs it as the NEXT session request. The
  # appended 0 is the reader counter this request is measured against: the same
  # loop iteration clears move_loaded_set.txt before starting Move, and the
  # reader takes its counter from that file, so this run first load is always
  # 1 and 1 > 0 holds by construction rather than by timing.
  #
  # Do NOT sample the counter here instead. It would read the PREVIOUS Move run
  # number, which the clear is about to reset, and every relaunch would judge
  # its own answer stale forever.
  #
  # dAVEBOx stays the single AUTHOR: this copies the record, it never writes
  # one of its own. Two request records that can disagree is the exact shape
  # deleted on 2026-09-16.
  #
  # The same record is then left for dAVEBOx itself, as relaunch_pick.txt. The
  # module restarts too, so without it the new one knows a project is open but
  # not that anybody asked for it, and puts the picker up over the project that
  # was just picked. It reads the record once and blanks it.
  install_relaunch_request() {
    rm -f "$DBX_DIR/intended_set.txt" "$DBX_DIR/relaunch_pick.txt"
    if [ -f "$DBX_DIR/relaunch_request.txt" ]; then
      { cat "$DBX_DIR/relaunch_request.txt"; echo 0; } > "$DBX_DIR/intended_set.txt.tmp" \
        && mv -f "$DBX_DIR/intended_set.txt.tmp" "$DBX_DIR/intended_set.txt"
      mv -f "$DBX_DIR/relaunch_request.txt" "$DBX_DIR/relaunch_pick.txt"
      echo "installed relaunch request for $(sed -n 1p "$DBX_DIR/intended_set.txt") (n0=0)"
    fi
  }

  start_manager() {
    mgr_log="$DBX_DIR/manager.log"
    if [ -f "$mgr_log" ] && [ "$(wc -c < "$mgr_log" 2>/dev/null || echo 0)" -gt 102400 ]; then
      tail -c 102400 "$mgr_log" > "$mgr_log.tmp" 2>/dev/null && mv "$mgr_log.tmp" "$mgr_log"
    fi
    if [ -x "$DBX_DIR/schwung-manager" ]; then
      # The file browser opens with links to the exports and MIDI folders; made
      # here so the links are there before the first export (the manager shows
      # a shortcut only when its folder exists).
      mkdir -p "$DBX_DIR/davebox-exports" "$DBX_DIR/MIDI" 2>/dev/null || true
      "$DBX_DIR/schwung-manager" -port 7700 -roots /data/UserData/ \
        -base "$DBX_DIR" -file-shortcuts "dAVEBOx exports=$DBX_DIR/davebox-exports,dAVEBOx MIDI=$DBX_DIR/MIDI" \
        >>"$mgr_log" 2>&1 &
      echo "started schwung-manager ($!)"
    fi
    # OLED mirror source (SSE on :7681, proxied by the manager at /mirror).
    # Costs nothing until a viewer opens the page: the shim only copies
    # frames while shadow_control display_mirror is set, and the manager
    # sets that when /mirror is opened.
    if [ -x "$DBX_DIR/display-server" ]; then
      "$DBX_DIR/display-server" >/dev/null 2>&1 &
      echo "started display-server ($!)"
    fi
    # The Bluetooth radio follows the saved menu choice, and the menu row
    # shows only where a controller exists. Backgrounded: powering the radio
    # can take a second and nothing here waits on it.
    if [ -f "$DBX_DIR/scripts/bluetooth-cmd.sh" ]; then
      sh "$DBX_DIR/scripts/bluetooth-cmd.sh" apply >/dev/null 2>&1 &
    fi
    # Paired Bluetooth LE MIDI devices <-> external MIDI. Idle
    # until bluetoothd exposes a device as a sequencer port. Kept off core 3.
    if [ -x "$DBX_DIR/seq-midi-bridge" ] && [ -e /dev/snd/seq ]; then
      taskset 0x7 "$DBX_DIR/seq-midi-bridge" >/dev/null 2>&1 &
      echo "started seq-midi-bridge ($!)"
    fi
  }
  start_manager

  # BARE SONAME, never a path. MoveOriginal carries file capabilities, so it
  # runs AT_SECURE, where glibc silently drops any LD_PRELOAD entry containing a
  # slash and honours only bare names from standard directories carrying the
  # setuid bit. An absolute path here fails with no error anywhere.
  # NOT exec: we need to regain control when the davebox host exits so the
  # watchdog can be put back. Leaving it stopped would mean stock Move is
  # unsupervised until the next reboot.
  # Supervisor loop: MoveOriginal exiting normally ends the session, BUT an
  # in-session project switch needs Move restarted IN PLACE (new
  # currentSongIndex). The host requests that by writing relaunch_requested
  # before letting Move exit; we consume the marker and go again. Everything a
  # fresh entry needs (boot_tool.json, the open-tool command, the splash
  # guard, heal) is still in place, and the session lock stays held — same
  # supervisor. The SHM wipe between iterations is the same stale-ring hygiene the
  # session entry does.
  # ENTRY: tell the boot selector watchdog we came up. It also runs a pid check —
  # 15 s after handover it tests the pid it exec-ed, which is this shell, alive
  # for the whole session in setsid --wait below — so this is belt and braces.
  # It is worth having: three failed boots trip a FORCED picker, and a strike
  # wrongly recorded is a strike that never decays.
  if at_boot; then
    touch /data/UserData/boot-targets/davebox/healthy 2>/dev/null || true
    ts "boot: healthy marked"
  fi

  rm -f "$DBX_DIR/relaunch_requested"
  # A request from a CRASHED session must never be judged against a cold boot
  # load: it would name a project nobody asked for this time round.
  rm -f "$DBX_DIR/intended_set.txt" "$DBX_DIR/relaunch_request.txt" "$DBX_DIR/relaunch_pick.txt"

  # S1: background reader that distills MoveOriginal own "About to load ..."
  # boot line into $DBX_DIR/move_loaded_set.txt (contract and lifecycle at the
  # top of move-loaded-set-reader.sh). ONE per session, alive across every
  # relaunch below. Its position is load-bearing:
  #   * AFTER the session lock -- started before it, a REFUSED second launch
  #     left a second reader running beside the live session;
  #   * AFTER the inherited-FD close loop -- started before it, the reader and
  #     its tail held the SPI device our parent passed us;
  #   * AFTER every refuse() -- nothing below this line exits before the
  #     explicit stop on the exit path;
  #   * fd 9 closed for it (9>&-) so it can never hold the session lock.
  # It is given this shell pid as its OWNER and stops itself when that pid is
  # gone, so even an exit path that forgets it (or a killed supervisor) cannot
  # leave it running into the stock session the boot door execs to.
  _mlsr_pid=""
  if [ -f "$DBX_DIR/scripts/move-loaded-set-reader.sh" ]; then
    sh "$DBX_DIR/scripts/move-loaded-set-reader.sh" "$LOG" "$DBX_DIR/move_loaded_set.txt" "$$" 9>&- &
    _mlsr_pid=$!
  fi
  while :; do
    # (No second LED blank leg here — it was removed 2026-08-24 after shipping
    # twice without darkening anything. Writing note-offs down OUR ring cannot
    # work during boot: the shim drains the ring into the outgoing mailbox and
    # then shim_select_blank_move_leds strips EVERY cable-0 LED write from it
    # while boot_tool_led_blank is armed — ours included. The blank has to
    # happen while STOCK still owns the surface, which is leg 1 in
    # quiesce-stock.sh; from the freeze onward the strip is what keeps the pads
    # dark, because there is nothing left to repaint them.)
    # S1: clear the reader outfile before EVERY Move start (first boot and
    # every relaunch) -- a value the reader wrote for a PREVIOUS Move process
    # must never be read as belonging to this one. S9: its history sibling
    # (move_loaded_history.txt, written by move-loaded-set-reader.sh) shares
    # the same lifecycle -- clear it alongside so a fallback log line never
    # mixes loads from two different Move processes.
    rm -f "$DBX_DIR/move_loaded_set.txt" "$DBX_DIR/move_loaded_history.txt"
    # WHICH HOST: a project runs with Move or without it (project_mode.py). Asked
    # here, before every start, because a switch between the two kinds is a
    # relaunch and this is the only place both a first start and a relaunch pass
    # through. No answer, or no stand-in installed, means Move: it can open any
    # project.
    _host_mode="$(sh "$DBX_DIR/scripts/project-cmd.sh" host-mode 2>/dev/null || true)"
    case "$_host_mode" in
      "native "*)
        if [ -x /usr/lib/davebox-native/MoveOriginal ]; then _native=1; else
          _native=0; echo "WARNING: this project runs without Move, but the native host is not installed: opening it with Move"
        fi ;;
      *) _native=0 ;;
    esac
    if [ "$_native" = 1 ]; then
      # With no Move there is no "About to load" line for the reader to distill,
      # so the answer is written here, in the reader format: load 1, the slot,
      # the song folder. The reader never competes for the file, because that
      # line is the only thing it acts on.
      echo "1 ${_host_mode#native }" > "$DBX_DIR/move_loaded_set.txt.tmp" \
        && mv -f "$DBX_DIR/move_loaded_set.txt.tmp" "$DBX_DIR/move_loaded_set.txt"
      ts "starting the native host (no Move)"
      echo "run LD_PRELOAD=davebox-shim.so /usr/lib/davebox-native/MoveOriginal"
      env LD_PRELOAD=davebox-shim.so /usr/lib/davebox-native/MoveOriginal
    else
      ts "starting Move"
      echo "run LD_PRELOAD=davebox-shim.so /opt/move/MoveOriginal"
      env LD_PRELOAD=davebox-shim.so /opt/move/MoveOriginal
    fi
    if [ -f "$DBX_DIR/relaunch_requested" ]; then
      rm -f "$DBX_DIR/relaunch_requested"
      # Kill the session sidecars BEFORE wiping SHM. They survive MoveOriginal
      # (separate processes), and rm on a mapped file does not invalidate
      # mappings — an un-killed shadow_ui keeps running the module against the
      # DELETED segments, invisible to the fresh stack, while the new shim
      # sees its stale pid file and never respawns it (observed on hardware
      # 2026-08-06: session alive, module apparently loaded, controls dead).
      # Same name list as the session entry above. schwung-manager dies here
      # too — its SHM mappings would otherwise outlive the wipe below and keep
      # pointing at deleted segments; the browser reconnects to the fresh one.
      for name in MoveMessageDisplay Move schwung shadow_ui link-subscriber schwung-manager display-server seq-midi-bridge; do
        pids=$(pidof $name 2>/dev/null || true)
        [ -n "$pids" ] && kill $pids 2>/dev/null || true
      done
      sleep 1
      for name in MoveMessageDisplay Move schwung shadow_ui link-subscriber schwung-manager display-server seq-midi-bridge; do
        pids=$(pidof $name 2>/dev/null || true)
        [ -n "$pids" ] && kill -9 $pids 2>/dev/null || true
      done
      # Leftovers a module FORKED inside Move (JE-8086 emulator stages) keep
      # the dead Move name and hold locks stock then trips on; they are found
      # by SESSION, not name -- see reap-session.sh.
      sh "$DBX_DIR/scripts/reap-session.sh" "$$" 9>&- || true
      rm -f "$DBX_DIR/shadow_ui.pid" "$DBX_DIR/link_sub.pid"
      rm -f /dev/shm/dbxhost-*
      start_manager
      # Apply the requested project index NOW — after Move exited. Writing it
      # earlier loses: the dying Move saves Settings.json on SIGTERM and
      # overwrites the value with its own stale in-memory index, so the fresh
      # boot lands in an unmatched set. Same ordering the host set-page change
      # uses (kill, rewrite, start).
      # Deferred set patch (select-hook wiring rewrite): applied ONLY after
      # Move exited, for the same reason as the song index below — the dying
      # process saves on SIGTERM and would clobber an earlier disk write.
      if [ -f "$DBX_DIR/relaunch_patch.sh" ]; then
        sh "$DBX_DIR/relaunch_patch.sh" || echo "WARNING: relaunch patch failed"
        rm -f "$DBX_DIR/relaunch_patch.sh"
        # Set-folder order fix (S7): a patch can rename a song folder, and the
        # new name may list after the state dir — Move would then open the
        # state dir as the set. Still inside the Move-is-down window.
        sh "$DBX_DIR/scripts/project-cmd.sh" fix-order || \
          echo "WARNING: fix-order failed — continuing"
      fi
      if [ -f "$DBX_DIR/relaunch_song_index" ]; then
        _rsi=$(cat "$DBX_DIR/relaunch_song_index")
        rm -f "$DBX_DIR/relaunch_song_index"
        case "$_rsi" in
          [0-9]*)
            sed "s/\(\"currentSongIndex\":[[:space:]]*\)-\{0,1\}[0-9][0-9]*/\1$_rsi/" \
              /data/UserData/settings/Settings.json > /data/UserData/settings/Settings.json.dbxtmp \
              && mv -f /data/UserData/settings/Settings.json.dbxtmp /data/UserData/settings/Settings.json
            # NOTHING IS WRITTEN HERE ANY MORE (2026-09-16).
            # This used to record the pad, so the host could check whether Move
            # landed on it. That was half a request: the index alone cannot say
            # WHICH project was wanted, and it was left on disk afterwards, so a
            # later in-process switch got judged against a pad nobody was asking
            # for. Two request records that can disagree, where one will do.
            # dAVEBOx now writes the whole request -- uuid, index and name --
            # at the moment of the pick, and the shim CONSUMES it, so
            # re-stating the index here would only give the two records a
            # chance to differ.
            # This used to add "that file is already on disk before this
            # relaunch and survives it untouched". It does NOT survive: the
            # live shim eats intended_set.txt ~1 s before this block runs.
            # Carrying it across is install_relaunch_request above, and the
            # record it installs is written by dAVEBOx to a DIFFERENT path for
            # exactly that reason.
            # A relaunch nobody requested a project for (the select hook
            # rewiring a set) simply leaves no request, and the machine then
            # treats whatever Move opens as what is open -- which is correct,
            # because nothing specific was asked for.
            echo "applied project index $_rsi"
            ;;
        esac
      fi
      # Still inside the Move-is-down window, and AFTER both kill sweeps above:
      # no shim is alive to eat this one.
      install_relaunch_request
      echo "relaunch requested — restarting Move within the session"
      # Every relaunch is post-selection (a project switch, or the select hook
      # rewiring a set), so DIRECT-BOOT the tool. The shadow UI already staged
      # boot_tool.json when the selection was made; re-assert it here so a
      # programmatic switch always lands straight in the module.
      #
      # EXCEPT when the requester asked to RESELECT (relaunch_reselect marker):
      # a rename issued from the boot picker restarts Move without the user
      # ever having chosen a project, so the fresh session must come back to
      # the picker, not auto-load. Re-arming fresh_session is exactly how a
      # cold entry asks for that.
      if [ -f "$DBX_DIR/relaunch_reselect" ]; then
        rm -f "$DBX_DIR/relaunch_reselect"
        printf 1 > "$DBX_DIR/fresh_session"
        echo "reselect requested — re-arming the project picker"
      else
        rm -f "$DBX_DIR/fresh_session"
      fi
      echo "$BOOT_JSON" > "$DBX_DIR/boot_tool.json"
      echo "$BOOT_JSON" > /data/UserData/schwung/open_tool_cmd.json
      continue
    fi
    break
  done
  echo "davebox host exited ($?) — restoring the watchdog"

  # S1: the reader was started once, outside this loop -- stop it with the
  # session, not with an individual Move process. Its TERM handler tears down
  # its own tail pipeline; wait so it is gone before the boot door execs on.
  # ⚠ BOUNDED. A reader that never acts on TERM (a blocked mask, see the top of
  # this file) made the unbounded wait here hang the quit forever. Two seconds,
  # then KILL -- the reader and its pipeline, whose own cleanup trap never ran.
  if [ -n "$_mlsr_pid" ]; then
    kill "$_mlsr_pid" 2>/dev/null || true
    _w=0
    while kill -0 "$_mlsr_pid" 2>/dev/null && [ "$_w" -lt 20 ]; do sleep 0.1; _w=$((_w + 1)); done
    if kill -0 "$_mlsr_pid" 2>/dev/null; then
      echo "set reader $_mlsr_pid ignored TERM -- killing it and its pipeline"
      for _c in $(pgrep -P "$_mlsr_pid" 2>/dev/null || true); do kill -9 "$_c" 2>/dev/null || true; done
      kill -9 "$_mlsr_pid" 2>/dev/null || true
    fi
    wait "$_mlsr_pid" 2>/dev/null || true
  fi
  rm -f "$DBX_DIR/move_loaded_set.txt"

  # Kill surviving sidecars on EXIT too — same reason as the relaunch branch:
  # they outlive MoveOriginal, and a stray shadow_ui keeps running against
  # deleted SHM while stock respawns its own (observed: two shadow_ui
  # processes after a session ended via Shift+Back).
  # schwung-manager included: ours must release :7700 (and its SHM mappings)
  # before the stock shim-entrypoint starts the stock manager.
  for name in MoveMessageDisplay Move schwung shadow_ui link-subscriber schwung-manager display-server seq-midi-bridge; do
    pids=$(pidof $name 2>/dev/null || true)
    [ -n "$pids" ] && kill $pids 2>/dev/null || true
  done
  sleep 1
  for name in MoveMessageDisplay Move schwung shadow_ui link-subscriber schwung-manager display-server seq-midi-bridge; do
    pids=$(pidof $name 2>/dev/null || true)
    [ -n "$pids" ] && kill -9 $pids 2>/dev/null || true
  done
  # Leftovers a module FORKED inside Move (JE-8086 emulator stages) keep
  # the dead Move name and hold locks stock then trips on; they are found
  # by SESSION, not name -- see reap-session.sh.
  sh "$DBX_DIR/scripts/reap-session.sh" "$$" 9>&- || true
  # Reap ORPHANED crash handlers. XCrashpadHandler outlives the Move that
  # started it -- it is reparented to init and sits there forever, one per
  # swept Move, and it is not in the name list above because killing a LIVE
  # Move handler would take away crash reporting for the Move we are about to
  # run. Found 2026-08-25: a handler from the boot-era stock Move, still
  # resident after 19 hours.
  #
  # Safe HERE and only here: Move has just been killed, so every handler left
  # is an orphan by definition. PPid 1 is the test, so a handler belonging to
  # anything still running is never touched.
  for _cp in $(pidof XCrashpadHandler 2>/dev/null || true); do
    _pp=$(awk "{print \$4}" /proc/$_cp/stat 2>/dev/null || echo 0)
    if [ "$_pp" = "1" ]; then echo "reap orphan XCrashpadHandler $_cp"; kill -9 $_cp 2>/dev/null || true; fi
  done
  rm -f "$DBX_DIR/shadow_ui.pid" "$DBX_DIR/link_sub.pid"

  # Swap the project library out and the users native sets back BEFORE stock
  # returns — stock must boot seeing exactly what it saw before the session.
  if [ -x "$DBX_DIR/scripts/set-swap.sh" ]; then
    sh "$DBX_DIR/scripts/set-swap.sh" exit || \
      echo "WARNING: set-swap exit failed — a reboot or the next launch will heal it"
  fi

  # Resuming the unit is what brings stock Move back, so this is the restore
  # path, not just cleanup. Our caller (launch-standalone.sh) also starts Move
  # when we exit; leave the SHM namespaces clean either way.
  rm -f /dev/shm/dbxhost-*
  # The flock on fd 9 dies with this process; remove the payload file too so
  # nothing lingers between sessions (a reboot would clear it anyway).
  rm -f /dev/shm/.dbxhost-session.lock
  # Session-scoped select/boot state: all of it dies with the session, so the
  # NEXT entry re-arms a fresh select phase (and stock never sees any of it).
  rm -f "$DBX_DIR/boot_tool.json"
  rm -f "$DBX_DIR/select_list.json" "$DBX_DIR/select_hook_result.json"
  rm -f "$DBX_DIR/fresh_session"
  rm -f "$DBX_DIR/intended_set.txt" "$DBX_DIR/relaunch_request.txt" "$DBX_DIR/relaunch_pick.txt"
  # Leave no standing open-tool command behind for the stock host to act on.
  rm -f /data/UserData/schwung/open_tool_cmd.json
  # ⭐ POWER OFF (SAVE & POWER OFF in dAVEBOx, scripts/power-off.sh). Everything
  # is down and saved by now -- the session, the set swap, the SHM -- so this
  # is the one safe moment. heal runs the command Move runs to power off
  # (/sbin/shutdown -h now) and the shutdown has the XMOS cut power. We then
  # WAIT for it rather than go on: the quit path below would bring Move back
  # (resume the unit, or return to a caller that restarts Move) in the middle
  # of the shutdown. Bounded: if the Move is still up after a minute, the
  # power-off did not happen, and a normal quit is better than a dark screen.
  if [ -f "$DBX_DIR/poweroff-request" ]; then
    rm -f "$DBX_DIR/poweroff-request"
    sync
    if "$HEAL" --poweroff; then
      echo "power off: shutdown requested -- waiting for it"
      _po=0
      while [ "$_po" -lt 60 ]; do sleep 1; _po=$((_po + 1)); done
      echo "WARNING: power off: still running after 60 s -- quitting normally instead"
    else
      echo "WARNING: power off: heal --poweroff failed -- quitting normally instead"
    fi
  fi
  # WHO BRINGS MOVE BACK depends on which caller we have, and getting this wrong
  # is what produced the OLED freak-out after every exit.
  #
  # THE PROBLEM. Stock v1.0.0 launch-standalone.sh restarts Move
  # UNCONDITIONALLY when we return -- the pidof guard it used to have is gone.
  # If we ALSO resume move-launcher, two Moves come up. One has to go, and
  # removing one is not free: it starts alone and is already deep in boot by the
  # time the second appears, so it ignores SIGTERM and has to be forced -- and a
  # hard kill reads as a CRASH, which is exactly the "Move crashed" dialog and
  # the rapid OLED alternation Josh saw. There is no timing fix: the duplicate
  # cannot be identified as a duplicate until the second one exists.
  #
  # So DO NOT CREATE THE SECOND ONE. When the caller is going to restart Move,
  # let its Move be the one and leave the unit stopped. /opt/move/Move is the
  # Schwung entrypoint wrapper, so that Move comes back WITH Schwung -- it is a
  # full stock session, not a bare Move.
  #
  # ⚠ THE COST, stated plainly: that Move is not under move-launcher.service, so
  # systemd will not restart it if it dies. This is the same position the stock
  # standalone flow leaves the device in on v1.0.0, it lasts until the next
  # davebox launch (which pauses and re-pauses the unit anyway) or the next
  # reboot, and it is strictly better than a crash dialog on every exit.
  #
  # On a caller that DOES guard its restart (stock through 2026-08-16, and
  # upstream if the guard returns) nothing here changes: we resume the unit and
  # hold until Move is up, so the callers own guard sees it and skips -- which
  # is what that wait was always for.
  # ENTRY: at BOOT none of the branch below applies — there is no
  # launch-standalone.sh caller to race, and no paused unit to put back. We are
  # move-launcher.service, so EXITING is the restore path: systemd re-runs the
  # unit, the selector runs again, and it boots the DEFAULT target. The default
  # is stock and this install never changes it, so quitting dAVEBOx lands in
  # normal Schwung exactly as it does through the Tools door.
  # ⚠ If dAVEBOx is ever MADE the default, that changes: quitting would boot
  # dAVEBOx again, and the only way out is the ~2 s Back window the selector offers.
  # That is the real cost of defaulting, and it is a separate decision.
  # A Tools-door session is ending: date the quit, so that if the selector now
  # starts dAVEBOx (it is the default) the boot door hands on to stock instead.
  # See QUIT ALWAYS LANDS IN STOCK at the top of this file.
  at_boot || date +%s > "$DBX_DIR/quit-to-stock" 2>/dev/null || true
  if at_boot; then
    # ENTRY: the body just ends. The OUTER script — the pid MoveLauncher is
    # watching — hands itself back to the selector; see the exec at the very
    # bottom of this file, and read that comment before changing anything here.
    #
    # ⚠ Do NOT clear the `healthy` marker. It records that this target STARTED,
    # which it did — a whole session ago. Removing it on a normal quit would
    # re-arm the watchdog against a target that works.
    echo "boot entry: session over; the outer script hands the pid back to the selector"
    exit 0
  elif command grep -q "already running" /data/UserData/schwung/launch-standalone.sh 2>/dev/null; then
    echo "caller guards its Move restart -- resuming the watchdog and holding until Move is up"
    unit --resume-launcher
    _wait=0
    while [ "$_wait" -lt 75 ]; do
      if pidof MoveOriginal >/dev/null 2>&1; then
        echo "stock Move is back after $((_wait * 200)) ms -- caller will skip its restart"
        break
      fi
      sleep 0.2
      _wait=$((_wait + 1))
    done
    if [ "$_wait" -ge 75 ]; then
      echo "WARNING: stock Move did not return within 15s -- the caller starts one, and it may squat com.ableton.move"
    fi
  else
    echo "caller restarts Move unconditionally -- leaving the watchdog paused so only ITS Move comes back"
  fi

  # ⚠⚠ NOTHING REAPS A DUPLICATE HERE ANY MORE, and that is the whole point of
  # the branch above. A reaper ran here until 2026-08-31 — a leftover of the
  # approach that 5b9334d7 REPLACED, still carrying its own superseded argument
  # ("we cannot edit the stock tree, so reap the duplicate instead") two lines
  # below the code that made it unnecessary.
  #
  # Why reaping cannot work, so it is not reinvented: the duplicate starts
  # ALONE and is deep in boot before the second Move appears, so it cannot be
  # identified early — there is no timing fix. And killing it is worse than
  # useless: a hard kill on a Move is INDISTINGUISHABLE FROM A CRASH, so
  # Ableton files a report and the next boot tells the user Move crashed
  # (see the sigkill-on-move-reads-as-a-crash note).
  #
  # Left running, it also had a second failure nobody had seen: a healthy Move
  # forks a HELPER of itself — 2 threads against the application 21, the parent
  # fds inherited, both inside the move-launcher cgroup. The reaper counted that
  # helper as a duplicate and killed whichever of the pair pidof did not list
  # first, sometimes the application. The supervisor restarted it, the reaper
  # saw two again, and it looped: five kills in thirteen seconds, escalating to
  # SIGKILL each time. Reported from the device as "move native crashes shortly
  # after reloading from davebox exit".
  #
  # The answer is the one above: DO NOT CREATE THE SECOND MOVE.
  # ⚠ NO APOSTROPHES IN THIS BLOCK — see the warning at the top of the body.
' dbx-launch "$_dbx_entry"
_body_rc=$?

# ══ ENTRY: BOOT — HAND THE PID BACK TO THE SELECTOR, NEVER JUST EXIT ═════════
#
# ⚠⚠ THIS IS WHY "Move crashed, press wheel to continue" APPEARED ON QUIT, and
# it took three wrong fixes to find, so the reasoning is written down in full.
#
# MoveLauncher is not an exec-and-forget wrapper: it is a SUPERVISOR. On the
# device it forks MoveSentryRunProcessor and MoveOriginal as its own children
# and watches them, and the literal string "Move crashed" lives inside the
# MoveLauncher binary (`strings /opt/move/MoveLauncher`). At boot it forks
# /opt/move/Move — the selector — which execs our entry script, which execs
# THIS script. So the pid MoveLauncher is supervising is OURS: from where it
# sits, this process IS its Move.
#
# Exiting therefore looks to MoveLauncher exactly like Move dying, whatever the
# status. Both plausible exits were wrong for the same reason:
#   * exit non-zero → systemd restarts the unit AND the dialog appears;
#   * exit zero + a detached `systemctl start` → the dialog still appears,
#     because the dialog was never about systemd at all.
# The Tools door never shows it because there MoveLauncher is not our parent —
# which is exactly the comparison that located this.
#
# So we do not exit: we EXEC THE SELECTOR IN OUR OWN PID. MoveLauncher's child
# never dies, it simply becomes the boot selector again, which shows its Back
# window and boots the default target. No unit restart, no crash dialog, and
# the "a reboot always returns to stock" promise is kept by the default being
# `schwung`.
#
# ⚠ It must be HERE, in the outer script, not inside the setsid body above —
# that body is a different pid and exec-ing there would leave this one to exit.
# ⚠ If the user has made dAVEBOx the default, this re-enters dAVEBOx, and the
# way out is the selector's Back window. That is the documented cost of
# defaulting, not a bug in this path.
if [ "$_dbx_entry" = boot ]; then
    # Capture whatever the next stage says. Until now this process wrote to
    # MoveLauncher's stdout, which is not journalled on this device, so the
    # first attempt at this exec failed with NO output anywhere: MoveLauncher
    # ended up alive with only its sentry and no Move, showing "Move
    # terminated", and nothing recorded why.
    exec >>/data/UserData/daveboxSA/launch.log 2>&1
    echo "$(date +%H:%M:%S) boot exit: handing the pid on"

    # ⭑ GO STRAIGHT TO STOCK SCHWUNG, not back through the picker. Simpler —
    # the selector re-runs heal, rewrites its registry and opens a Back window
    # we do not need here — and better behaviour: the user asked to LEAVE
    # dAVEBOx, so a picker that can drop them straight back into it (when
    # dAVEBOx is the default) is the wrong answer to that gesture.
    if [ -x /data/UserData/schwung/schwung-entry.sh ]; then
        echo "boot exit: exec schwung-entry.sh"
        exec /data/UserData/schwung/schwung-entry.sh
    fi
    # Fallbacks, in order of preference. Reaching either means the line above
    # was missing, not that it failed — exec does not return on success.
    echo "WARNING: schwung-entry.sh missing or not executable; falling back to the selector"
    [ -x /opt/move/Move ] && exec /opt/move/Move
    echo "WARNING: /opt/move/Move missing too; falling back to bare MoveOriginal"
    exec /opt/move/MoveOriginal
fi
exit "$_body_rc"
