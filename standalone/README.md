# The dAVEBOx SA launcher and installer

Lets davebox ship host changes **without waiting on upstream Schwung**, and
**without making users choose** between official Schwung and a davebox build.
dAVEBOx SA is installed from, launched from and dependent on stock Schwung: it
plays the modules the user installed there, and quitting returns to it.

## The idea

A **small launcher module**, `dAVEBOx SA`, ships one executable and a `ui.js`.
Selecting it from stock Schwung's Tools menu first asks *"Move will restart to
load dAVEBOx. Proceed?"* (an interactive tool; it declares no `standalone`, whose
precedence over `tool_config` differs between stock versions). On Yes it runs the
host's existing `launch-standalone.sh` on the executable, exactly as stock runs a
`"standalone": true` module: that kills the whole stack, frees the SPI device,
and runs our binary.

⚠ **The launcher is a separate module, not a flag on davebox itself**, and it has
to be. The shadow UI dispatches a tool by the FIRST matching branch, and davebox
declares `tool_config.skip_file_browser` + `.interactive` (+ `.overtake`) — all
tested *before* `standalone` (`shadow_ui.js`, `launchToolConfirmed`). Setting
`standalone` on davebox would be silently ignored; it would keep launching as an
interactive/overtake tool. That is also the right shape: davebox should run
*inside* the davebox host as an ordinary tool, and the launcher's only job is to
swap the host underneath.

⚠ `standalone` is read **top-level** in module.json (`shadow_ui_tools.mjs`), even
though `module_manager.c` reads it as a *capability*. The live host is the shadow
UI, so top-level is what counts.

Our "binary" is [`scripts/launch.sh`](scripts/launch.sh), which brings Move back
up under the **davebox Schwung build** instead of the stock one. `/opt/move/Move`
is not the Move binary — it is the shim entrypoint, and its last line is
`exec env LD_PRELOAD=schwung-shim.so /opt/move/MoveOriginal`. Launching a
different Schwung is therefore just running `MoveOriginal` with a different
preload.

Both properties fall out of this:

- **No wait on upstream for host changes.** While our build runs, stock
  Schwung's processes are not running, so nothing we need has to be merged by
  anyone first. Stock's install is still what we were launched from and whose
  modules we load.
- **No user choice.** The official install is never modified. It stays on disk,
  keeps updating normally, and a reboot always returns to it — so a broken
  davebox build cannot brick the device.

The launcher mechanism is already upstream. There is nothing to get merged.

## Layout

| path | what |
|---|---|
| `config.sh` | **the one place** the install dir, SHM prefix and shim soname are declared |
| `src/davebox-heal.c` | setuid-root helper; mirrors our shim into `/usr/lib` |
| `scripts/install-privileged.sh` | the one-time root step (deployed as `$DBX_DIR/bless.sh`) |
| `scripts/launch.sh` | tears down the stock stack, brings up our host |
| `module/module.json` | the `dAVEBOx SA` launcher manifest |
| `scripts/install-module.sh` | installs the launcher into stock's tools dir (no root) |
| `scripts/build-host.sh` | builds this host with `config.sh`'s dir + SHM namespace |
| `scripts/build-heal.sh` | cross-compiles `davebox-heal.c` (installed as `heal`) with `-DDBX_DIR`/`-DHEAL_DIR` from `config.sh` |
| `scripts/install-host.sh` | **build + deploy the host in one command** (the dev loop) |
| `scripts/check-config.sh` | fails if a literal copy drifted from `config.sh` |
| `scripts/select-list.sh` | set-select actuator: writes `select_list.json` (pad index → set name) |
| `scripts/select-hook.sh` | set-select actuator: post-selection wiring check/rewrite (deferred apply) |

This directory lives **in the host repo** — the launcher's only job is to start
this host, so shipping them together makes host + launcher + heal + installer one
deliverable with one version. It installs to `/data/UserData/daveboxSA/`.

⚠ Three files must carry a literal copy of the install dir rather than sourcing
`config.sh`: `launch.sh` (installed as one self-contained file), `install-privileged.sh`
(deployed to the root of the install tree, so a relative source escapes the payload)
and `davebox-heal.c` (setuid-root — the value must stay compile-time). `check-config.sh`
pins all three, and `tests/host/test_standalone_config_contract.sh` runs it in CI.

⚠ The davebox module hardcodes this path too, in `ui/ui_tick.mjs`, and lives in a
**different repo**. It cannot source `config.sh` either: the same `ui.js` runs under
stock Schwung, where this directory does not exist, so the marker path has to be a
well-known constant. Changing `DBX_DIR` means changing it there as well.

## Why root is needed exactly once

`MoveOriginal` carries file capabilities (`cap_ipc_lock`, `cap_sys_nice`,
`cap_sys_resource`), so it runs in **secure-execution mode**. There, glibc
honours an `LD_PRELOAD` entry only if it is a **bare soname**, resolved from a
**standard directory**, and the library carries the **setuid bit**. Any path
containing a `/` is dropped **silently** — no error, no log; Move simply comes
up without the shim.

`/usr/lib` is not writable by `ableton`, which is what module installs,
schwung-manager and the launcher all run as. Hence one privileged step.

Fully web-driven installation is not reachable: `ableton` is in the `sudo` group
but `%sudo` requires a password, and there is no root-capable service to
delegate to.

### What that step actually grants

Nothing the device owner did not already have — they have `ableton` SSH and can
write `/data` freely.

`davebox-heal` accepts only a **closed set of flags** that select hardcoded
actions — no caller-supplied string ever reaches a path or a command, and both
its source and destination are compile-time constants — so it can only ever do
exactly what is written in it. The library it installs is setuid
**ableton**, not root, and is loaded into a process already running as ableton —
so it confers **no privilege at all**. The setuid bit exists purely to satisfy
glibc's check; a setuid bit on a shared library grants nothing on its own,
because a `.so` is not executed as a program.

After that one step, every davebox host update is unprivileged: the payload
lands in the ableton-owned tree through the normal module channel, and the
launcher calls `davebox-heal` to mirror it.

## Sharing the user's modules

`daveboxSA/modules` is a **symlink to the stock modules directory**, so every
module the user has installed is available under the davebox host, with no
duplication (~354 MB saved) and no version skew.

That works because the davebox host build resolves the canonical shared-import
prefix to its own `shared/`. Modules import shared utilities by absolute path
(`/data/UserData/schwung/shared/...`), which is part of the module contract, so
without this a second install would silently load the *other* install's library
code. See the `SCHWUNG_INSTALL_DIR` module-loader change on the `davebox-host`
branch — it is a no-op for ordinary builds.

## Workspace separation: state is PRIVATE, content is shared

**This install is an entirely separate workspace from stock Schwung** (Josh,
2026-08-06). Host state — per-set state, the no-set slot workspace, the
active-set pointer, the config files — never crosses installs. What IS shared
is installed/authored content: `modules` (code), `presets` and `patches`
(user libraries). `config.sh` declares both lists (`DBX_PRIVATE_STATE`,
`DBX_SHARED_LINKS`) and `install-host.sh` enforces the shapes on every deploy.

The mechanism that makes separation actually work: the JS half of the host
used to hardcode state paths under `/data/UserData/schwung`, while the C half
composes `SCHWUNG_INSTALL_DIR "/..."` — so in this build the two halves of the
*same host* read different files and nothing errored ("slot settings don't
stick", diagnosed on hardware 2026-08-06). Now `js_host_common.c` registers
the build's install dir as the JS global `HOST_INSTALL_DIR`, and
`shadow_ui.js` composes every state path from it (`HOST_STATE_ROOT`). For the
stock build that resolves to the historic literal — behaviour unchanged,
upstream no-op.

Pinned by `tests/host/test_workspace_separation.sh` — it also tripwires any
new hardcoded stock-tree literal for a private state family in `shadow_ui.js`.

## Install

**Users:** install the *dAVEBOx* tool from the catalog, then **Tools → dAVEBOx**.
The first launch installs everything else (2026-09-05, the zero-SSH install):

1. `launch.sh` finds the helper unblessed or the install dir missing and runs the
   payload's `scripts/bootstrap.sh` — BEFORE anything touches the stock stack.
2. `bootstrap.sh` stages `bin/heal.new` in the module dir and asks **stock's**
   `schwung-heal` to bless it (charlesvestal/schwung#419: `modules/tools/<id>/bin/heal.new`
   → `bin/heal` root 04755). No bless → it stops there and names the manual step.
3. `scripts/layout-install.sh` lays `payload/` into `$DBX_DIR` (merge-not-replace,
   workspace separation, the modules/ mirror — the same script `install-host.sh` runs).
4. `sa-build.json` is stamped. (Builds up to 0.0.4 also installed a boot-recovery
   systemd unit; the helper now removes it on the first launch — a reboot clears the
   bind mounts by itself, and every launch runs `set-swap.sh recover` first.)

The helper lives at `modules/tools/davebox-sa/bin/heal` — ableton owns that dir,
so a stock or catalog reinstall of the module can un-setuid it; the launcher treats
"not setuid" as a re-bless condition on every launch, not a first-run one.

**A stock Schwung older than #419** cannot bless a tool helper. The manual route is
`layout-install.sh` (as ableton or root) followed by `bless.sh` as root — see the
root README. `install-privileged.sh` is what lands as `bless.sh`.

**Developers:** `install-sa.sh` (build + deploy over SSH to an existing install);
`build-sa-release.sh` assembles the catalog tarball (`davebox-sa-module.tar.gz`) the
release workflow attaches; `release.json` at the repo root points the manager at it.

## The watchdog

`move-launcher.service` is systemd-supervised with `Restart=on-failure`, so killing
`MoveLauncher` makes systemd revive the **whole stock stack** a few seconds later — which
would then run alongside the davebox host, both driving `/dev/ablspi0.0`.

So the launcher stands the watchdog down first, and puts it back when the davebox host
exits. Resuming the unit *is* the restore path: systemd brings stock Move back.

The launcher runs as `ableton` and cannot stop a systemd unit, so `davebox-heal` does it via
`--pause-launcher` / `--resume-launcher`. Those flags select a hardcoded verb — no
caller-supplied string reaches `execl` — and both the unit name and the `systemctl` path are
compile-time constants, so the helper cannot be aimed at any other service.

⚠ Stock's `launch-standalone.sh` before Schwung 1.10 has this same hole on this image: it kills
`MoveLauncher` but nothing stops systemd from restarting it. 1.10's pauses the unit first.

## Saving stock Schwung's state before we take over

Killing `shadow_ui` loses host state. Its main loop saves only when it sees
`shadow_control->should_exit`, at which point it runs `shadow_save_state_now()`
(`autosaveAllSlots` + `saveMasterFxChainConfig` + `saveChainConfigToDir`). There
is no safety net: `shadow_ui` registers only `atexit(remove_pid)`, and neither
it nor the shim handles `SIGTERM`.

So the launcher runs `scripts/quiesce-stock.sh` first. **As of 2026-09-15 it does
NOT set `should_exit` by default.** It used to, unconditionally, as the very
first step — but `should_exit` is what triggers the remaining launch-audio
burst: stock's shim respawns a fresh `shadow_ui` within ≤743 ms of the exit (no
`should_exit` guard on its watchdog), the fresh UI reloads every chain slot
un-faded, and reloading osirus boots its emulator child whose first 4096
frames bypass gain and resampling at +3 dB — captured as a −4 dBFS 1.5 s burst
on every launch with an osirus patch feeding the reverb, silent without one. A
stock-only control (osirus loaded, no `should_exit` sent, thread-directed
`SIGTERM` straight to Move's signal thread) was silent, isolating the burst to
`should_exit` rather than the exit itself.

The default sequence is now: mute the mix (byte 49 of the control SHM) → paint
the dAVEBOx splash into stock's display → ask Move's own Live Set to save over
D-Bus → take Move down (gracefully if possible, frozen-and-swept otherwise).
`shadow_ui` is never asked to exit and is still fully alive at handoff — stock's
own autosave (coarse, ~10 s; the `synth:state` polling shows it lands roughly
every 5 s in practice) is what's left protecting in-progress chain edits, so
the accepted exposure is at most the last ~5 s of chain state (or, launched
from inside an overtake tool, whatever that tool touched since it opened —
autosave is gated on `!isOvertakeActive`). Move's own Live Set is unaffected
either way; the D-Bus save covers that regardless of the knob below.

The old `should_exit`-and-wait step is still available for A/B, behind its own
knob: `DBX_QUIESCE_ASK_UI_EXIT=1`, or
`touch /data/UserData/daveboxSA/quiesce-ask-ui-exit`. Default OFF. When it runs,
it behaves as before — sets `should_exit`, waits up to 5 s for `shadow_ui` to
save and exit — before the rest of the sequence below.

Once the (optional) wait is done and Move's own song save has run, the script
asks stock Move to **shut down gracefully** — a *thread*-directed `SIGTERM`
(tgkill) to the one thread parked in `rt_sigtimedwait` (the only one with
`SigBlk == 0`), picked by `scripts/pick-signal-thread.py`, child pid first,
waiting up to 3 s. An orderly shutdown quiesces the audio hardware; a
`SIGSTOP`ped then `SIGKILL`ed Move leaves it driverless and it can burst
(−3 dBFS for ~1.5 s, captured 2026-09-15). If Move goes, the freeze is
skipped; if it does not — or if no zero-mask thread is found — the old
freeze-and-sweep path runs unchanged. Turn it off with `DBX_QUIESCE_GRACEFUL=0`
or `touch /data/UserData/daveboxSA/quiesce-graceful-off`. Its `shadow_ui_live`
guard (refusing a graceful exit while `shadow_ui` is mid-save) now applies only
when `should_exit` was actually sent — with the default knob off, `shadow_ui`
is always still live at this point and was never asked to save, so there is no
in-flight save for a graceful exit to interrupt.

⚠ The host config for the current Move set lives in
`schwung/set_state/<set-uuid>/`, **not** `schwung/slot_state/`. The latter is the
default/legacy directory and stays untouched — checking it will tell you the save
did not happen when it did.

## The set-select actuator (project switching)

A standalone session boots **straight into its tool**. Project selection is
the module's own pad picker — the gate is not a user surface and never was a
good one: as Move's native picker it kept leaking seams (gesture injection,
invisible jog scroll, mode fighting). What survives is the useful half: an
invisible actuator that switches the loaded set without a restart.

`shadow_select_arm(pad)` starts a run. `pad` (0-31) is **required** — there is
no interactive flavour, so arming without one would walk Move into the
overview and wait forever for a selection nobody can make; it is refused with
a log instead. Intended call order for a tool: arm, then park itself
(`suspend_keeps_js`).

Split of responsibilities (all generic host code; this directory provides the
launcher-side files):

- **shim** (`src/schwung_shim.c`, "set-select gate"): drives Move. Once
  overtake drops it injects Move's own **Shift+Step1** gesture through the
  MPSC ring to open the **Set Overview**, waits for the D-Bus confirmation
  (1.5 s timeout), claims the OLED, then **replays the pre-queued pad** as an
  injected tap so Move loads that set for real. When the load settles, the
  launch trigger fires and `shadow_set_tracking_force_index` starts the
  SET_CHANGED reload immediately rather than waiting for Move to write
  `Settings.json` (which trailed by up to ~5 s). Back is then tapped so Move
  leaves the overview before the tool resumes over it.
  Throughout, the surface is fully locked: **every** physical control is a
  no-op (only the volume knob passes; Shift is tracked but blocked so
  **Shift+Back can leave the session to stock**), and **every** Move LED
  write is stripped — an earlier version passed the picker's own lights
  through, which let the native overview pads glow behind "Loading".
- **shadow UI** (`src/shadow/shadow_ui.js`): draws NOTHING for an armed
  (headless) run — the tool drew its own loading screen as the last frame
  before arming, and that frame stays up, so a switch reads as ONE screen
  (dAVEBOx: LOADING / name / stage). A boot selection still draws the host's
  "Loading <project>". On the
  shim's trigger it ends the phase, stages `boot_tool.json` (so every LATER
  relaunch direct-boots), runs `scripts/select-hook.sh <index>`, waits for
  the SET_CHANGED reload, and resumes the tool.
- **select-hook.sh**: guarantees the chosen set has the template wiring
  (tracks 1-4 on channels 1-4, MIDI out off). ⚠ Its argument is the SLOT the
  actuator pressed (0/1), resolved to a project through that slot's link —
  never a picker pad; and it never creates a project (a slot with no song opens
  unchecked). A set lacking the wiring gets a **deferred** rewrite (`relaunch_patch.sh`,
  applied by `launch.sh` only after Move exits — a live Move's SIGTERM save
  would clobber the write) and restarts Move through the supervisor loop,
  which then direct-boots the tool with the fixed set.

Only a set needing that rewrite takes a relaunch; every other switch is
suspend → actuate → resume, and the tool's resume-edge set-UUID check is the
project switch.

**Nothing native shows during entry.** The shim claims the OLED in
`init_shadow_shm`, which runs on the first SPI mailbox detection — before Move
can push a display frame — so the panel shows only the shadow buffer from the
first frame onward, and the splash-end handoff is explicitly guarded against
dropping back to Move while a boot tool is pending.

The LEDs needed the same treatment and did not have it. Move boots *underneath*
the session: it loads its set and paints pads and buttons at full brightness,
and for the whole ~3.4 s boot splash that native surface was lit under the
launcher's artwork. `boot_tool_led_blank` (armed beside `open_tool_cmd` when
`boot_tool.json` is present) strips every Move LED write until the boot tool
takes overtake — the same stripping the select actuator uses, in the same
function. It releases two ways, and needs both: on `overtake_mode` (the tool
took the surface — which also *clears* the latch, so it cannot come back when
that tool later drops to the menu), and on a 20 s deadline, because a boot tool
that never arrives never raises overtake and would otherwise leave the device
dark and dead-looking with no way back. Pinned by `tests/host/test_boot_led_blank.sh`.

**Session branding.** The build ships `splash.hex` (128×64 1-bpp artwork,
2048 hex chars) + `splash_caption.txt` ("Schwung base: <version>", generated
from `src/host/version.txt` at build time) into the install root; the host's
boot splash draws them instead of the Schwung animation — but ONLY alongside
a standalone session-boot signal (`boot_tool.json`), so the
same payload on a stock install can never rebrand stock Schwung. The
tool-load screen likewise says "Loading <project>" when the actuator knows
which project is opening, and the hosted module skips its own boot splash
under this host — one product, one splash.

Session-scoped files (all under `$DBX_DIR`, cleared on session exit):
`select_list.json`, `select_hook_result.json`, `boot_tool.json`,
`relaunch_patch.sh`, `fresh_session`.

## Two doors: the Tools menu and the BOOT SELECTOR

Since 2026-09-12 dAVEBOx is also a registered **boot target** of stock Schwung's
boot selector (schwung ≥ 1.3.0), so the device can start in dAVEBOx without going
through Tools. **Both doors are required** (Josh: *"we need to also be able launch
it from within schwung tools without issues"*), and they run **one launcher body**:

```
Tools menu   → stock's launch-standalone.sh → modules/tools/davebox-sa/standalone
boot picker  → <module>/boot-entry.sh       → the SAME file, with --boot
```

`boot-target/{boot.json,entry.sh}` are installed by `scripts/install-boot-target.sh`
(called from `install-host.sh`; skips cleanly on stock < 1.3.0). `entry.sh` is a
thin `exec` — it deliberately contains no launch logic, so the doors cannot drift.
`tests/host/test_boot_target_second_door.sh` fails the build if it grows any.

**The door is a positional ARGUMENT (`--boot`), never an environment variable.**
It was `export DBX_ENTRY=boot` for one hour and that leaked: the boot path ends in
an `exec`, exports survive `exec`, so it rode into the next stock session and the
following *Tools* launch took every boot branch — Move native on the OLED, dAVEBOx
on everything else. An argument cannot be inherited.

### What differs at boot, and why (grep `# ENTRY:` in `launch.sh`)

At boot **this process IS `move-launcher.service`**: MoveLauncher forked the
selector, which exec'd our entry, which exec'd the launcher.

- **Nothing to quiesce or sweep** — no stock stack has started.
- **⚠⚠ Never sweep `MoveLauncher` or `Move`.** They are our own supervisor and our
  own ancestor image. Killing MoveLauncher reads to systemd as the service
  failing; `RestartSec=2s` starts a fresh one and `KillMode=process` leaves our
  tree alive — two stacks on one SPI device, which presents as "communication
  error" then a freeze.
- **Never pause the unit** — that is us. All pause/resume goes through `unit()`,
  which no-ops at boot; that one owner exists so a new call site inherits the rule.
- **⚠⚠ NEVER EXIT — `exec` onward instead.** MoveLauncher is a *supervisor* (it
  forks `MoveSentryRunProcessor` and Move and watches them) and the literal
  "Move crashed" lives in its binary. Ending the session at all reads as Move
  dying, **whatever the exit code** — `exit 1`, and `exit 0` plus a detached
  `systemctl start`, both produced the dialog. Quitting therefore execs stock's
  `schwung-entry.sh` in the same pid, with fallbacks to the selector and then bare
  `MoveOriginal` so the device always gets *something*.
- That stage redirects to `launch.log` first: its stdout is MoveLauncher's, which
  this device does **not** journal, so an earlier failure there left no trace at
  all.

### Quit lands in stock from either door

A boot-door quit execs stock directly (above). A Tools-door quit resumes
`move-launcher`, whose selector boots the **default** target — stock, unless the
user picked dAVEBOx in the boot picker, which makes it the default (the picker
has no boot-once). Then the quit came straight back up in dAVEBOx through the
boot door: one gesture, two outcomes, depending on how the session had started.

So a Tools-door session dates a marker (`daveboxSA/quit-to-stock`) as it ends —
on a quit and on a refused launch — and a boot-door start that finds one less
than 30 s old hands its pid to stock's `schwung-entry.sh` instead of starting a
session. The marker is consumed either way; an old one is only ever stale, so a
power-on still boots whatever the default says. **The default is never
written.** `tests/host/test_quit_lands_in_stock.sh` lifts the decision out of
`launch.sh` and runs it.

⚠ The one cost: choosing dAVEBOx in the picker by hand within 30 s of quitting a
Tools session lands in stock once. Choosing it again works.

### The rule that keeps this safe

**Registering never takes the boot.** The installer never writes
`boot-targets/default`, so *a reboot always returns to stock* — the promise that
stops a broken davebox build bricking the device. ⚠ Clicking a row **in the
picker** does set the default; that is the selector's behaviour, and after any
test the default should be put back unless the change was intended. Also never
create `boot-targets/schwung/` (selector-owned, rewritten every boot) and never
use the reserved ids `schwung` / `stock`.

## Gotchas

- **Never reference the shim by path.** Bare soname only — see above. A path
  fails silently and looks like "the host launched but Schwung is missing".
- **`chown` before `chmod`.** Linux clears the setuid bit on chown, so the
  reverse order yields a non-setuid library and the same silent failure.
- **`launch-standalone.sh` does not clear `/dev/shm/schwung-*`.** Stale rings
  hang slots on reattach; `launch.sh` clears both namespaces.
- **Testing the preload with a capability-free binary is a false positive.**
  `/bin/true` is not AT_SECURE, so an absolute-path preload succeeds there and
  proves nothing.
- **⚠⚠ Never `chown -R` the install tree.** It strips the setuid bit *and* root
  ownership from the helper (`modules/tools/davebox-sa/bin/heal`), which then cannot pause the watchdog, and
  the launcher correctly refuses to start. Deploy `bin/` separately, or re-run
  `install-privileged.sh` afterwards — it is idempotent and cheap. This is the
  same chown-clears-setuid trap the helper documents internally, applied to the
  helper itself.
- **A refusal to launch is usually this.** `launch.log` says "could not pause
  move-launcher — refusing to launch"; check `ls -la /data/UserData/schwung/modules/tools/davebox-sa/bin/heal` expecting
  `-rwsr-xr-x root root`.
