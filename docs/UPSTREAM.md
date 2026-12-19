# Upstream

How this fork stays aware of `charlesvestal/schwung` now that it no longer rebases onto it.

## 🔴 Before you port ANYTHING: name the dAVEBOx screen

**The point of watching upstream is to take what is useful TO DAVEBOX and make it work FOR
DAVEBOX** (Josh, 2026-09-09). dAVEBOx is the product; the host exists to serve it.

**Answer this in one line before writing code:**

> Which dAVEBOx screen shows this, and what does the user press to get there?

If the answer names a HOST screen — the chain editor, `enterComponentSelect`, Global Settings,
the host help viewer — **stop**. Find dAVEBOx's own equivalent first. A host-side change is
right only when it is PLUMBING that dAVEBOx calls into; never when it is the surface itself.

dAVEBOx's own hooks, for the common cases:

| upstream puts it in | dAVEBOx's actual surface |
|---|---|
| `enterComponentSelect` / the swap picker | `openBrowse` + `buildBrowseList` + `applyModulePick` (`davebox/ui/ui_sound.mjs`) |
| the host knob grid's trailing pages | dAVEBOx draws its own editor — `ui_sound.mjs` |
| Global Settings rows | `davebox/ui/ui_menu.mjs` |
| the host help viewer | ⚠ dAVEBOx has NO help screen — building one is its own decision |
| text entry / dialogs | `davebox/ui/ui_dialogs.mjs` (shared keyboard, already used) |

⚠⚠ **Every test can pass on the wrong surface.** Tests ask whether the code is WIRED, not
whether the screen is REACHED. #378 was ported into the host chain editor across four commits —
tested, mutation-checked, deployed, and invisible, because a dAVEBOx session never opens that
editor. `default_fx` cost months the same way: `ui_sound.mjs` records that it "never logged a
single line, because nothing reached the hook — the host seeds them from its OWN component
picker, which this UI never uses."

`upstream` is **fetch-only**. This fork does not replay its history onto upstream's; it reviews
upstream's new commits, takes what is worth taking, and records the decision here. That is the
whole discipline — a **watermark** plus a short table, replacing the 11-patch series and its
368-line README that used to be the mechanism.

## Watermark

| | |
|---|---|
| **Last upstream commit reviewed** | `527176883` — *Catalog: add MooniVibe (#751)*, 2026-12-14 (upstream at `v1.10.0`, `753ee1ab6`, plus catalog commits) |
| **Reviewed on** | 2026-12-17 (`e4b9c447a`..`527176883`, 122 commits; ported the same day). ⚠ Upstream rewrote its history again: the previous watermark `b7f13bb3` is `e4b9c447a` there now. |
| **Merge base** | `a46f32b2` — *Merge pull request #179: bump host to 0.11.6*, 2026-07-19 |

To advance it:

```sh
git fetch upstream
git log --oneline HEAD..upstream/main                       # what is new
git diff --stat HEAD...upstream/main -- src/ schwung-manager/   # what of it is CODE
```

Then take what applies (cherry-pick or hand-apply), add rows below, and move the watermark.
Docs/catalog-only commits need no action beyond the watermark move — say so in the table rather
than leaving them unlisted, so "not applied" is never ambiguous with "not looked at".

### ⚠⚠ SURVEY THE COMMIT LIST, NOT A RELEASE RANGE (learned 2026-09-10)

**Every commit between the watermark and `upstream/main` gets a row. No exceptions, no
sampling.** Two features were lost to the alternative, in two different ways:

- **`#378` Module lists** landed 2026-08-31, just BEFORE the window the 1.3.0 survey started
  from, and just AFTER the window before it closed. Two adjacent surveys, one seam, nothing in
  between. Found only because Josh asked whether module lists were portable.
- **`#423` Boot selector** landed 2026-09-06, INSIDE the reviewed 1.2.0 → 1.3.1 window, and was
  never listed at all. That window holds 52 commits; the table below carried 19. The other 33
  were neither taken nor skipped — they were unwritten, which is the exact state this document
  exists to make impossible.

The check that would have caught both, run before writing any rows:

```sh
# every commit in the window, and whether this file already mentions it
for h in $(git log --format=%h <watermark>..upstream/main); do
  grep -q "$h" docs/UPSTREAM.md || echo "UNLISTED $h $(git log -1 --format=%s $h)"
done
```

⚠ A row may say **Unverified — needs the diff read**. That is a legitimate state and an honest
one: it says the commit was seen and the decision is owed. What is not allowed is silence.

⚠⚠ **A marker grep is not a presence check** ([[a-single-token-probe-is-not-evidence]]). This
fork splits the shadow UI differently from upstream — there is no `shadow_ui_global_grid.mjs`
here, and the settings live in `shadow_ui_settings.mjs` — so "upstream's file is absent" says
nothing about the capability. Rows below that rest on a filename alone are marked as such.

### Reviewed 2026-12-17 — `e4b9c447a` → `527176883` (122 commits, 5 of them merges)

Every commit in the window has a row (checked by script: 122 hashes, 122 listed). Same admission
rule as the window below: a port is in only if a dAVEBOx SA session executes the changed code, or a
module dAVEBOx hosts would hit the gap in dAVEBOx's own editor. Ports are covered by tests and
mutation-checked; device status is in each row.

⚠ Upstream rewrote its history again: the previous watermark `b7f13bb3` is `e4b9c447a` there now
(tree-equal, verified). Hashes in this window are the new ones.

#### Module compatibility at 1.10 (pass of 2026-12-18)

The rule for this pass: anything upstream changed on the host side that a module can declare, call,
import or rely on is ported, **unless it conflicts with dAVEBOx's own design** — dAVEBOx is an
integrated environment, not a Schwung that runs a sequencer. A declaration dAVEBOx does not honour
degrades: the module loads and runs, and does not get that one thing. What a module written for
Schwung 1.10 gets here:

- **ABI: unchanged.** Plugin, audio FX and MIDI FX headers as at 1.7.3. `MOVE_MIDI_SOURCE_DIRECT`
  moved from 5 to 64 (`5dce46265`): upstream's header gives 5 to `MOVE_MIDI_SOURCE_TOUCH`, and this
  host must not mean something else by it.
- **`module.json`:** rack templates and their instance keys, a repeated hierarchy key keeping its
  first declaration (`c6c521afd`, `594dfb56d`) — what dAVEBOx's LFO targets, macros and automation
  read; `display:"big"`, `peek:false`, `commit:"release"`, `turn:"absolute"`, synced LFO rate in
  dAVEBOx's module editor (`63297ff15`); module services (`5102af7a5`); per-module settings from
  `settings-schema.json`, on `/config`, in the files stock reads (`5199d25e2`).
- **Shared imports** (`/data/UserData/schwung/shared/*`): Schwung's palette in `constants.mjs`
  (`ede2e44f3`); every named export a 1.10 module imports from the UI helpers (`529e63535`),
  `drawAutomatedMark` with `io.isAutomated` answered from dAVEBOx's lanes (`76db0434f`);
  `text_scroll.fitScrollWindow` (`c3f408211`). Pinned by `tests/host/test_shared_ui_module_exports.sh`.
- **JS globals:** `host_get_move_info()` reads what dAVEBOx publishes (`6e3fa10ec`);
  `host_get_device_ip`; `shadow_component_trailing_menus` / `shadow_component_run_action` on a
  module's own screen, answered with dAVEBOx's own My Presets and Module rows (`a81ae7065`).
- **Inputs:** external MIDI, the jog touch and `sourcePath()` on a canvas (`a81ae7065`) — copies;
  the note still plays and records on the track.
- **Web:** `index.html` pages, `viz.extra_keys` (`f1909527a`, `56935cc64`); a panel at every
  position (`8e4b51494`).
- **Not taken — dAVEBOx's design** (each was ported, then reverted the same day):
  - `claims_surface` (#742) and `claims_ccs` on a module's own screen (#633): while a sound is
    edited the steps stay in reach, so a parameter can be locked while it is explored; pads play and
    record on the track; Play and Record are dAVEBOx's transport. A module declaring them gets its
    screen without them.
  - `capabilities.touch_observe` (#530): see that row.
  - Everything that assumes a tool runs inside a session — the tool's external-MIDI handover
    (#672, `ui_module_load.mjs`), `shadow_set_overtake_suppress_master_volume` (#291),
    `shadow_overtake_move_inject_active` (#293). dAVEBOx offers no Tools from inside a session.
    `ctx.openFileInTool` / `host_open_file_in_tool` answer `false` for the same reason; that is the
    answer, not a gap.
  - External MIDI to audio FX / Master FX and the forward-channel remap while a session is
    suspended (`403a1f6d9`, #707, `68e3b3745`): they change what a keyboard does by going around
    dAVEBOx's own MIDI routing.
- **Host-internal, not taken:** `host_cc_claim_set`, `host_cc_learn`, the analytics globals and
  `move_midi_cable_send` are called only by upstream's own shadow UI; no module calls them.
- **Exact tempo while Move plays** (upstream reads it from its live model of Move's set): not
  taken. This fork carries no such model; dAVEBOx declares its exact tempo every block, except under
  Clock Follow, where `get_bpm()` is the steady 16-beat fit.

| Upstream | What | Decision |
|---|---|---|
| `533e1ee2b` #667 | `shadow_config.json`: a `]` or `}` inside a JSON string (a patch name, Master FX state) ended the bracket-counted copy and wrote invalid JSON | **Ported** `592a6fee3` — `json_span.h` and `test_json_span.c` whole, both `shadow_state.c` call sites; plus a `test_slot_state_roundtrip.c` case through `shadow_save_state()`. Not taken: the `shadow_ui.js` `user_preset` hunk (host screen). Reach: the shim saves this file in every session. |
| `042ac5b9c` #676 | External MIDI no longer reads as Move's controls / held steps; p-lock refusals say why | **Ported: the shim half** `f8400bef5` — cable-0 gate in `midi_monitor()`; `test_midi_monitor_cable0_only.sh` trimmed to the fork's three writes (Shift, volume touch, held pads). Reach: a USB-A controller's CC 49 latched `shadow_shift_held`, which dAVEBOx reads. Not taken: `step_plock.h` and the p-lock refusal (upstream's live song model). |
| `6affb9868` #712 | Move→Schwung picks the Move peer matching `gethostname()` | **Ported** `112216990` — `link_move_peer.h` replaces `link_peer_name.h`; three `link_subscriber.cpp` call sites; the fork's own "Schwung" peer skipped; one extra test case (a lone "Move-2" on host "move"). Reach: every Move track in a session. Test Move's hostname is `move`. ⚠ An mDNS rename of the peer while `hostname` stays "move", with another Move named "Move" present, would pick the other one — unverified. |
| `162cecc88`, `8834d10a9` | `get_bpm()` steady while Move plays: a 16-beat sample-time fit replaces the per-beat wall-clock reading | **Ported** `084fc2eec` — the fit in `shadow_transport.c` (EMA kept for phase only), the wall-clock measurement removed from `shadow_sampler.c`; `sampler_get_bpm` keeps this fork's ranking (declared tempo below a running Move clock, above the set tempo). Not taken: `move_model_sync_tempo` (no live model). Reach: tempo-synced FX under Clock Follow bent pitch every beat or two. |
| `26ca9ff1e` #625 | A literal `null` in `knobs[]` is an empty knob, not a gap the next knob closes | **Ported** `5996d04d1` — `page_plan`, `page_controller`, `validate_contract` hunks and docs; `shadow_ui.js` hunks not taken (host screen). The `ui_discover.mjs` `knobEntries` twin left as is: its banks are addressed by key and share no knob index with the grid. Reach: dAVEBOx's module editor. |
| `badaefd4e` #657 | A gating enum re-planned the grid on every write | **Ported** `12e883378` — `plannedGates`; a visibility re-plan reuses the last trailing menus (dAVEBOx's trailing rows read `<comp>:state`). Reach: dAVEBOx's module editor. |
| `48cbaec68`, `1229c98c2` (merge `8dd584c9f` #694) | A knob turn continues from the value the instrument now reports; held steps skipped; compared on the wire | **Ported, with this fork's held-step guard** `04a4c666e` — optional `io.heldStep()` (upstream's name), answered by dAVEBOx's editor with its held step, because a held-step turn writes a LOCK and a scaled lane then plays a scaled value. Behaviour change: during automation playback a turn continues from the played value. |
| `1545a2b02` #668, `e14dc63e1` #670 | A widget extra key declared `"live": true` is read every tick; the one-live-read-per-tick budget pinned | **Ported** `4d9a61ffb` — #670's test kept, plus a block for this fork's bulk prefetch (round trips per tick ≤ 2). Reach: module meters / playheads in dAVEBOx's full-size widgets. |
| `ee48a0b73` #681 | Preset lists open on the preset already loaded | **Ported onto dAVEBOx's surface** `829496ce4` — `cursorForPreset` in `current_preset.mjs`; dAVEBOx's `openUserPresets` matches the loaded record by path. Host hunks not taken (host screens). Same session, upstream's `tickUserPresetStale` idea (outside this window) on dAVEBOx's surface: `7c3f99b2c`, the `*` after a grid edit. |
| `131338f9f` #692 | Third-party licences: every notice the tarball owes | **Ported, hand-applied** `e5e3e8548` — `GPL-2.0.txt` is the licence text; eSpeak NG / Flite / sonic notices copied unconditionally; `build-sa-release.sh` refuses a tarball missing one; Go stdlib and `nhooyr.io/websocket` in `THIRD_PARTY_LICENSES.md`. |
| `a4d13d60b` #756 | Docs: the shared utilities table; the v1 entry-point comment | **Ported** `567f85ac9` — this tree had the same two stale table rows; both header copies; test taken whole. Not taken: upstream's threading-contract comment block. |
| `4d6d730d0` #638, `43ce15801` #666 | Remote UI loads modules from the browser; refuses loads the server did not offer | **#638 not taken — decision owed** (whether the browser should load modules behind dAVEBOx's pickers; #666 must come with it). The hole #666 closes existed here without #638 — any `…:module` write reached `dlopen(value)` — and is closed by this fork's own `b0367e3f6`: the manager refuses module/path keys, the loaders only `dlopen` a real path inside the module trees, the socket checks Origin. |
| `83d5a3db0` #747 | Manager requires Move Manager's sign-in (`open_tool_cmd = 2`) | **Sign-in not taken** — showing the code means dAVEBOx leaving Move's screen each time a browser signs in. **Ported without it:** the Host check against DNS rebinding (upstream's runs only with sign-in off; here it always runs, and takes any single-label `.local` name), the exact-origin rule for POST/PUT/DELETE, and `Referrer-Policy: same-origin`, with their tests (`middleware/host.go`, `middleware/security.go`; docs/HOST_REFERENCE.md "Who the manager answers"). The socket's origin check (`b0367e3f6`) was already in. Not carried: the login page, token cache, throttle, `open_tool_cmd = 2`, the loopback CSRF skip, body limits. |
| `8055d0870` #720 | Web manager settings reach the device | **Not taken, solved another way** — the Settings page (`/config`) no longer offers the host's own settings at all: dAVEBOx offers them on the Move (its menu's Host Settings row opens the host's Global Settings screen), and the page's copies did not reliably reach the device (writes the host never read, values the host saved back over, live writes lost while SHM was unattached). Removed: the host rows and their script, `GET /config/values`, `POST /config/set`, `applyShmSetting`, `src/shared/settings-schema.json` and the shadow test that kept it in step; module settings stay on the page. Pinned by `tests/host/test_config_page_has_no_host_rows.sh` and `module_config_test.go`. |
| `50944531d` #744 | Song Mode: Shift+Step 2/3/13 belong to the tool | **Decision owed** — in SA, Shift+Step 13 is dAVEBOx's door to the host Tools menu. |
| `403a1f6d9` | External MIDI reaches audio FX and Master FX without a THRU slot | **Not taken — dAVEBOx's design** (ported and reverted 2026-12-18): reachable only while a session is suspended, where it changes what a keyboard does by going around dAVEBOx's own MIDI routing |
| `527fcaa75` #691 | Speech synthesis moves into a `schwung-tts` sidecar | **Not taken, solved another way** — the sidecar exists to keep eSpeak NG (GPL-3.0-or-later) out of the shim. Here eSpeak NG is dropped entirely: Flite (BSD-style) is the only engine, linked in the shim as before, so the shim is MIT without a second process. `tts_get_engine`/`tts_set_engine` stay for modules (always `"flite"`); the TTS Engine setting is gone. Runtime: stock 1.10's sidecar exits with MoveOriginal; no SHM clash. |
| `2b474068b` #749 | Module services: a supervised background process | **Ported** (services part only) — during a session this host's manager supervises stock's module services through stock's own `services.json`, `services/<id>.{pid,log}` (`-services-base`, default `/data/UserData/schwung`): adopts by pid file, restarts with upstream's backoff and limits, same `/api/services`, answered for the device itself only (refused from the network: no sign-in here). No Services card and no switches on any page: this host's web pages offer only what dAVEBOx offers on the device; a service is switched in Schwung's own manager. Install/update/uninstall hooks not carried: this manager installs nothing. Sign-in, CSRF changes, `open_tool_cmd = 2`, display-server listen and `install.sh` parts of the squash **skipped**. Go tests ported (Linux-only ones run in the container); not run on a device. |
| `af210159b` #707, `68e3b3745` | Remap external (cable-2) MIDI to the slot's forward channel | **Not taken — dAVEBOx's design** (ported and reverted 2026-12-18): as `403a1f6d9` |
| `900eaf3e9` #641, `da23e0e11` #664 | One standalone launch at a time; the lock in `/dev/shm`; a tool launch clears the boot strike | **Compatible** — stock 1.10's script holds its own lock for the whole session; harmless to users. `install-sa.sh` no longer copies this fork's `launch-standalone.sh` over stock's (it made the test Move launch by a path no user has; pinned by `tests/host/test_install_leaves_stock_launcher.sh`), and `src/launch-standalone.sh` is now upstream's v1.10.0 copy, byte for byte. |
| `31cb37b17` #733, `9514be720` #735 | Heal keeps the stock Move binary; the stock one is the ELF | **Compatible** — stock 1.10's heal still blesses this fork's helpers. **Deferred, after 2.5:** an ELF check before running `/opt/move/MoveOriginal`. |
| `ec30c269a` #661, `5cde0269a` #673 | "My Presets" on Master FX / Send positions | **Not taken — host screen**; dAVEBOx has its own My Presets for `master_fx:` / `send_fx:`. |
| `ef1ca7d67` #672 | Preserve host MIDI handlers across UI-only module loads | **Not taken — dAVEBOx's design** (ported and reverted 2026-12-18): it is about a tool's external MIDI, and dAVEBOx offers no Tools from inside a session; dAVEBOx's loaders save and restore their own handlers |
| `959ea31db` #674 | An empty track's sends survive | **N/A** — `slot:empty_send` is not in this fork; dAVEBOx's sends are `move_fx:N:send_a/b`. |
| `6051483c0` #682 | Long preset names scroll | **Not taken — host screens.** |
| `faebd16ca` #662 | Delete + jog click removes a device | **N/A** — `chain_editor_chrome.mjs` not in this fork. |
| `2799cd900` (merge `e0d9b4eb4` #696) | Set switch: mutes no longer land in the outgoing set's save | **N/A** — the bug is in `move_model_sync.c`, not carried. |
| `8f4c386f4` (merge `a505f3f22` #701) | List editor: Back from a category | **N/A** — `hier_back.mjs` not carried. |
| `89ab6404f` #714 | A new slot preset noted by auto-save | **Not taken — host patch browser**; dAVEBOx's side is `slotSeenLoaded`. |
| `2709216d8` #740 | Step menu on Move 2.2 | **N/A** — `step_menu.c` not carried; dAVEBOx does its own chance. |
| `b83ee40ba` #743 | Scene edit knob | **N/A** — no scenes here. |
| `960edb6f2` #631 | Mirror: a fading finger on every control | **Already here** (`72163f0dc`). |
| `0db8aa679` #633 | `claims_ccs` on a module's own screen | **Not taken — dAVEBOx's design** (ported and reverted 2026-12-18): Play and Record are dAVEBOx's transport; dAVEBOx's module screen passes buttons itself |
| `707c14d6e` #640 | Widgets in Master FX, sends and a bus | **Not taken** — dAVEBOx's widget loader already reads each bus's `chain_params`. |
| `7654ddf78` #652, `e8f677de3` #663 | List bodies inside the caller's rect | **Ported** `c3f408211` — list pages stay inside the module's rect; `text_scroll` gains `fitScrollWindow`. Reach: a module's own screen that draws a list in a smaller rect |
| `fc65a374d` #658 | Per-knob filter for a backwards encoder | **Not taken** — host grid only, off by default. |
| `faa16bcf9` #669 | Remote UI: every chain position | **Covered on dAVEBOx's Sound view** `8e4b51494` — a module's web panel at every one of dAVEBOx's positions (synth, FX, Master FX, Move-track inserts), sized to itself, with upstream's #253/#273/#274/#363 panel fixes. Upstream's 8-position chains and #638 not carried |
| `67a1e90c9` #683 | Manager serves a module page named `index.html` | **Ported** `f1909527a`, `56935cc64`, `701e03172` — a module page named `index.html` is served; `viz.extra_keys` are pumped to a module's web panel and dropped on a module swap |
| `0a7d66020` #700 | Set Pages editor in the manager | **N/A** — set pages were deleted from this fork; dAVEBOx owns projects. |
| `2fef2674f` #742 | Module surface claims | **Not taken — dAVEBOx's design** (ported and reverted 2026-12-18): while a sound is edited the steps stay in reach (to lock a parameter as it is explored) and pads play and record on the track; a module declaring it gets its screen without them |
| `0fa5feeb6` #752, `fb2422cf0` #757 | External surfaces: LCXL 3; E16 / EC4 notice a swap | **N/A** — no external-surface code here (deferred as its own project). |
| `4a2c048b2` #635 | `open_tool_cmd` launches a standalone tool | **N/A** — here `open_tool_cmd` is the session's own boot path. |
| `eeac6ae86` #636 | Docs: shm files a standalone tool may rely on | **N/A** — tools run with Move stopped; not dAVEBOx's case. |
| `a8409bc7a` #650 | `install.sh` root SSH failure message | **N/A** — the SA installer is `install-sa.sh`. |
| `f5721ae67` #642 | Speaker EQ moved to `speaker_eq.c` | **Not taken** — a bit-identical refactor. |
| `c1f7df8c8` #678 | Move model arenas | **N/A** — no `move_model.c`. |
| `53eb2abce`, `8458612c2` (merge `7e33a1fdd` #695), `2ec084e82` #728 | `tts.json` single writer; `/schwung-tts` docs | **Not reached** — overtake skips Shift+Menu, the only path that changes the settings; #728 only with #691. |
| `d4a862f44` | Tests: `usleep` under `-std=c11` | **N/A** — `test_align_capture.c` not carried. |
| `a3139eeab` #675, `63787de8b` #677, `35f401c38` #679, `5e7212a9a`, `acaa34f92` #697 (merge), `c247e4301`, `673e67ab6` #709, `7175f155a` #713, `b9815aeee` #721, `9c54d4489` #739, `753ee1ab6` #750 | Releases 1.8.0 – 1.10.0 | **Skipped** — release tooling. `src/host/version.txt` moved to **1.10.0** afterwards (2026-12-18, on request): it is a label only — the launch screen's "Schwung base" line and the manager's System page; the store's `min_host_version` check reads STOCK's `host/version.txt`, not this one. ⚠ 10 catalog modules ask for more than 1.7.3; dAVEBOx loads them, and whether this host has the 1.8–1.10 APIs they use is still not surveyed. |
| `527176883` #751, `02945403e` #755, `a69c5f20f` #754, `a574ad8b2` #753, `8ac055d04` #745, `f5dddf680` #737, `0caa85969` #741, `b5267110a` #736, `09acfbbed` #734, `187f55df6` #732, `878f8a643` #729, `842f3e04e` #730, `af068aa85` #731, `90e5223fa` #727, `4294e35b8` #725, `1a7ed4b20` #726, `5cb5f5063` #723, `175eb17ca` #724, `cd168db5c` #722, `42ad0f4e5` #719, `2edec3c9a` #715, `871b5e8e7` #718, `e9483b26f` #717, `558aabb8e` #655, `7215b85f9` #699, `b3c1e4689` #702, `8515a72ff` #704, `eb9360024` #710, `538b63e83` #708, `91eaa34ec` #706, `fbef7127c` #705, `b8926a6e1` #703, `05649750c` #693, `f288066e1` #685, `956a1f6d7` #687, `7baaa82f4` #671, `b623b1c59` #686, `6486683fe` #684, `a34c7cbbc` #659, `9dca92b56` #654, `c4c0b6c58` #653, `5e98252a1` #651, `72d9a4106` #656, `586aebd43` #648, `e877ed64b` #634, `4a526610c` #632, `b3ab206f1` #606 | Catalog entries and descriptions | **Skipped** — catalog only (this fork fetches the catalog by URL). |

### Reviewed 2026-10-05 — `v1.5.0` → `v1.7.3` (75 commits, 1 of them a merge)

Every commit in the window has a row. Ports were read from code and are covered by tests; **nothing
in this window has been heard or seen on a device yet** — rows that most need it say so.

⚠ Upstream rewrote its history again: `v1.5.0` is `9d58e8f79` there now, not the `66e5a854` the
previous window recorded. Hashes in this window are the **new** ones.

**Admission rule for this window:** a port is in only if a dAVEBOx SA session executes the changed
code, or a module dAVEBOx hosts would hit the gap in dAVEBOx's own editor. Host code this fork
carries but dAVEBOx never drives is left alone, even where upstream fixed a real bug in it.

| Upstream | What | Decision |
|---|---|---|
| `488ec18d1` #574 | Auto forwarding: a slot's cached `default_forward_channel` is refreshed on every load, incl. `load_file`, and unconditionally | **Ported** (hand-applied: one helper `shadow_slot_refresh_default_fwd`, five call sites; upstream's test taken whole). Reach traced: dAVEBOx slots are created on Auto (`standalone/scripts/project_template.py`), every note a track sends passes `shadow_chain_remap_channel` (`shadow_midi.c`), and a project's slots are restored by `load_file` — which never queried. A synth that declares a channel (MiniJV: 1) on any track but the first then received on the slot's own channel and ignored every note after a project load. |
| `7840c27fc` #614 | Link Audio: Move's packets are written to the ring in SEQUENCE order (`BufferHandle::Info::count`), with a one-packet hold for a swapped pair | **Ported** (`link_audio_reorder.h` + `test_link_audio_reorder.c` taken whole; the sidecar's write moved into `la_ring_emit`; upstream's `link_cb_note_continuity` call dropped — this fork has no continuity probe; the reorder counters ride the sidecar's 30 s stats log; header added to the `scripts/build.sh` deps). Reach: every Move track in a session is heard through Link Audio. Not heard on a device yet. |
| `93a11761f` #598 | Canvas pages: `page_first` plans a module-drawn page before its level's knob grid | **Ported** (source hunk applies as-is to `page_plan.mjs`; upstream's test block in `tests/host/test_canvas_page_first_and_knobless.sh`; `docs/MODULES.md` line). Reach: dAVEBOx's module editor plans with this library (`createParamPagesBinding`). |
| `18858ccd5` #597 | Canvas pages: a knobless `as_page` canvas still reads its `extra_keys` | **Ported** (hand-applied to `page_controller.mjs` — the guard sits beside this fork's bulk prefetch, which copes with an empty key list; upstream's test block passes unchanged, same test file as #598). |
| `daeca0536` #562 | LFO Target / file cells: a turn lists; with it, a two-value control flips BACK on a reversal inside one hold; synced LFO rate drawn on the free-rate scale; `fitHeadTail` | **Ported in part.** The `knobStep` reversal (earlier; since superseded by the direction rule). 2026-12-18: the module-declarable half — `peek:false` and `commit:"release"` (`RELEASE_COMMIT_IDLE_MS`, the read rotation skipping a pending key), `lfoRateFrac`/`divisionBeats` in `viz_draw.mjs` (reached by a module that declares an LFO picture on a division enum; `davebox/tests/js/test_module_lfo_synced_rate.mjs` asserts it in the module editor's pixels), and the `fitHeadTail` export. **Not taken:** the flat LFO-target / file lists, `io.turnDoor`, `commitValue`, `lfo_page.mjs`, the head-first header and enum-list fit (`shortenHead`) — host LFO screens dAVEBOx never opens. |
| `6fa2ba9da` #624 (end state of `#622`) | Int knobs with 17..48 values step once per 4 detents, like a selector; `isNarrowInt` keeps that band a number | **Ported, with its dAVEBOx twin in the same commit** — `knob_engine.mjs` (`MID_RANGE_MAX`, `MID_DELTA_DIV`, `isNarrowInt`, `detentsPerStep`) and `davebox/ui/ui_engine.mjs` `pageIntDetents`, so a macro and the editor never disagree (`davebox/tests/js/test_int_knob_bands.mjs` pins them equal over every range; `tests/host/test_int_knob_bands.sh` pins the boundaries, rewritten from upstream's block in `test_child_index_param.sh`, which this fork does not carry). #622's two-detent intermediate skipped. `layout_common.mjs` (EC4) and the fleet render baseline: not carried. Josh: yes. Feel not judged on a device yet. |
| `17d67ab9e` #575 | Name lists sort alphabetically ignoring case, digits as numbers (`name_sort.mjs`); QuickJS's `localeCompare` is code-point order | **Ported for what a session shows, with the dAVEBOx twins in the same commit** — `name_sort.mjs` and `test_name_sort.sh` taken (the test's source half narrowed to the shared file browser and `davebox/ui/`); `filepath_browser.mjs`; `davebox/ui/ui_engine.mjs` `engineListModules` and `engineListUserPresets` (both were hand-rolled code-point sorts). **Not taken:** the `shadow_ui.js`, `shadow_ui_tools.mjs`, `module_categories.mjs`, `store_utils.mjs` hunks — host screens a session never opens. Josh: yes. |
| `5f48268a2` #620 | A forwarded slot SET wakes an idle slot as MIDI does (`chain_mgmt_host_t.wake_slot`); a HELD trigger knob is one gesture, and touch-down re-arms it | **Ported, both halves** — `wake_slot` added to the host struct, `shim_wake_slot`, called in `shadow_param_apply_set_ex` right after the plugin forward (the one dispatcher the mailbox, the param lane and the web ring share; deliberately NOT in `shadow_direct_set_param`, which carries automation and must not keep an idle slot awake) — upstream's source pin taken whole; the latch change hand-applied to `page_controller.mjs`, upstream's test blocks in `tests/host/test_trigger_knob_held.sh` (this fork has no `test_param_access.sh`). Reach: a module-editor edit of a hosted module's parameter. |
| `cbb8f15e` #573 | "Move's set" for modules: `move_info.h`, the shim export `schwung_move_info()`, the JS global `host_get_move_info()` | **Header taken verbatim; the source is ours.** `move_info.h` is upstream's, unmodified (`src/host/` and `davebox/dsp/host/`). The shim exports `schwung_move_info()` and answers from a seqlocked store (`src/host/move_info_store.h`) that the overtake DSP publishes into through the host extension `set_move_info` — dAVEBOx's key, scale, tempo and transport — and 0 ("not provided") while nothing is published (`tests/host/test_move_info_wiring.sh`, `test_move_info_store.sh`). `host_get_move_info()` answers from the same store, which the shim keeps in a segment of this host's own (`SHM_MOVE_INFO`, under its SHM prefix) so shadow_ui can read it, with every field upstream's binding sets, and `null` while nothing is published. The export must stay: without it a native module's reader maps the fixed-name `/schwung-move-info` segment — stock's, stale, on a device that runs both. **Not taken:** upstream's live model of Move's set. |
| `c836544ce` #552 (part), `39fdaf06` #572 (part) | Live song model; with it, the slot mix mutators stop saving and logging on the SPI callback (`shadow_request_save_state` / `shadow_save_state_service`, `shadow_mix_log_service`) | **Ported: the realtime-hygiene part only** — `shadow_apply_mute`, `shadow_toggle_solo`, `shadow_chain_set_solo` and this fork's two FX-bus mutators only set a flag and bump a counter; the shim worker (`shim_worker.c`, 200 ms) saves the config and logs the resulting mix state (`tests/host/test_mix_mutators_off_callback.sh`). Reach: a session's mixer mute/solo writes `slot:muted` / `slot:soloed` / `move_fx:N:*` through the param serve, on the SPI thread. **Not taken:** the live song model itself and everything that reads it — a host feature. |
| `c836544c` #552 (part) | With the live model: the SPI path consumes the worker's set snapshot every 16 frames instead of 500 | **Ported, as its own commit so it reverts alone** — `SET_SNAPSHOT_CONSUME_FRAMES` 16 (`tests/host/test_set_snapshot_consumed_promptly.sh`). Reach: every project switch in a session. ⚠ **Unmeasured:** upstream paired the change with a settle check on its live model; here the snapshot is only published after the identity machine has decided, and a repeat is dropped by `shadow_handle_set_loaded`'s first comparison. Called out for the device pass (project-switch time AND correctness). |
| `54e0d595` #586 | Wake idle chain slots on MIDI Start and Continue | **Ported** (the shim hunk as-is at the cable-0 tap; plus the same wake in `shadow_chain_broadcast_realtime`, the path a module DSP's own realtime takes — upstream has no such path; `tests/host/test_transport_start_wakes_slots.sh`). Reach traced, and it is narrow: dAVEBOx sends its own Start to the external port only (`clock_send_raw`), so the slots hear Start only from Move's transport — i.e. under clock follow. Taken because it is eight lines and a transport-driven module there would otherwise start a beat late. |
| `66db84da` #580 | Mirror: the status line no longer re-wraps the toolbar as its text changes | **Ported** (the CSS hunk and the `fps` padding; the `audioOn` half arrived with the mirror sound, #565, on 2026-10-08). Reach: the `/mirror` page a session serves. Cosmetic. |
| `39fdaf06` #572 (part) | Chain: a `<comp>:state` read saves the knob under ANY modulation source; a state/preset write re-captures the base it replaced | **Ported, re-implemented** — upstream's swap sits in `chain_scene.c` and its predicate in `scene_morph.h`, neither carried here. `chain_mod.c` gains `chain_mod_state_swap_in/_out`, `chain_mod_state_read_begin` and `chain_mod_after_set_param` (state / preset / load); the chain's two param entry points become wrappers around the existing routes (`v2_set_param_route`, `v2_get_param_route`), which covers fx3/fx4 and midi_fx without a call site each and keeps `chain_host.c` inside its line pin. `tests/host/test_chain_mod_state_read.{c,sh}` runs the real `chain_mod.c`. Reach traced: dAVEBOx's LFO editor puts chain LFOs on slot parameters, and the slot autosave, snapshots and User Presets all read `<comp>:state` — with an LFO running they stored its swing as the knob. **Not taken** from the same commit: upstream's takeover reset (no takeover here), the mod-source id widening (lanes), and everything for lanes, scenes, the live model and the manager. |
| `cf042148` #571 | The shadow display answers the XMOS's slice REQUEST instead of free-running a 0..6 counter; the panel frame is latched on slice 1 | **Ported, its own commit** — `display_pull.h` and `test_display_pull.c` taken whole; `shadow_swap_display()`'s counter, its six resets and its slice writer replaced by `display_pull_reset` / `display_pull_serve`; `docs/SPI_PROTOCOL.md` note. It also brings the frame LATCH this fork lacked (each slice was read live, so a moving screen was stitched from several renders). Reach: every OLED frame a session draws. The request word is the one the JACK display path here already reads (`SCHWUNG_OFF_IN_DISP_STAT`). ⚠ Not seen on a device: if the request word were ever out of range the screen goes blank rather than wrong — first thing to look at in the device pass. |
| `3fbc5b2b` #571, with `39fdaf06` #572's stall gate | Link Audio: a starved block plays the last block mirrored and faded instead of silence; track depths are lined up at the shallowest; a stall on EVERY track falls back to Move's own mix, ramped both ways | **Ported as the END STATE of the two** (alone, #571 turns a shared stall into fade → silence → click). `link_audio_conceal.h` and `test_link_audio_conceal.c` taken whole at `b7f13bb3f`; the combined diff of both commits applies as-is to `shadow_link_audio.{c,h}` (this fork's copies differed by one comment); the shim hunks hand-applied — frame gate, native crossfade after master volume and speaker EQ, counters on the `link_audio` log line. Differences from upstream: `link_audio_align_tick` is bounded by `MOVE_TRACK_CHANNELS` (slot 4 of the sidecar's segment is Move's main mix here, not a track); a concealed block counts as live for the Move FX bus idle gate (`la_cache_valid = (r != 0)`). `tests/host/test_link_audio_conceal_wiring.sh` pins the wiring. Reach: every Move track in a session. ⚠ Not heard on a device. |
| `23fb18a5` #581 | Move→Schwung: the rebuilt mix is summed in int32 and soft-clipped ONCE (`mix_soft_clip.h`), not hard-clamped after every add; align-capture slot pick and send streams | **Ported: the mix half** — `mix_soft_clip.h` and `test_mix_soft_clip.c` taken whole; this fork's rebuild has FOUR clamped adds (Move FX buses, slots, send returns, overtake DSP — upstream has three and a different stage order), all now into `la_acc`, converted once immediately before `fx_target`, the first int16 consumer (overtake DSP FX, then Master FX). Upstream's second conversion around the overtake FX is not needed here: sends are summed before it. `tests/host/test_mix_soft_clip.sh` rewritten for this tree (4 adds, 1 conversion, order). Reach: every frame of a session that plays a Move track, including dAVEBOx's own DSP sum. **Not taken:** the `align_capture` half (a debugging capture a session does not arm) and `bus_mix_send_i32` (unused here). ⚠ Below −1 dBFS the result is bit-identical; above it the sound changes from a hard clip to a shoulder — to be judged by ear. |
| `b1880861` #566 | Slot volume and pan glide into the mix per frame (~5 ms one-pole); mute/solo become short fades; master volume glides too | **Ported, rewritten for this fork** — new `mix_glide.h` (state + target/advance/gain/ramp, no libm), embedded in `shadow_chain_slot_t` AND in `move_fx_strip_t`. ⚠ The pan targets are built on this fork's 0..1 BALANCE law (`shadow_pan_gain_l/r`), not upstream's −1..+1 equal-power one. All four slot mix loops (deferred fallback, the rebuild, both non-rebuild paths) and — a fork-only addition — the Move FX bus loop glide; captures and sends stay per-block, as upstream. Master volume: one ramp per block at its three audio sites. Tests written fresh: `tests/host/test_mix_glide.{c,sh}` (whole blocks, per-frame bound, and a pin that no loop is back on a per-block gain). Reach: dAVEBOx's mixer writes `slot:volume` / `slot:pan` / `move_fx:N:*`, and automation sweeps them. ⚠ To be judged by ear: fader and pan sweeps, automated levels, mute, on a chain slot AND a Move track. |
| `58ee137f` #600 | Canvas pages: `ctx.openTextEntry` (answered through `onTextEntry`) and `ctx.openFileInTool` | **Ported onto dAVEBOx's own surface** — upstream's change is in `shadow_ui.js`, a screen a session never opens. Here: `engineCanvasPageHook` (`davebox/ui/ui_engine.mjs`) gains both methods; the editor binding (`ui_sound.mjs`, `canvasPageHook`) opens the SHARED keyboard and delivers the answer from the next tick, once the keyboard is down and only if the editor is still on the module that asked; `openFileInTool` returns `false` (no Tools in a session). Before this a module calling either THREW and lost its page hooks for the visit. One addition upstream did not need: Back acts on RELEASE in dAVEBOx's editor, so a Back that cancels the page's keyboard has its release swallowed (the existing `ppAteBackPress` latch). **Screen:** a hosted module's `as_page` + `enterable` canvas page in the module editor (Instrument row → click). `davebox/tests/js/test_canvas_page_door.mjs` performs the gestures: click into the page, the page asks, Back cancels, then confirm. |
| `6fd32f65` #551 | Param pages: a module-wide `visible_if` gate is read bare in the gate lane | **Already here** — the change originated in this fork. |
| `772035cf` #601 | Serve `ui_hierarchy` for global send FX inserts | **Already here** (the send-FX inserts are this fork's own `send_fx:a:` / `send_fx:b:` namespace and already serve it). |
| `951c4d3c` #560 | Mirror: reconnects on its own; draws the whole device under the screen | **Already ported** ahead of the previous watermark — see "Web mirror (#560)" below (listed there under its pre-rewrite hash `da7f4bf1`). |
| `35dbc5d3` #565 | Mirror: record the device's sound with the video | **Ported 2026-10-08** — see "Web mirror" below (`08f8b387` there), with #572's two mirror hunks and #580's `audioOn` half. |
| `92fd8700` #557 | Second-host handoff: standalone dispatch, requested-exit respawn, launcher watchdog, child signal masks | **Already here** for the launcher pause/resume and the standalone dispatch (this fork is the second host it was written for). **Not taken:** `child_reset_signals()` — teardown only, and `standalone/scripts/reap-session.sh` already handles the children that block TERM. |
| `e29ba052` #605, `ecf1c828` #609 | Slot modules load OFF the SPI callback; a set switch confirms each slot and never saves the old set into the new one | **Not in this batch — its own project.** The largest performance item in the window (upstream measured 432 ms of silence on a module pick). It collides with this fork's same-frame param dispatcher, the render pool and the four-fixed-position FX layout, and gets a design pass first. |
| `9510955b` #612 | Resample bridge: never hand Move an all-zero input block | **Not taken — not reached.** The bridge is off unless the host's "Sample Src" row turns it on; a session never sets it. |
| `c836544c` #552 (the rest), `82df105e` #567, `aba4adbb` #569, `a7460e24` #611 | Move's live song model: reader, mute/solo follow, set alignment; volume / metronome / selection from it; pre-model clip inference retired; Move 2.1.1 note records | **Not taken — host feature.** dAVEBOx owns its own sequencer and project identity; nothing in a session reads Move's song document. (Two realtime-hygiene parts of #552 ARE taken, rows above.) |
| `9e1d8ae8` #553, `b03e358f` #564 | Automation lanes resolved from the live model; on by default | **Not taken — host feature** (dAVEBOx has its own automation). **Ported from #553: the chain's child-key metadata lookup** — `parse_child_templates`, `chain_child_key_base`, the per-position alias cache and their use in `find_param_by_key` (synth, all four FX positions, both MIDI FX), so an instance key (`pad3_x`, `p01_tune`) gets its level's base-key metadata; `fx_child_keys` permutes with an `fx:move`. Adapted: the loads go through one helper, `parse_position_params` (chain_host.c's size pin), and an unloaded synth keeps its templates until the next load (its param count is 0, so nothing resolves). `tests/host/test_chain_child_key_lookup.{c,sh}`. Reach: dAVEBOx's LFO editor targets a slot parameter, and a module's own `chain_params` may list instance keys its hierarchy declares once. **Also ported from #553's `chain_params.c`:** a key declared on several levels keeps its first declaration (it discarded the whole hierarchy), and `chain_params` is merged into a hierarchy that declares inline params (`merge_chain_params`: float/int/enum only, brace-aware, a key both declare keeps the hierarchy's). Upstream's DR32 fixture (`tests/fixtures/dr32`) and its test are in `tests/host/test_chain_params_hierarchy_merge.{c,sh}`, with fixtures of its own for each behaviour. Reach: the table is what the chain serves as `<comp>:chain_params` when a module does not answer it, which dAVEBOx's LFO target list (`lfoParamList`), macro metadata, snapshot morph and editor description (`engineDescribe`) read; a module that answers `chain_params` itself is unaffected. |
| `9278c069` #550, `3d233932` #558, `e47cc77b` #559, `ccf3db17` #561, `3dac02f9` #568, `a377bfd0` #570 | Scenes: Octatrack-style morphing, `scenes:driven`, docs, driven settings on knobs, pad pairing, armed-snapshot Delete+knob | **Not taken — host feature** (dAVEBOx has its own snapshots and morph). |
| `c4d2ac85` #576, `58d3640d` #577, `de0b7aca` #579, `fd2d645a` #582, `b992208f` #588, `054a62ab` #616, `683205a6` #617, `2a420965` #619 | Step menu and step chance | **Not taken — host feature** on Move's own sequencer. |
| `346a181e` #592, `a5d86057` #594 | Co-run grid: parameter-page input routing, overlay Back | **Not taken — host screen.** |
| `bcbabe00` #595, `c482111b` #596 | Knob card stuck after a held dismiss; 4-up row with no `ui_hierarchy` | **Not taken — host screen** (the host's knob card; dAVEBOx draws its own). |
| `b262e757` #622 | 17..48 int knobs at 2 detents per value | **Skipped — intermediate.** #624's end state (4 detents) is what was ported. |
| `26c79898` #623 | Remote UI: `"viz": false` emptied a module's whole `chain_params` | **N/A** — this fork's `remote_ui.go` does not decode `viz` as a struct; the failure cannot occur. |
| `aba8633a` #589, `8efc2a2c` #607, `dd878a58` #587 | Manager: duplicating a set copies all Schwung state; installs by rename; custom GitHub install understands multi-module `release.json` | **N/A** — manager surfaces a session does not carry (dAVEBOx owns project copy; modules are installed from stock's manager). |
| `0486ef1c` | Merge of #571 | **No content of its own** — its two commits have rows above. |
| `087dc325` #578, `d91c8917` #583, `9d8623a8` #599, `cfeb2b0a` #602, `25d362d3` #610, `8328fb76` #615, `1dda92e9` #618, `911136d7` #621 | Releases 1.6.0 – 1.7.3 | **Skipped** — upstream release tooling. |
| `89099a14` #554, `7bd9bf9a` #535, `7ff38da3` #555, `1b2ff7d4` #563, `a31b3d19` #584, `f0b22b2f` #585, `ba3b39d3` #590, `aaa9d1d2` #608, `a8386b56` #593, `2467bcc2` #603, `4fc9fdad` #613, `b7f13bb3` #626 | Catalog entries | **Skipped** — catalog only. |

**One past the watermark, unread:** `443466ab` #606 (catalog: SetBfree) — catalog-only by its title. Listed in the 2026-12-17 window as `b3ab206f1`.

#### Module compatibility at 1.7.3

- **ABI: unchanged.** `host_api_v1_t` is still 184 bytes upstream; nothing upstream added collides
  with this fork's two extra members (offsets 168 and 176) or with `move_plugin_host_ext_v1`.
- **One module-facing JS global, one native export:** `host_get_move_info()` and
  `schwung_move_info()` (#573). Both exist here and answer what the overtake DSP publishes (dAVEBOx's key /
  scale / tempo / transport); with nothing published, the JS one answers `null`, the native one `0`.
- **New module.json / canvas surface a module may use, and what it gets here:** `page_first`
  (works); `extra_keys` on a knobless `as_page` canvas (works); `ctx.openTextEntry` /
  `onTextEntry` (works, in dAVEBOx's editor); `ctx.openFileInTool` (returns `false`, as does
  `host_open_file_in_tool` on a module's own screen — see below);
  `peek: false` / `commit: "release"` (work, `63297ff15`); `io.turnDoor` (ignored — a host LFO
  screen dAVEBOx never opens).
- **Older surface, checked against stock 1.10 (`527176883`) on 2026-12-18:**
  - `shadow_component_trailing_menus()` / `shadow_component_run_action()` and the `chain_ui` hooks
    `onPresetsChanged` / `restorePage` (#396): **work** on dAVEBOx's module screen (`ui_chain.js`,
    reached by TRACK CONFIG → the block → click). The rows are dAVEBOx's own editor's.
  - external MIDI to a fullscreen canvas's `onMidi` with `source: "external"`: **works** (the note
    still plays on the track). **Adapted:** after dAVEBOx's MIDI In channel filter and only for the
    track the canvas's module sits on (none on a session bus); upstream hands it everything, raw.
  - the jog touch (note 9) to a fullscreen canvas and to a module's own screen: **works**.
  - `ctx.sourcePath()`: **works** on every canvas ctx (fullscreen, page, page hooks, hosted bank
    editor). Upstream has it on the fullscreen canvas only.
  - (The four above: `a81ae7065`.)
  - `ctx.openFileInTool` / `host_open_file_in_tool`: **return `false`, by design.** dAVEBOx offers
    no Tools from inside a session: a tool with its own DSP would replace dAVEBOx's engine.
- **Nothing crashes or refuses to load.**


### Reviewed 2026-09-27 — `35260e0b` → `v1.5.0` (226 commits, 13 of them merges)

Every commit in the window has a row (checked by script: 226 hashes, 226 listed). Read from code
only — nothing here was measured on the device. "Port owed before release" means the port is
required before dAVEBOx's first release and has **not** been done yet; when it lands, the row
changes to "Ported" with the commit.

| Upstream | What | Decision |
|---|---|---|
| `d15112fa` #545 | Envelope viz `mode` role: the picture draws A-H-D or A-S-R as the voice plays it | **Ported** (cherry-pick, clean; docs/MODULES.md gains the `role: "mode"` subsection). Was: `viz_draw.mjs` `drawEnvelope` ignores the role (`viz.mjs:245` carries it), so DR32 0.4.0 (which declares it, `span:false`) draws A-H-D in A-S-R mode in dAVEBOx's module editor. Applies cleanly. |
| `dff2624a` #515 | Line In slot parked on silence (heard as a gate); `requires_continuous_processing` for generators, implied by `consumes_line_input`; `json_get_flag_in_section` | **Ported** (hand-applied onto shadow_render_slot_task; Line In module.json hunk n/a (no built-in Line In); json_get_flag_in_section already in from the FX-flag fix; chain_host.c split budget 2900 -> 2950; test check 7 tightened — the upstream form survives deleting the silence guard). Was: **Port owed before release, hand-apply** — the render here is split into `shadow_render_slot_task`. Also fixes a bug that is ours independently: the FX loader reads `requires_continuous_processing` with `json_get_int_in_section` (`chain_host.c:363`), so the documented spelling `true` reads as 0 and every FX declaring it (rrverb10, echidna-fx, monomodule-fx) is parked on silence. Take it WITH #547. |
| `9e1839c0` #547 | Resample bridge writes AUDIO_IN last, so a Line In slot never reads its own mix | **Ported** (hand-applied; audio_in_restore.h absent here so its hunk is dropped; our overtake AUDIO_IN restore stays (now cannot undo the bridge); test uses sed -n 1p, not head, under pipefail). Was: **Port owed before release, hand-apply** (bridge at `schwung_shim.c:7668` runs before the slot render). `audio_in_restore.h` does not exist here — drop that hunk. ⚠ Read from code, unverified on device: the overtake AUDIO_IN restore runs every frame of an overtake session and overwrites the bridge, so Resample-on-Mix may record the jack during a dAVEBOx session; moving the call fixes that too. Independent of #500. |
| `988ed244`, `bb0b2a6e`, `839e0f5c` | Outbound UI MIDI: a one-writer/one-reader ring (`ui_midi_out_ring.h`); a message is written whole or refused whole; outbound length must be a multiple of 4; inbound damaged SysEx dropped whole | **Ported (the outbound half)** — `ui_midi_out_ring.h` taken whole; `shadow_midi_out_t` is `write_idx`/`read_idx` at this fork's 512-byte buffer; `js_shadow_midi_send` refuses a length not a multiple of 4, stages the message and pushes it once, all-or-nothing, still through `shadow_midi_out_admits` (the 64-byte cable-0 headroom kept). `standalone/scripts/blank-leds.py`, which writes into STOCK's ring at launch, is now a ring producer too (stock 1.5.0 has this ring at 4096 bytes and the old writer refused it). Was: live race here: `shadow_midi.c:541-550` reads `write_idx`, copies, then zeroes and memsets while `shadow_ui` (another process) may be appending — a packet JS was told was sent is erased; `js_shadow_midi_send` writes a prefix and drops the tail. Carries LEDs, palette SysEx and raw external CC/pitch bend. ⚠ Keep this fork's 64-byte cable-0 headroom (`shadow_midi_out_admits`). The inbound half of `839e0f5c` is N/A (no inbound SysEx parser in dAVEBOx). |
| `c1a172cb`, `6eea5aee`, `c5fda6f0`, `c0aa518e`, `a0371068`, `351e7d90`, `cce06c58`, `54f989d0`, `8be965a0`, `82943c5f`, `259989dd`, `d08f03d0`, `a1697424`, `d7af52e2`, `3aa95b3c`, `b230987d`, `77005ad9` | The outbound MIDI **carry** (`ui_midi_out_carry.h`) and its follow-ups: overflow is delayed not destroyed, paced placement, whole-message placement, last frame's own packets cleared, one drain per frame, counters, cable-2 SysEx retry; build derives shim header deps | **Ported as the `v1.5.0` end state**, with #364 — `ui_midi_out_carry.h` taken whole except `UI_MIDI_CARRY_PACKETS` 128 (= this fork's 512-byte buffer; the header's own assert keeps them equal); `MSG_RETRIES` kept at upstream's 2; counters published as globals and on the shim's `UI-MIDI out:` timing line. Was: owed as the END STATE, not commit by commit — intermediate states carry bugs (`259989dd` without `b230987d` + `77005ad9` wipes whole messages). Needs **#364 `4b591964`** (2026-08-31), which predates the previous watermark and was never taken or listed — a ledger gap found by this pass. Here `shadow_midi.c:579` stops at the first packet that does not fit the mailbox and the rest of the batch is lost silently. Decide `MSG_RETRIES` explicitly. `d7af52e2`'s build half is already here more broadly (`scripts/build.sh:191`). |
| `1dfd31f5` | Shim → shadow_ui MIDI delivered in arrival order (both sides walk a ring) | **Ported** (ui_midi_ring.h whole; MIDI_BUFFER_SIZE for SHADOW_UI_MIDI_BYTES; the knob-detent reserve rewritten for the cursor — one acquire load at (wr + RESERVE*4); sizing test dropped; 3-byte dispatch + pad trace kept). Was: **Port owed before release.** Lowest-free-slot producer + index-order consumer reorder a burst of pad/button/knob/external MIDI reaching dAVEBOx. ⚠ The fork-only knob-detent reserve (`shadow_ui_midi_policy.h`) is index-based and must be redone for a ring cursor. |
| `7776fa11` #519 | param_pages: skip the re-plan when the contract is byte-identical | **Ported** (cherry-pick, 3-way (line offsets only; reviewed against the fork controller, full host + davebox suites pass)). Was: **Port owed before release, hand-merge** (`page_controller.mjs:1106`/`:1171`). Each wasted reload is ≈65 ms on a large module on the preset/selection settle path of dAVEBOx's module editor. |
| `ae715afc` #511 | viz: LP>HP drawn as two corners; LFO shapes EXP DN/UP, SQU UP/DN, RAMP DN | **Ported** (cherry-pick, clean). Was: **Port owed before release.** Applies cleanly. Without it those names draw as a sine and LP>HP as a band-pass in dAVEBOx's editor. |
| `6f696f63` #530 | `touch_observe` (knob/jog touch edges to the synth, MIDI source 5); fullscreen canvas `extra_keys` + `fullscreen_live_ms` + `onValues` | **Split.** `onValues`/`fullscreen_live_ms`: **ported** into dAVEBOx's canvas dive (`davebox/ui/ui_canvas.mjs`, `onValues` as `{ values, nowMs }`, interval ≥ 50 ms). Do NOT take the draw-path ctx strip (`DRAW_PATH_HOOKS`); older read-in-draw modules rely on it here. `touch_observe`: **Not taken — dAVEBOx's design.** dAVEBOx's knobs and jog are almost never on the instrument's own parameters (they edit clip settings, other tracks, dAVEBOx's banks), so a touch copied to every opted-in synth would fire its touch action while the user does something else, and nothing records it, so it sits outside dAVEBOx's recording and undo. A port would need the touch only while that synth's own page is up on dAVEBOx's knobs, and it to be recordable. |
| `e63dc2a0` #542 | A held step's lock value drives the graphic, not the live value | **Ported** (cherry-pick, clean — parity, not triggerable in dAVEBOx today). Was: **Optional.** Clean apply; not triggerable in dAVEBOx today (its lane-focus decoration never lands in `modValues`). |
| `407d3041` #540 | Slot mute/solo follows Move's track, live and from `Song.abl` at boot/set load | **Not taken.** Every dAVEBOx project keeps Move's mixer neutral, so the Song.abl sync would force every slot unmuted/unsoloed on every load and wipe dAVEBOx's own slot Mute/Solo. The live half is inert in overtake. If ever taken, it must skip dbx-host sessions. |
| `d72a3cf8` | Solo is additive (several slots soloed) | **Not taken — a product decision.** Here solo is exclusive by design (`shadow_chain_set_solo`, `shadow_recount_solo`), across chain slots AND Move FX buses; a port adapts both families. |
| `54818013`, `d851b9d0` | Slot pan: stereo balance −1..+1, equal-power | **Already here, DIVERGENT — never cherry-pick.** This fork has `slot:pan` as 0..1 with a linear balance (`shadow_chain_mgmt.h:320-327`), used by dAVEBOx. Same key, different range: a cherry-pick would misread every saved pan. The curve is a separate question. |
| `d396d36d`, `e2b67735`, `3b721d0e` | Empty/inactive slot drains its own sends and follows its fader in the Move passthrough; E16 web mirror | **N/A** — this fork has no empty-slot passthrough; Move tracks go to their own Move FX bus with its own level/sends. The rest is E16. |
| `23cb8aad`, `61bc4064` | Master filter: one knob, LP left / HP right, off at centre; `M_PI` for strict C | **Not taken — future feature** (see below). Its surfaces are a host settings screen and the E16 mixer. If taken, take `61bc4064` with it (the libc trap). |
| `1543007e` #541 | `io.isAutomated`: automated params get their own mark and `:base`/`:effective` motion | **Ported** (2026-12-18, adapted). `isAutomated` and `drawAutomatedMark` as upstream for a BOOLEAN answer (2x2 mark, motion, `isAutomatedCached`); the strings `"auto"`/`"auto-off"` keep this fork's circle and its no-`:base` rule from either hook, drawn once. Added: `setHostAutomation`, the source a controller with no `isAutomated` asks — dAVEBOx installs its lanes there around each call into a module's own chain screen (`ui_chain_host.mjs`), so a module's own grid marks dAVEBOx's lanes. dAVEBOx's own editor still answers through `isModulated`. `tests/host/test_automated_mark.sh` (upstream's, adapted), `davebox/tests/js/test_chain_ui_automated_mark.mjs`. |
| `ee791b7d` #543 | Opt-ins: `turn:"absolute"`, `display:"big"`, `io.allowEnumPeek`, `anim.activity()` | **Ported** (2026-12-18, hand-applied): `display:"big"` (`shouldDrawBigNumber`/`bigCellFits`/`bigValueText`/`widgetKindFor`, the big face's `: % / . # A-G`, file `font_big_num.mjs` taken whole), `drawnBig` + `io.allowEnumPeek` in the controller, `activity()` in `anim_state.mjs`. `turn:"absolute"` needs no code here: this engine already turns every two-way by direction (2026-10-11), which is the rule the declaration asks for — pinned by an adapted `test_turn_absolute.sh`. Reach: dAVEBOx's module editor is this controller — `davebox/tests/js/test_module_param_opt_ins.mjs` opens it on a declaring module. Upstream tests taken: `test_big_value_declared`, `test_big_enum_no_peek`, `test_enum_peek_hook`, `test_anim_activity`; not the fleet baseline (needs upstream's 100-module fixture). |
| `37a0ac7f` #533 | Gated pages: a module's own mode chooses the page set | **Already here** (ported 2026-09-21 with its correction `07857f6e`, see "Corrections to our own PRs"). |
| `9c4ada04` #538 | Module picker "Sort by Type" by catalog category | **Not taken — future feature** for dAVEBOx's own pickers; upstream's lands in the host picker dAVEBOx never opens. |
| `e7376af6` #516, `e52c1c20` #517 | Remote UI: a component's panel was folded; `viz.extra_keys` reach the browser and stay live | **Not taken yet — web surface.** A #516 port must also add fx3/fx4: `schwung-manager/static/remote-ui.js` `COMPONENT_KEYS` lacks them though the Go side has them. |
| `948e0ec6` #512, `de5268dc` #537, `57494b27` #546 | Manager: module web-UI link, beta channel flag, Platforms tab removed | **N/A** — store/manager surfaces this fork does not carry. |
| `407c2250` | Manager: lift the 60 s write deadline for the mirror stream | **Ported with #560** (see "Web mirror" below). Was N/A; the mirror page is a surface this fork now carries, and the deadline cut its feed once a minute. |
| `0ae48972` #509, `0a2a0376` #518, `94d4642d` #523, `6977c4c6` #528, `d7974867` #526, `8d0ac976` #525, `e2c09798` #524 | Automation lanes (record a knob against Move's clip), then removed from main | **N/A.** Net effect is NOT zero upstream (clip-state diagnostics and some `param_pages` refactors stay), but none of the leftovers is here and dAVEBOx has its own automation. Merge hazard only: upstream `param_pages` patches now carry context lines this tree lacks. |
| `43e3c3b7` #527 | `param-slow` elapsed time in signed ns (a false 71-minute accusation) | **Already here, independently** (`timespec_delta_us`, `src/host/timespec_delta.h`). |
| `d7968fec` | Display server: free a closed page's stream slot; 3 s keepalive to stream clients | **Superseded by the #560 port** — `display_server.c` was taken whole at #560, whose per-client queue, `hb` heartbeat, stall drop and evict-oldest replace this ping loop. Was: Optional. |
| `cebf6b94` | Forward the E16's two-byte CIN 6; hand JS only real SysEx bytes | **N/A** — the filter here already forwards it; dAVEBOx parses no inbound SysEx. |
| `0baa6958` | Revert two E16 display-latency changes | **N/A** — never had them. |
| `66e5a854` #548 | Release 1.5.0: version bump, release notes | **Skipped** — upstream release tooling. This fork's `src/host/version.txt` reads 1.5.0 — the Schwung base it tracks (see Module compatibility). |
| `18704e35`, `97c000fc`, `8e9ff1e8`, `387bccac`, `407de5e5`, `0cdadf31`, `d6241d18`, `67e8f4c6`, `aeaa573f`, `b6b507de`, `885ab0f0`, `2d4284eb`, `848cf89e`, `1ac394ec`, `b0ffc51d`, `ba019f99`, `cbef40b7`, `ab3e7c43`, `fd3e033f`, `e4b7a4cb`, `8c9ed98d`, `53c71222`, `a6d88277`, `9c81d797`, `857b9e70`, `bcfacb22`, `98961043`, `c211eef6`, `39f64210`, `174ef716`, `fe33c564`, `12785b59`, `533a3642`, `93111bad`, `aafc843d`, `b5aa9725`, `c36ce910`, `31109ce9`, `af76f29a`, `a9868170`, `bec50f8f`, `4825de95`, `0a89ee0e`, `e50b9e2a`, `54460263`, `14944547`, `35e976da`, `970782f0`, `23b0a107`, `893b4d90`, `8e290c08`, `90b45fee`, `8b0d3cc5`, `7ef8da3c`, `e7e1de6f`, `cc76d308`, `0c43649e`, `9b04fe2a`, `2124d2d1`, `b2de604e`, `aa78dbb5`, `96bde3a3`, `474ea939`, `05bcdacb`, `bfb2dd91`, `01a6b849`, `ca9eb35f`, `cf436fc4`, `d4cc619b`, `854afcca`, `8bdd6bac`, `27bccd08`, `5a294bf0`, `86bd7c5e`, `ef0c7108`, `4b84a8c5`, `f37366e2`, `a91f2855`, `d23f8c0a`, `4daa5d7c`, `bfaa662f`, `079ec307`, `f59c0ae4`, `04d97687`, `1ea1c2dd`, `9a258216`, `61ea9799`, `43d3643d`, `ea518191`, `5ce395bc`, `b166f1ba`, `83a742ff`, `3219e3dc`, `e8f68bd3`, `5234523f`, `03e91b52`, `cc8dd5aa`, `dae0f534`, `cd807044`, `d63f79ac`, `270d2a49`, `28b174af`, `8b124f4d`, `5a3ea8d9`, `bdf2b1d4`, `f976ea4b`, `75808a7b`, `745db506`, `5ff3e11d`, `ebbd16d5`, `77e9108f`, `7f2ff53b`, `6e3b7040`, `7aa6310e`, `55061bc0`, `24beb9f6`, `e142cf46`, `71221c21`, `44779ea5`, `df1086f6`, `4deec385`, `74742ccc`, `bac8f570`, `6b73db0c`, `ebc53bf6`, `4dbbe644`, `3525a2b1`, `5a0f3f09`, `7768cf65`, `7abb6ffa`, `edfa20df`, `ae560254`, `e9ca8ef9` (#544, #539) | OXI E16 + Faderfox EC4 as full control surfaces (Map/Knobs/Custom layouts, E16 Mixer, Follow Focus), the generic CC map (Shift+Vol+Sample learn, per-Set `controls.json`), the manager Controls page, their tests and bench tools | **Not taken — future feature** (see below). As shipped it cannot work in a dAVEBOx session: the shim gates surface input and the CC map on `!overtake_mode`, dAVEBOx replaces `onMidiMessageExternal`, and Follow Focus reads only the shadow UI's own views. The learn chord Shift+Vol+Sample is dAVEBOx's quantized-sampler chord. ~13.4k lines under `src/` touching five keep-list files. |
| `8c58a376`, `f6d604d7`, `39893fcb`, `122ae3e8`, `e44ddaa0`, `15e03d66`, `6a287257`, `9e59e19d`, `2299d72c`, `391056c5`, `51b63b77`, `0ffd27c1`, `0c919577`, `1d8a755a`, `239cd000`, `27de536d`, `62b12ce7`, `a67bc7a5`, `460abe80`, `9f2ad5f0`, `87c6dcf6` | Catalog additions (Loopex, Trance Gate, SIMIAN, CHONK, Piano Practice, …), E16 design notes, plans and task bookkeeping | **Skipped** — catalog, docs and upstream release tooling; no `src/` change. |
| `9b539425`, `909c2da6`, `05edf96f`, `54962b58`, `734068bf`, `37926822`, `e452a910`, `30817852`, `2fdbe7c0`, `84852783`, `715c3135`, `21368244`, `7149abb8` | Merge commits (#544 and the E16 task branches) | **No content of their own** — the commits they bring in have rows above. |

**Pre-watermark gaps found by this pass** (the commit-list rule above, broken once more):
- **#364 `4b591964`** (2026-08-31) — "SysEx out: a packet that does not fit is delayed, not
  destroyed". Never taken, never listed; ported with the carry above.
- **#367 `67740e54`** — `capabilities.wants_sysex`. Absent here: a slot module that asks for SysEx
  gets none. Only upstream's `sysex_probe` declares it. Not taken.

#### Module compatibility at 1.5

What a module written for Schwung 1.5 can declare or call, and what it gets here:

- **ABI: unchanged.** `plugin_api_v2_t`, `audio_fx_api_v1/v2.h` and `midi_fx_api_v1.h` are
  byte-identical to `v1.5.0`. `host_api_v1_t` changed only by comments and a `_Static_assert`.
- **JS globals: none module-facing.** Upstream added 11 (`host_cc_claim_set`, `host_cc_learn`,
  `host_external_surface`, `host_ui_midi_pace`, `host_ui_midi_foreign`, `host_e16_mirror`,
  `host_step_observe`, `move_midi_cable_send`, `shadow_get_held_step`,
  `shadow_get_held_step_is_hold`, `shadow_get_delete_held`) and removed none; all are used only by
  upstream's own shadow UI. None exists here.
- **Nothing crashes or refuses to load.** What misbehaves silently until the ports above land:
  - an FX's `requires_continuous_processing: true` (ignored — parked on silence);
  - the envelope `mode` role (wrong picture);
  - the #511 LFO/filter names (wrong picture);
  - a fullscreen canvas relying on `onValues` (frozen);
  - a Line In generator (gated on silence).
- **Degrades gracefully:** `ui_pages` (a surface-only fallback), `subcategory` (#538), Remote UI
  `extra_keys` (#517). (The jog touch listed here until 2026-12-18 now reaches a canvas: the shim had
  always forwarded it in a session; dAVEBOx's own note handler dropped it.)
- **Version gating: none, by design.** dAVEBOx lists and loads any installed module whatever its
  `min_host_version` — the only gate is stock's manager, against stock's own version. This fork's
  `src/host/version.txt` still reads **1.1.1** and feeds the splash's "Schwung base" caption.
- **`host_api_v1_t` tail — same geometry as upstream.** Upstream ends in `reserved[8]` at +120
  (sizeof 184). This fork keeps sizeof 184 and a NULL run at +120..+167 (`reserved[6]`), with
  `midi_send_internal_slot` at +168 and `clock_output_enabled` at +176 — upstream's reserved[6]/[7].
  It used to put them at +120/+128 (sizeof 136), which is unsafe in two directions: a module with a
  drifted header (breakbeat's `get_project_bpm` resolves to +120) would find a live pointer and call
  it, and moving the fields past +184 instead would make a dAVEBOx binary over-read under stock.
  Enforced by `_Static_assert`s in the header and `tests/host/test_host_api_null_run.c`. New host
  capabilities go in as dlsym'd exports, never as fields.
- **Borrowed stock modules:** in this window only `sound_generators/linein/module.json` changed
  (it now declares `requires_continuous_processing`), which this fork ignores for generators until
  #515 is ported.

#### Worth building later (not taken in this window)

- **E16 / EC4 control surfaces + generic CC map (#544, #539).** Needs, at least: surface input
  allowed through in overtake (a module opt-in, or dAVEBOx forwarding its external-MIDI handler),
  a Follow Focus source that dAVEBOx's module editor publishes, settings rows in dAVEBOx's own
  menu, a learn gesture that is not Shift+Vol+Sample, and the E16 Mixer mapped onto dAVEBOx's bus
  mixer rather than slot volumes (the neutral-mixer rule). Size L.
- **Additive solo** (`d72a3cf8`) — both solo families here would change.
- **Master DJ filter** (`23cb8aad`) — needs a dAVEBOx control to live on.
- **Sort by Type** (#538) in dAVEBOx's instrument picker and FX browser.
- **Remote UI** #516 / #517, with fx3/fx4 added to `COMPONENT_KEYS`.

### Reviewed 2026-09-14 — `8e1d99f4` → `upstream/main` (23 commits)

| Upstream | What | Decision |
|---|---|---|
| `e912756d` #486, `444be110` #485, `43c08481` #484, `3bc05eb8` #488, `317b8c37` #495, `52439245` #496, `9c2f4a54` #499, `e3b42ed8` #498, `ef07aa44` #501, `d2d92254` #503 | Catalog/taxonomy: new modules, subcategories, tags; `module-catalog.json` + `taxonomy.json` + `schwung-manager` filter UI only | **Skipped** — catalog is fetched from **upstream's** hardcoded URL (see the note above); this fork's edits to it do nothing, and the taxonomy filter lives entirely in `schwung-manager`'s own templates, a store surface this fork does not use. Verified via `git show --stat`: no `src/` file in any of the ten. |
| `f84c477f` #497 | `host.channels.stable` catalog field + mirror test | **Skipped** — catalog + test only, no `src/` change. |
| `844cc7d8` #390, `2adb05e3` #505, `c50908ff` #506 | `schwung-manager`: beta/stable channels, stale-catalog downgrade guard, Check-for-Update cache/lock | **Skipped** — `schwung-manager` Go/template code only, a store surface this fork does not carry (verified `--stat`: `schwung-manager/*.go`, `templates/*.html` only). |
| `fbe33154` #502 | `schwung-manager`: single builder (`build-manager.sh`) + CI pin; `install.sh`'s `go`-guard silent-skip fixed | **Skipped, applicable-to-upstream-only** — `install.sh`/`build.sh` here are `dbxhost`'s own scripts (`standalone/scripts/install-sa.sh` etc.), not upstream's; the bug fixed (silent stale-manager ship) is specific to upstream's manager-build indirection. No `src/` change. |
| `035b96f2` #507 | Licensing: LICENSE/THIRD_PARTY_LICENSES consistency, GPL text shipped; `JackShadowDriver.cpp` header corrected | **Skipped** — docs/licensing only; the one `src/` file touched is a **comment-only** header-block correction (verified in the diff: code starts unchanged at line 33). ~~This fork's own licensing statement is separate and unaffected.~~ **Corrected:** it was affected — this fork's shim links `-lespeak-ng` too, so its binary is GPL-3.0-or-later as conveyed. Ported: consolidated `THIRD_PARTY_LICENSES.md`, `licenses/GPL-{2,3}.0.txt` shipped in the payload, `JackShadowDriver.cpp` header; pinned by `tests/host/test_license_consistency.sh`. |
| `2ecdb741` #508 | Release: version-agreement test, `release.json` bump | **Skipped** — release tooling for upstream's own release process. |
| `35260e0b` #510 | Docs: `BOOT_TARGETS.md` design note | **Skipped** — docs only. |
| `1491fe1d` #400 | `shadow_ui.js`: clear the loaded-preset record (`currentUserPresets`) when a chain position changes hands, so an incoming module's My Presets page didn't read the outgoing module's name | **Already here, independently.** dAVEBOx never uses the host's `enterComponentSelect`/`currentUserPresets` path (it picks through `applyModulePick`, `davebox/ui/ui_sound.mjs:7596`) — it has its own `presetRecord()`/`setPresetRecord()` (`ui_sound.mjs:2178`), keyed by `slot:comp` and immune to this bug **by construction**: the accessor checks `r.mod !== S.moduleId` and drops the stale record lazily on every read, rather than needing an eager clear on the swap gesture. No port needed. |
| `485740bc` #396 | `shadow_ui.js` + `component_load_gate.mjs`: a chain component that draws its own param grid (ships `ui_chain.js`) now gets the host's trailing "My Presets"/"Module" pages too | **Ported onto dAVEBOx's own surface** `a81ae7065` (2026-12-18). Was: not applicable — written before dAVEBOx ran a module's `ui_chain.js`. Now the two globals are installed by `ui_chain_host.mjs` for each hosted call, and answer with dAVEBOx's own rows and actions (`moduleTrailingMenus` / `moduleRunAction` in `ui_sound.mjs`, the same ones its editor's last two pages use). The action runs after the hosted call returns. A row that opens a screen comes back to the module's screen, reloaded, with `restorePage(name, { enter })`; Save and Save As call `onPresetsChanged`. Adapted: the restore names the page the row is on (upstream says "My Presets" for Swap); the answer is `true` for every action dAVEBOx knows, since the action has not run yet when it returns (upstream: `false` for Save or Delete with no preset loaded); bus positions get the rows dAVEBOx's editor gives them. **Screen:** TRACK CONFIG → the block → click. `davebox/tests/js/test_chain_ui_trailing_pages.mjs`. |
| `820e2db1` #465 | `src/shared/param_pages/page_controller.mjs`: coalesce `replanIfCondition` writes to one `planPages()` per tick (an encoder sweep on DR32's send-effect page cost 112 full replans in one 10.6 ms tick) | **Already here.** `dbxhost/src/shared/param_pages/page_controller.mjs` — the shared file `davebox/ui/ui_sound.mjs`'s `createParamPagesBinding` runs on — already has `replanOwed`/`flushReplan()`/`replanNow()` at the same call sites (`tick()` line ~2106, `replanIfCondition` ~3645). No drift, no port needed. ⚠ **Corrected 2026-09-24: the feature was here, Charles's review commit `ba6803c2` (on the same PR) was NOT** — ported then, see "Corrections to our own PRs". |
| `0aee5d89` #500 | `src/host/shadow_resample.c` + `shadow_dbus.c` + `shim_worker.c`: delete the screen-reader-text sampler-source classifier (a bare substring match that never saw a true positive and gated a resample-bridge mode, `mode 1`, that no shipped UI could select) and its dead 4th argument; fix a real JS/C disagreement on migrating the retired mode-1 value | **Applicable & worth porting — needs Josh.** `dbxhost/src/host/shadow_resample.c` carries the identical pre-fix code: `native_resample_bridge_mode_from_text`, the same mode-1 hole, and (unverified here) the same JS `parseResampleBridgeMode` migration gap in `src/shadow/shadow_ui.js`. This is host-level audio-input routing plumbing with no screen of its own — it runs in the background regardless of which UI has focus, so the gate's "name the dAVEBOx screen" question doesn't apply the way it does to a UI port. It is real dead-code removal plus a correctness fix (mode-1 backward-compat migration agreement between the C boot-time reader and the JS runtime reader) on a shared audio-routing path both installs carry. Low urgency (no live bug observed — mode 1 is equally unreachable here), but it is a genuine simplification+bugfix on live host code, not chrome. Filed on the board. |
| `2e406933` #504 | New `clip_regions.c`/`clip_state.c`/`editor_bar_announce.h` + `schwung-manager/clip_debug.go`: decode which Move Session-view clip is playing per track and where in it, from the cable-0 LED stream, behind a `clip_state_on` diagnostic toggle | **Not applicable.** This decodes Move's own native **Session-view clip launch** grid (`move_ui_mode`, pad LED channels 9/14) — a surface dAVEBOx does not co-run with; dAVEBOx takes over the pads for its own sequencer and never puts Move in native Session mode while it holds the surface. Diagnostic/telemetry feature (`schwung-manager` debug endpoint) with no dAVEBOx-reachable behavior. |



| Upstream | What | Decision |
|---|---|---|
| `b8ea14c3`, `c4f2e4e5`, `c4e57d24`, `83ecdbf0` | Catalog additions (Forge, Noisemaker, Work/Work In/Overwork, Beat Bank/Groove Bank) | **Skipped** — catalog only. This fork's catalog is not user-facing; see the note below. |
| `82cc1dac`, `120ba662` | Contribution-provenance policy docs | **Skipped** — upstream project governance, no code. |

Those 10 commits touch **no** `src/` or `schwung-manager/` file, so nothing was owed.

### Reviewed 2026-09-05 — v1.1.1 → v1.2.0 (21 real commits)

| Upstream | What | Decision |
|---|---|---|
| `a86d4428` #399 | Preset browser asked for the wrong name key, then latched the blank | **Taken** (cherry-pick) |
| `c145d512` #402 | Relative CC decoded only ±1 — accelerated encoders lost every fast turn | **Taken** (cherry-pick) |
| `0d5d193e` #384 | Tool time estimate never read `processing_ratio` | **Taken** (cherry-pick) |
| `b2c1b744` #394 | Forward-channel Auto asks the module | **Taken** (cherry-pick; Makefile TARGETS kept as the fork's list + `test_forward_channel`) |
| `39f60cbd` #407 | Link Audio: bound the backlog so a module load cannot park Move's audio 85 ms | **Taken** (cherry-pick; same Makefile resolution) |
| `dc73d948` #404 | Two knob multipliers are a MAX; an enum counts detents | **Held** (Josh) — folds into the KNOB FEEL item so one curve is tuned, not two |
| `a6fc6235` #415 | Enum list drew through device globals | **ALREADY HERE — the row was wrong.** ⭑ Corrected 2026-09-10: `src/shared/param_pages/enum_list.mjs` is **byte-identical to upstream** (`git diff upstream/main HEAD --` is empty), `ctx,` forwarded at the `drawMenuList` call with upstream's own comment. The file never diverged; nothing was owed to the library sync. |
| `98b5c3c7` #393, `2ff52653` #387, `51c11134` #389, `ccbe11ac` `57c3d13c` #411, `c315b95d` #385 | CPU monitor, defaults on, metronome, pad_layout/voices, snapshot recall | **Later, as roadmap items** (snapshot recall = board item 18's mechanism) |
| `5b6d4b18` #386, `121a79b6` #397 | Track tap = Stay; long-press Track toggles layers | **Assess first** — gesture surfaces davebox owns |
| `2272a1eb` #392 | Save Stems | **Skipped** — overlaps davebox's export pipeline. ⚠ It also carries `paramPagesPaginate()` / the `paginate` chrome flag, which diffs as "a setting this fork lost". It is not a setting: only upstream's Global Settings passes `paginate: false` (so its list is not chunked at 8); every other screen gets `true`, the controller's default. Nothing to port — checked 2026-09-22. |
| `c8cb169e` #405, `e36e8ab5` #410, `cfb9db55` #414 | drawCell frame, module card, frame_ctx primitives | **Already have** (this fork's own work, merged upstream; #414 to reconcile in the library sync) |
| `949af236` #413, `bfcb2011` #382, `a25af5b8` #417 | Test card, release commits | **Skipped** — no code owed |

> ⚠ The module catalog is fetched from **upstream's** `module-catalog.json` at a hardcoded URL, so
> catalog edits made in this fork do nothing. Shipping a module means a public repo, a release, and
> an upstream PR — not a commit here.

### Reviewed 2026-09-08 — v1.2.0 → v1.3.1

| Upstream | What | Decision |
|---|---|---|
| `45f728b8` | **#444** param contract to 128 KB, and the 1.2 MB frame off the callback stack | **Ported** (`6d704fe3`) — the CONSTANTS only. See the divergence below. |
| `bde219c5` | **#468** `param-slow`: name the key when a param serve eats the frame | **Ported** (`4b6b3032`), wiring adapted. Verified firing on hardware. |
| `b27cd8d4`, `52435f70` | **#464** `default_buses` + **#467** its queued-params fix | **Ported together** (`19005d7e`) — never #464 alone; see below. |
| `f97d5548` | **#466** a bus insert can say what it IS (`display_name` polling) | **PORTED `84845932`** — davebox consumer, scoped to the open bus and refreshed on ENTRY (upstream polls, to drive announcements we do not have). ⚠ Contract-honouring only: NO module implements the key, here or upstream. |
| `acad35ab` | **#472** a widget whose canvas.js failed to load was recorded as loaded | **PORTED (dAVEBOx surface), `feat-custom-widgets`.** The lesson is carried into dAVEBOx's own loader: `ppWidgetsTick` records `ok` separately from which module it tried, and a failed load stops for the VISIT and is re-asked on the next one (`test_custom_widgets.mjs` Test B). The host-side latch it patched is not ported (R2). The card-cache instance of the same defect was fixed earlier, `3cb8b664`. |
| `f7c504be` | **#443** the CC claim key must turn on the display mode | **Ported `01fae0c7`.** Real gap found by the drift check: the shim clears `claim_cc_bits` on the display-close edge without telling JS, so a module's buttons went to Move for the rest of the session. ⚠ Upstream's test also asserts an `enterGlobalSettingsGrid` route this fork does not have — invariant ported, assertion not. |
| `e866597c` | **#438** the copy gesture READS the focus | **Already here** — `liveChildIndex`, `childIndexFromWire`, the notice and the gesture-cancel all present. Drift check only. |
| `55ef3881` | **#440** the grid asked its value cache with the CONCRETE key | **Already here**, cited in `evaluateVisibilityCondition` and using `gridListedKeyFor`. Drift check only. |
| `4c36a239` | **#442** voice-poc declares `focus_press_param` | **No target, verified.** Touches only `src/modules/sound_generators/voice-poc/`, a demo module this fork does not carry. |
| `7b8a83dc` | **#451** choosing a preset left the knobs stepping from the PREVIOUS one | **Ported `b205a95f`.** Both halves: the cached values/knob states are dropped, and a pending knob write is flushed BEFORE the index write. ⚠ Upstream's test does not cover the ordering — extended here. |
| `0c606999` | **#447** stop re-hashing a contract that has not changed | **Ported `d455d04d`.** Memoised on IDENTITY; premise (the controller never mutates the contract in place) verified in this fork rather than inherited. |
| `2aedc2c1` | **#446** two gaps in the module draw contract | **Ported `bb8d85f9`.** A viz GROUP could never carry `extra_keys`; the landing page can now opt into a subtitle. ⚠ This fork builds `g.roles` at TWO sites where upstream touched one — the second needs nothing, checked. |
| `866408b7` | **#420** module draw surfaces: several widgets, a card that sees the page, pages a module owns | **PORTED (dAVEBOx surface) — widgets AND module-owned pages, `feat-custom-widgets`.** ⚠ The first cut ported only the widgets and this row said PORTED anyway: `as_page` canvas pages (MonkSynth's Face) drew a blank band, because the controller returns early when its io has no `drawCanvasPage` and dAVEBOx's `ppIo()` supplied none. **Widgets:** the shared library half was already here; the missing half was a WRITER for the registry. Upstream's lives in the host chain editor (`ensureComponentWidgets`/`tickComponentWidgets`), which a dAVEBOx session never opens, so it is re-done dAVEBOx-side: `ppWidgetsTick` in `ui_sound.mjs` + `engineLoadCanvasOverlay` in `ui_engine.mjs`; nothing in `shared/param_pages` changed and the host chain editor wiring is deliberately NOT ported (R2). Pinned by `test_custom_widgets.mjs` (real gesture, loader-off control) and `test_custom_widgets_bundle.sh` (one registry in the shipped bundle). **Pages:** `ppIo().drawCanvasPage` → `engineCanvasPageDrawer` (`ui_engine.mjs`; resolves `drawPage`, frame-scoped ctx, one strike per visit), sharing ONE `canvas.js` evaluation with the widget loader (`engineCanvasOverlayShared`); pinned by `test_canvas_page.mjs`. ⚠ Device finding: the widgets did not draw under dbxhost either — the loader rewrote the shared prefix only in the LOADER, so dAVEBOx's canonical import of `widget_registry.mjs` loaded a SECOND instance beside the one the grid reads relatively; fixed in `shared_import_resolve.h` (normalizer), pinned by `tests/host/test_shared_import_one_instance.sh`. **The host chain editor is NOT wired** for either surface in this fork (R2). Device check: MonkSynth (Vowel mouth + Face page), Hank. |
| `249d5867` | **#450** "already resolved" asked about the PROCESS, so one widgetless module killed every widget until reboot | **PORTED (dAVEBOx surface), `feat-custom-widgets`.** Unblocked by the #420 port: the resolved-check is keyed on `<slot>:<comp>|<moduleId>`, so a widgetless module settles for itself only, and a swap/removal clears the registry in `runDiscovery` (Test C, incl. the widget module drawing again on another slot). |
| `59400051` | **#445** report a `visible_if` that only exists in chain_params | **Ported `6286503c`**, NARROWED. Upstream matches a level entry with `item.key \|\| item.param`, but the planner's `keyOf()` never reads `.param` (identical in both trees) — so their version silences the warning for a contract that really is broken. Ported as `item.key` only, case pinned. |
| `e3888ab4` | **#421** hand modules their state COMPACT, never the pretty file slice | **Ported `c6340a7a`.** ⚠⚠ Was HALF-ported: `json_compact.h` was present, byte-identical and `#include`d, and **called by nobody**, with both tests missing. Bug was LIVE. ⚠ THREE sites here vs upstream's two (MIDI FX are fork-only) — the ported test found the third. Fork's `state_fits()` guard kept. |
| `f2835420` | **#430** the sampler's preroll trim never ran — the WAV was write-only | **Ported `90ef82a5`.** Live here: `fread` on a `"wb"` stream returns 0, so the copy never moved a byte and the `ftruncate` ran anyway — the count-in was kept and the take's tail cut. Took upstream's extracted, unit-tested helper rather than only the mode, because the arithmetic had never once executed. ⚠ No stems in this fork; the guard pins their ABSENCE so it fails if they arrive. |
| `60df0d23` | **#434** the cell and the editor read ONE wave-format table | **Already fully here** — `wav_format.mjs` byte-identical, both consumers import it, no duplicate table in `shadow_ui.js`, `test_wav_format_readers.sh` green. The survey's "outstanding" note was stale. Our `wav_peaks.mjs` diverges only by the fork's own `wavPeaksHasIo()` export. |

### Divergences taken in this window — each deliberate, each pinned

**#444: we kept OUR fix for the 1.2 MB frame and took only the constants.** Upstream made
`chain_mod_refresh_target_param_cache`'s two buffers file-scope `static`; this fork had already
moved them onto the INSTANCE in `b96b5d0f`. Ours is stronger — a static is shared across all chain
instances, and this fork runs `SHADOW_UI_SLOTS = 8` against upstream's 4 — so porting upstream's
version would have been a silent regression to a shared scratch buffer. That prior fix is also
what makes the raise safe: the buffer grows +64 KB per instance, but it is a member of a `calloc`'d
instance, i.e. **+512 KiB of HEAP, not stack**. `tests/host/test_param_buffers_not_on_stack.sh` is
ported and ADAPTED: it exempts by REGION (struct vs function body), because chain_internal.h is
not declaration-only and a file-wide exemption could hide a real stack frame.

**#464: the seeding needed a BINDING here, and that is a fork-only file.** Upstream seeds
`default_fx` / `default_buses` from `applyComponentSelectionConfirmed`, its own component picker.
davebox — the only UI this fork ships — picks through `applyModulePick` and never reaches it, so
**`default_fx` had shipped here for months without ever firing once** and `default_buses` was inert
on arrival. `globalThis.host_seed_module_defaults` (fork-only) is what both consumers reach;
davebox calls it from its pick. Upstream needs no such binding and should not be offered one.
⚠ Both seeding tests now enumerate WHERE the seeding is called from and additionally read
`davebox/ui/ui_sound.mjs`, because seeding from a restore path would re-create buses the user
deleted on every boot.

**#466: PORTED as davebox's own consumer (`84845932`), with a deliberately different SCOPING.**
Upstream polls the open bus once a second; that poll also drives change-based ANNOUNCEMENTS (key
detection), which this fork does not have. For LABELLING the name only changes when the insert's
module or its `plugin_id` changes — both gestures that leave and re-enter the screen — so davebox
refreshes on ENTRY behind a (slot, bus) latch: ≤ `BUS_FX_SLOTS` reads when the chain screen opens,
zero per tick while it sits, never a sweep of `SLOT_BUSES × BUS_FX_SLOTS` at ~2.9 ms a round trip.

⚠⚠ **It is CONTRACT-HONOURING, not a live fix, and the earlier entry here claimed otherwise.**
**No module implements `display_name` — not one `.so` in this fork's module tree, and not one in
upstream's**, where the key appears only in the two CONSUMERS (`shadow_ui.js`,
`shadow_ui_buses.mjs`). That includes `clap`, which IS the Airwindows module (`abbrev: "AW"`, 500+
plugins via `plugin_id`) and the exact case the gap was written about. So four Airwindows inserts
still label identically, and closing that needs **clap to SERVE the key** — upstream's module, so a
PR there rather than a fork change ([[schwung-only-what-we-originated]]). Filed on the board.

**`SLOT_BUSES = 8` against upstream's 4.** Pre-existing, restated here because `default_buses`
makes it module-visible: a module may declare more buses on this fork, and the seeding loop simply
stops at the host's cap. Documented in `MODULES.md` for authors targeting both.
⚠ *Corrected 2026-10-22:* `upstream/main` defines `SLOT_BUSES 8` too (`chain_internal.h`,
`bus_model.mjs`), so there is no divergence here, and the `MODULES.md` note was removed.

### Reviewed 2026-09-10 — v1.3.1 → v1.4.0 (10 commits)

| Upstream | What | Decision |
|---|---|---|
| `8e1d99f4` #483, `81692c66` #477 | Release 1.4.0; forge `min_host_version` bump | **Skipped** — no code owed. |
| `bea4ee3c` #480, `8f482522` #478, `d48a693f` #459, `ecc0ce9d` #471 | Catalog: MonkSynth, Pixel Walkers, Overwork Mix, Maze Voice | **Skipped** — catalog only, and this fork's catalog is not user-facing (see the note in the 1.2.0 window). |
| `71d0be92` #475 | Disable USB-C output persistence | **NOT APPLICABLE, verified.** Upstream's saved USB-C Main Out state could replay at boot and mute the built-in speaker; their fix rips the feature out (348 deletions). We never took it — `usbc_out_persist` has **0 hits** in `src/`. ⚠ Positive control run: `shadow_resample.c` IS present and DOES carry neighbouring `usb-c` handling (`:247`), so the zero is a real absence and not a probe that could not fire. |
| `abfe4ec0` #476 | `pad_block` could outlive the component UI that raised it | **PORTED `409c70ff`**, adapted (upstream's `test_pad_block_lifecycle.sh` filename not taken). Merged via `fix-476-pad-block-stranding` → `b1b68b72`. |
| `d3217ee2` #479 | **Spkr EQ setting — Auto / Off / On** | **DEFERRED (Josh, 2026-09-10): _"we may need it later but i don't want to mess with it now."_** Not skipped — absent and undecided. What it is: the shim emulates Move's `MoveSpeakerEnhancer` gated on the headphone jack and biased hard toward OFF, because a stray CC 115 "speaker" with headphones in is the hollow-audio bug. A device whose XMOS insists on "speaker" with a jack in cannot silence the EQ; one that never settles on speaker never gets it. `#479` adds the escape. ⚠ **Two reasons it is not a casual port:** it APPENDS `speaker_eq_mode` to `shadow_control_t`, and that struct's `sizeof` is a contract between two binaries; and its surface is Global Settings → Audio, whose dAVEBOx equivalent is `davebox/ui/ui_menu.mjs`, not a host settings row. |
| `897ceea4` #482 | **Boot-target registration through Schwung Manager** | **Not ported; the RISK is the reason to read it, not the feature.** 6,475 lines across 29 files, but **zero `src/`** — it is all `schwung-manager/` Go (`boot_registry.go`, `boot_reconcile.go`, `platforms.go`, `boot_target.go`, the Boot and Platforms pages) plus docs. On its own it is the browser-side registration UI for the selector `#423` shipped. See the `#423` row in the backfill below: that is the item with teeth for dAVEBOx SA. **One hunk ported 2026-12-18:** `installSubdirs` (`payload_paths.go`) — the manager now finds a module installed under `modules/utilities/` or `modules/other/` (its panel, assets and name), as `moduleCategoryDirs`; `payload_paths_test.go` adapted (this manager has no installer). |

### Backfill 2026-09-10 — the 33 commits the 1.3.0 survey never listed

⚠ The 1.2.0 → 1.3.1 window is **52 commits**; the table above carried 19. These are the rest.
Two carry real consequences (`#423`, `#424`); most were already here, taken silently during the
buses and param-pages work without ever getting a row.

**Docs, catalog and release commits — no action beyond being written down:**
`546cd953` #462, `28849c96` #448, `027021fd` #454 (docs); `7995808b` #458, `88dfcca1` #456,
`70c95aec` #452 (catalog); `8d714811` #470 and `aa4d8f33` #473 (the 1.3.0 and 1.3.1 release
commits — version bumps and changelog, no code).

| Upstream | What | Decision |
|---|---|---|
| `5dadcf38` **#423** | **Boot selector: chainload Schwung, stock Move, or a third-party target** | ✅ **RESOLVED 2026-09-12 — DELIBERATELY NOT PORTED; we CONSUME it instead, and dAVEBOx now ships as a registered target (merged `2b72483c`).** The selector ships with STOCK Schwung ≥ 1.3.0 and SA already requires a stock install beside it, so porting 3,455 lines would duplicate machinery we can simply use. What we wrote is `standalone/boot-target/{boot.json,entry.sh}` plus an install step — dAVEBOx appears in the picker by name, the Tools door is untouched, and the install never writes `boot-targets/default` so a reboot still returns to stock. ⚠⚠ The hard-won part is the EXIT: at boot, `MoveLauncher` SUPERVISES our pid, so ending the session at all reads as "Move crashed" whatever the exit code — the launcher must `exec` onward (to stock `schwung-entry.sh`) rather than exit, and must never sweep `MoveLauncher`/`Move` or pause the unit. → [[movelauncher-supervises-our-pid]], `standalone/README.md` "Two doors". **The original survey note is kept below because its reasoning still stands.** 🔴 **Was: NOT PORTED, AND NEVER SURVEYED — the miss this backfill exists for.** 3,455 lines, 29 files, squarely in `src/`. Upstream main carries `src/boot-select.c`, `src/host/boot_select_core.c/.h`, `src/host/boot_target_lib.sh`, `src/schwung-entry.sh`; **this fork has none of them**, and our `src/shim-entrypoint.sh` diverges from theirs by 58/66 lines. What it does: `/opt/move/Move` becomes a thin Schwung-owned entrypoint that shows `Loading <name> — press Back to change` for ~2s, then execs a registered target; a third party drops `/data/UserData/boot-targets/<id>/boot.json` plus an entry script and appears in the picker. ⭐ **Why it matters to dAVEBOx SA:** this is our launcher's problem, solved upstream by a different mechanism — SA is reached today by booting stock, opening Tools, and relaunching Move under `dbx-host`. ✅ **NOT a collision — checked, 2026-09-10.** An earlier draft of this row claimed one; the code refutes it. The selector's contract forbids a platform from rewriting `/opt/move/Move`, `/usr/lib/schwung-shim.so` and `/etc/ld.so.preload` ("will be silently reverted, or will fight heal, which is worse"). **`standalone/` rewrites none of them** — it launches with `env LD_PRELOAD=davebox-shim.so /opt/move/MoveOriginal` (`launch.sh:433`), i.e. OUR shim over stock's untouched original. Grep for those three paths across `standalone/` returns only prose in `README.md` and the launcher's own `LD_PRELOAD` line. ⭐ **The dependency #423 would actually retire is a different and worse one**, already documented at `launch.sh:6-30`: dAVEBOx SA is invoked by **stock's** `launch-standalone.sh`, which lives in a tree we do not control and whose behaviour has **flipped twice silently** (pre-kill → no pre-kill → pre-kill again at v1.0.0, taking the `pidof` guard with it) — each flip a live breakage. A published `boot.json` + `entry.sh` contract replaces that with something upstream cannot change under us. → [[stock-tree-is-not-ours-own-what-we-run]] |
| `f60bf2c5` **#424** | Retire Updates, Module Store and the File Browser toggle; add the Web Manager QR screen | **NOT PORTED — and the evidence is content, not a filename.** `filebrowser_enabled` is still a row in `src/shared/settings-schema.json:42`, and the 33 MB `libs/filebrowser/filebrowser` binary is still shipped and still built. Upstream deleted both. ⚠ Its surface is Global Settings, so under the gate at the top of this file the dAVEBOx question is `ui_menu.mjs`, not the host grid — but the **payload weight and the dead settings row are ours either way**. Worth sizing. |
| `bde51a56` #455 | Restore hardware `audio_in` for both overtake roles, not only the generator | **ATTEMPTED AND DELIBERATELY REVERTED 2026-09-09; PARKED.** Upstream's fix is a pure hoist within ONE function; this fork splits the two roles across two functions on two paths — generator in `shadow_inprocess_render_to_buffer()` (`schwung_shim.c:8885`), FX `process_block` in `shadow_inprocess_mix_from_buffer()` (`:5892`). Hoisting inside `render_to_buffer` reaches only the role that already worked. Needs the per-frame ORDER of those two calls established, and the restore placed where both see fresh data without paying the `AUDIO_BUFFER_SIZE` memcpy twice a frame. |
| `06c9d24a` #457 | `audio_in` restore stands down while the resample bridge is applying | **Blocked on #455** — the follow-up to a fix this fork does not carry. `src/host/audio_in_restore.h` absent, verified as a FILE (the header is upstream-only, not a fork rename: no equivalent guard exists on either of our two paths). |
| `30c73aeb`, `953f97e5` | `schwung-heal` installs and resolves a **standalone tool's** staged helper | ✅ **CORRECTED 2026-09-12 — "not ported" was the wrong frame: THESE ARE OURS.** They are our own PR schwung#419 (`standalone-heal`), merged upstream and shipped in stock 1.3.0 — so they belong in STOCK's tree, run there as root, and we DEPEND on them rather than porting them. `launch.sh` already relies on it: its not-blessed branch refuses with "this stock Schwung cannot bless the helper (predates schwung#419)". This is what makes the boot target work at all — at boot the selector runs stock's `schwung-heal` before exec-ing any target, so `davebox-heal` is blessed by the time our entry runs, with no prior session to have re-blessed it. **Was (misleading): NOT PORTED — read before the next `install-sa.sh` change.** `src/host/heal_tool_id.h` absent; `src/schwung-heal.c` carries no tool-id resolution. ⭐ Directly adjacent to a known SA trap: a stock install strips setuid from `davebox-heal` ([[stock-install-unblesses-davebox-heal.md]]). Upstream now has heal do this staging for a tool the way it does for itself. Pairs with `#423`/`#482`. |
| `2f92abdc` #431, `6604d861` #439 + `5d22a68e` | `install.sh`: a payload older than the selector is a DOWNGRADE, not a corrupt tarball; tolerate a missing preselector boot default | **Still no target, and the reason has CHANGED — re-checked 2026-09-12.** It was "revisit when #423 is ported"; #423 is now CONSUMED rather than ported (see its row), so these never gain a target here: they are logic for **stock's** `scripts/install.sh` handling **its own** selector payloads, and we ship no selector. ⓘ Our equivalent concern is handled instead by `install-boot-target.sh`, which skips cleanly when `/data/UserData/boot-targets/` is absent (stock < 1.3.0). |
| `9b58ea40` #460 | Module dependencies, and modules declaring the FX behind them | ✅ **RESOLVED 2026-09-10 — SPLIT VERDICT.** Its `shadow_ui.js` half is **already here**: `moduleDefaultFx`, reading `capabilities.default_fx` off the module metadata, lives at `shadow_ui.js:3577` (it arrived with the #463/#464 work). What is absent is the **`schwung-manager` half** — module dependencies in the WEB MODULE STORE. **Skipped:** that is the browser install UI, and this fork's catalog is fetched from UPSTREAM's `module-catalog.json` at a hardcoded URL, so it is not a surface we own. Not dAVEBOx work. |
| `f5d42aa1` #449 | Step + volume knob is a VELOCITY edit, and the volume scanner read it | 🔴 **RESOLVED 2026-09-10 — ABSENT, AND THE BUG IS LIVE. PORT IT.** Move's per-step velocity edit draws a velocity overlay in the SAME ROWS as the master volume bar, so the pixel scanner reads it as a volume bar and drags mailbox gain down with the velocity. ⭐ **Half the gate is already here and the other half is not**: `schwung_shim.c:6005` reads `shadow_volume_knob_touched && shadow_held_track < 0 && shadow_pads_held == 0` — the PADS-held term exists, the STEPS-held term (`shadow_steps_held_mask`, notes 16-31) does not. ⚠ Take upstream's MASK, not a counter: `midi_monitor()` only processes a MIDI_IN slot whose first four bytes CHANGED, and events shift between slots, so the same note-on can be seen twice — a counter drifts and a drifted counter latches the scanner off forever. ⓘ Reachable in CO-RUN ONLY, where Move's own editor owns the steps; in dAVEBOx's sequencer the steps and Shift+Volume are dAVEBOx's own. ⏸ **NOT PORTED — Josh, 2026-09-10: "davebox doesn't rely on moves native sequencer."** He is right: the gesture is Move's native per-step velocity edit, so dAVEBOx's own mode cannot produce it and the only exposure is a compatibility mode. Recorded, deliberately unported. Revisit only if co-run becomes something users live in. |
| `4c874ad4` #432, `b5aacd68` #436, + the `mod:tick` half of `63f5105c` #213 | Idle slots keep their LFO/MIDI timers; a MIDI FX note wakes the parked slot | ✅ **PORTED 2026-09-12** (`fix-idle-slot-midi-wake`). PLUMBING, so the screen gate does not apply: no dAVEBOx surface, this is the audio engine under every track that uses a chain slot. ⚠⚠ **THE 09-10 ROW WAS INCOMPLETE, and the gap would have made a literal port inert: #432/#436 hang the wake off a silent-frame `mod:tick` that came from `63f5105c` #213 — which THIS LEDGER HAD NO ROW FOR AT ALL.** Without it, `lfo_tick` and `v2_tick_midi_fx` are called from `render_block` and nowhere else, so on a parked slot the MIDI FX timers never ran and there was nothing to report. That also means we carried #213's OTHER live bug: an idle slot's LFOs advanced only on the 1-in-172 probe (~172x too slow, in visible steps) and resumed from a STALE PHASE at note-on — an audio bug, not a display one. Both fixed together. ⓵ Three fork adaptations: `mod:tick` goes ABOVE this fork's unconditional `snprintf` debug log at the top of `v2_set_param` (SPI callback, every silent frame); `lfo_tick` is static and defined ~1600 lines below its new caller so it needed a forward declaration; and `shadow_chain_take_midi_tick_wake` is NULL-checked because install-sa does not deploy the chain dsp.so, so this host can run against STOCK's, which does not export it. ⓶ `test_chain_host_file_split.sh`'s exported-symbol pin FIRED and the symbol was added with its argument. **Not yet on hardware.** |
| `63f5105c` #213 (the rest of it) | "Fix the laggy knob grid" — a multi-part commit: param-read tallying, the UI-loop rate fix, the modulation dot, glyph clipping | ⚠ **UNVERIFIED — needs the diff read, and it is a LEDGER GAP found 2026-09-12.** It had NO row despite the 09-10 pass's rule that every commit between the watermark and `upstream/main` gets one; found only because #432 turned out to depend on it. Its `mod:tick` half is now PORTED (row above). The remaining pieces are unassessed. → [[survey-windows-leave-seams]] |
| `d53f10f1` #428 | Wave editor reads 24-bit WAV and AIFF | **ALREADY HERE, via the shared table.** `shadow_ui.js:236` imports `wav_format.mjs`, which handles `pcm24le`/`pcm24be`, `WAVE_FORMAT_EXTENSIBLE` (0xFFFE — how ffmpeg and sox write every 24-bit WAV) and signed 8-bit AIFF. Arrived with `#434`, which the window above already records as fully present. |
| `382deb5b` #441 | The `extra_keys` cap the docs promised, from one constant | **ALREADY HERE.** `page_plan.mjs:23` imports `MAX_DECLARED_EXTRA_KEYS` from `viz.mjs` and applies it at `:476`. |
| `4fc36731` #425, `891982ce` #435 | A module may claim buttons (`claims_ccs`, `claims_edit_ccs`); a held button survives the display close | **ALREADY HERE.** Both markers present across 4 and 8 files; `tests/host/test_claims_ccs.sh` present. `#443` in the window above is the later fix ON this feature, and was ported — it could not have been if the feature were missing. |
| `856ec1b2` #426 | A module may be told about live pad presses (`child_press_param`) | **ALREADY HERE** — marker across 9 files including `page_input.mjs`, `voices.mjs`, `child_key.mjs`. |
| `1d663c7d` #427 | `visible_if` resolved against the list editor's slot, and failed open on the grid | **ALREADY HERE** — `tests/host/test_grid_visible_if_context.sh` present. `#440` above (the concrete-key fix on the same path) is recorded as already here for the same reason. |
| `e7bcd159` #429 | Hold Copy or Delete, then pick an instance — copy, clear and undo for child levels | **ALREADY HERE** — `tests/host/test_child_copy_gesture.sh` present. `#438` above (the copy gesture reading the focus) is its follow-up and is recorded as present. |
| `0006840f` #422 | Enum peek: a LIST never peeks, and 700 ms was shorter than the header | ✅ **ALREADY HERE — BOTH HALVES, verified 2026-09-10.** The timing: `ENUM_PEEK_MS = 1500` (`page_controller.mjs:383`) against `TURN_CLAIM_MS = 1200` (`:356`), i.e. the peek outlives the header's claim, which is the rule the commit establishes. The LIST guard: `s.layout !== LAYOUT_LIST` leads the peek condition at `:3457`. ⚠ **One drift found while checking**: `davebox/ui/ui_movy.mjs:2785` keeps `MV_ENUM_PEEK_MS = 700` with a comment claiming it is "upstream's ENUM_PEEK_MS, carried verbatim so the two surfaces cannot drift" — they have drifted, 700 vs 1500. It is DORMANT (its own note says the peek is off unless a caller opts in, and no davebox caller does), so nothing is wrong on screen; the constant and its comment are the stale part. |
| `c4b27647` #433 | Let custom pages read hidden canvas state | ✅ **ALREADY HERE, verified 2026-09-10.** `declaredCanvasExtraKeys(p)` feeds `extraKeys` into the plan (`page_plan.mjs:470`, `:504`) and they join the staggered read rotation rather than the draw path — which is the commit's whole point. ⓘ Now reachable for custom CELLS since the #420 port (`feat-custom-widgets`).|
| `8ebcbe66` #463 | `default_fx` can name a factory PRESET, not only params | **Unverified — and probably moot.** `default_fx` is handled in `shadow_ui.js` (`:3577`), but ⚠⚠ `ui_sound.mjs` records that `default_fx` "had shipped in this fork for months and never logged a single line, because nothing reached the hook — the host seeds them from its OWN component picker, which this UI never uses." Extending a hook dAVEBOx never reaches is the exact failure the gate at the top of this file exists to stop. **Do not port without first answering which dAVEBOx screen seeds an FX chain.** |
| `523205ba` #461 | Unbundle `velocity_scale`, stop shipping `voice-poc` | **PARTIALLY here, by accident.** `voice-poc` is absent (never carried — which is why `#442` above is "no target, verified"); `src/modules/midi_fx/velocity_scale/` is **still shipped here**. Upstream moved it to the catalog. Ours to decide: unbundling it is payload weight, and this fork's catalog is not user-facing, so a user who loses the bundled copy has no route to get it back. **Recommend: keep it bundled, deliberately** — and this row is that decision being written down. |

### Also resolved in this pass — items the board carried as open

- **`#350` Move's selected track follows a track long-press slot switch** (`ee07f870`) —
  **NO TARGET, verified.** It fixes a divergence between the shadow UI's slot and MOVE's selected
  track after a Track long-press, which with a HiJack kit leaves the editor showing one module
  while the pads play another; the fix injects a synthetic release/press/release tap and swallows
  the user's real release. **This fork has no track long-press at all** — `track_longpress_fired`,
  `track_swallow_release` and `LONG_PRESS_ACTIVE()` all have zero hits in `src/schwung_shim.c`;
  the macro went in upstream's `40d223b4` and the leftover call was the undefined-symbol bug this
  fork already closed. dAVEBOx owns the Track buttons for its own gestures. Nothing is owed.
- **`#372` module help is a jog from its knobs** (`bee45c58`) — ✅ **PORTED for dAVEBOx
  (2026-09-22)**: the Module Help row on dAVEBOx's own Module page and dAVEBOx's own viewer
  (`ui_sound.mjs` `openModuleHelp`/`renderHelp`, `ui_engine.mjs` `engineModuleHelp`), drawn with
  the kit list (`drawKitList` gained `start`/`labelInset`/`rightInset`) rather than
  `scrollable_text.mjs`, at upstream's 124px line budget. `tests/host/test_module_help_shape.sh`
  taken from `866408b73`; this fork's file-browser and song-mode help were rewrapped to pass it
  (our wording kept — upstream's song-mode rewrite documents stems this fork does not have).
  ⚠ 2026-09-24: those modules and the test were REMOVED — SA runs stock's copies, so this tree
  ships no help.json and the test had nothing left to measure.
  NOT taken: the shared `drawScrollbar` half (the kit list already owns one rail) — ⚠ 2026-12-18:
  `drawScrollbar` is now EXPORTED (upstream's code, ctx-aware) so a module importing it links, but
  this fork's own lists and `scrollable_text` still draw arrows at their own 10px pitch, and the
  `visibleLinesFor` export measures at that pitch — and the
  earlier note's "dAVEBOx itself among them" / stock-tree fix — dAVEBOx has no slot modules of
  its own and is an overtake. Original note: **WORTH TAKING; Josh, 2026-09-10:
  _"if this is about allowing modules to display a help menu in the module editor UI then we
  should include it."_ It is exactly that.** A conditional **Module Help** row on the Module page
  at the end of a component's knob grid, above Swap and Remove — appearing only when the module
  ships a `help.json` with topics, because a row that opens an empty viewer teaches that the
  feature is broken. ⭐ **dAVEBOx already has that page**: `ui_sound.mjs`'s `trailingMenus()`
  returns a `Module` page carrying Swap Module / Remove Module, on Move buses and session buses
  alike. The Help row goes above those two, in a list dAVEBOx already builds. **Two things it
  needs that are not free:** (1) upstream's viewer is hosted by Global Settings, a screen dAVEBOx
  never opens — dAVEBOx needs its own, which is `scrollable_text.mjs` (present) plus a return
  pair; (2) content — 17 of 86 installed modules ship no `help.json`, **dAVEBOx itself among
  them**, so the row would condition itself away on our own module until we write it.
  ⭑ **Its shared-primitive half is worth taking on its own merits**, independent of the help door:
  `#372` exports `drawScrollbar` so text and rows get one bar, and kills a rogue
  `LINE_HEIGHT = 10` in `scrollable_text.mjs` that was throwing away a line of help per screen.
  This fork still has the split it fixes — **three** separate `LIST_LINE_HEIGHT = 9` declarations,
  in `chain_ui_views.mjs:13`, `list_geometry.mjs:142` and `menu_layout.mjs:21`.
- **`#420` module draw surfaces / `#450` / `#472`** — ✅ **PORTED for dAVEBOx** (`feat-custom-
  widgets`, 2026-09-15). This note used to record that `registerOverlayWidgets` had zero callers,
  so every module wanting a custom cell (MonkSynth's mouth, Hank's waves) drew plain dials in
  dAVEBOx's editor. The registry is now filled by dAVEBOx's module editor itself, and module-owned
  pages (`as_page`) draw there too — see the rows above. The host chain editor is not wired.

## Module buses (#453) — ported, with three named divergences

Piece 1 (the module-facing half) is in as of 2026-09-08. The contract a module speaks is
IDENTICAL to upstream's, deliberately: `split_voices`, `move_plugin_render_split`, `bus<N>:` keys,
`default_buses`. A module written for either host runs on both.

This fork differs in three host-internal ways, none visible to a module, all pinned by tests:
`BUS_FX_SLOTS` separate from `MAX_AUDIO_FX`; `chain_drain_sends` taking int32 accumulators and a
float gain; and ONE producer of a bus send key rather than upstream's two. Full reasoning in
[`MODULE_BUSES.md`](MODULE_BUSES.md).

`default_buses` (#464, with #466/#467) landed 2026-09-08 — see the window above for its
divergences. Pieces 2 (send-FX chain editing) and 3 (the async FX load ring) are NOT ported.

## Corrections to our own PRs (2026-09-24)

Charles corrected several of this fork's upstream PRs on the way in. Every correction to a PR
merged through 2026-09-23 was checked against this tree by reading the code, not by a marker grep.
The watermark did not move for this; the rest of the window was reviewed on 2026-09-27 (see
that window).

| Upstream | Correction | Decision |
|---|---|---|
| `90cbe206` on #426 | `pad_observe` restated every tick; press predicate moved to `page_input.mjs` | **Already here** — `reconcilePadObserve` in `src/shared/param_pages/binding_movy.mjs` calls `host_pad_observe` every tick with no mirror. |
| `60df0d23` #434, follow-up to #428 | One wave-format table for the cell and the editor | **Already here** (row above). |
| `#438`, follow-up to #429 | Copy gesture reads the focus itself; no partial paste; notice survives release | **Already here** (row above). |
| `ba6803c2` on #465 | `replanNow()` null-hierarchy guard; `replanOwed` cleared at every fresh plan; the test stops claiming 112 passes | **Ported** 2026-09-24. The guards are untested, as upstream: a swap test cannot tell them apart, because the first tick after any load re-plans on its incoming gate reads. |
| `07857f6e` on #533 | The gate lane reads a per-pad gate for the pad on screen (`gateWireKey`), not as its bare template; `dropChildLevelCache` drops per-instance gates; `validate_contract` accepts `key`/`param_key` | **Ported** 2026-09-24. The upstream NEIGHBOUR LANE note was already in this file, so it was not added twice. dAVEBOx surface: the module editor (`ui_sound.mjs`) on a module whose pages change per pad. |
| `27bccd08` #534, follow-up to #520 | `ctx.close()` records a wish; page `state` reaches `drawPage`; page hook ctx gets the dive's methods | **Two of three ported to dAVEBOx's own canvas-page host** (`davebox/ui/ui_engine.mjs`): `state` reaches `drawPage`, and the hook ctx has `getValue`/`setValue`/`measureText`/`shiftHeld`/`random`. Pinned by `davebox/tests/js/test_canvas_page_door.mjs`. `close()` already recorded the wish here. The `shadow_ui.js` half is the host's own canvas view, which dAVEBOx never opens, so it is **not taken**. |

## Canvas contract (#520) — ported while the PR is open

Ported 2026-09-17 from charlesvestal/schwung#520 (open, 11 commits) so both hosts carry ONE shape.
The fork's own `canvas_takes_click` and contextual-Back/Shift+Back experiments were reverted first;
`enterable` + `handleBack` supersede both.

- **Taken:** `enterable`, `handleBack` (true = went up a level), `ctx.close()`, `wantsPads`,
  `ctx.shiftHeld()`, `ctx.measureText()`, `show_footer: false`, the unconditional Shift+jog escape
  hatch, and the one-strike hook primitive (a throw answers a sentinel, never a value).
- **dAVEBOx surface:** `davebox/ui/ui_canvas.mjs` (`VIEW_CANVAS`), reached from `openParamEditor`
  when a `type: "canvas"` param is dived into. ⚠ The escape hatch is keyed on the host's
  `VIEWS.CANVAS`, which dAVEBOx never enters, so it needs its own dAVEBOx copy —
  `tests/host/test_canvas_escape_hatch_both_surfaces.sh` pins both.
- **NOT taken:** the draw-path ctx split (`DRAW_PATH_HOOKS` / `canvasHookCtx`, which strips param
  accessors from `draw`/`tick`). An unrelated read-cost change; it belongs to a proper upstream
  sync, and its test was left out rather than shipped failing.
- **Deliberately absent from the host:** host-drawn footer hints, a `canGoUp` hook, and a published
  device font. Each was built and reverted; a module carries its own font and draws its own chrome.
  `test_canvas_enterable.sh` pins the absence of a typeface on the ctx.

- **The page half, ported 2026-09-22** (`e5c9cf46` + the `ctx.close` handling from `f9cf09e8`): an
  `as_page` canvas declaring `enterable` is a DOOR — click enters, the jog and click go to the
  module as CC 14 / CC 3, Back is offered to its `handleBack` first, `ctx.close()` leaves. Shared
  code taken verbatim (`page_controller.mjs`, `page_plan.mjs`, `tests/host/test_canvas_page_door.sh`);
  the **dAVEBOx surface** is the module editor's io (`ppIo().canvasPageHook` →
  `engineCanvasPageHook`, `davebox/ui/ui_engine.mjs`), pinned by the gesture test
  `davebox/tests/js/test_canvas_page_door.mjs`. Needed by DR32's Resample page.

**#520 merged 2026-09-23** (`5a294bf0`), with the same 11 commits this port took plus a merge of
`main` (#530's live values, not ours). Charles's review fixes arrived separately as **#534**
(`27bccd08`) — see "Corrections to our own PRs" below for what of it applies here.

## Insert FX reorder (`da427483`, `f8e98c1f`, `53df334e`) — ported, reshaped for four fixed positions

Ported 2026-09-22. Upstream renumbers a chain section by PERMUTING its per-position arrays (no
module reloads, so a reverb keeps its tail) — `chain_permute.h` taken verbatim; the verb is
upstream's spelling, `fx:move` = `"<from>><to>"`, 1-based.

- **Taken:** `src/host/chain_permute.h` and its test; the permute-don't-reload design; owned
  buffers rotated, never zeroed (`fx_params` / `fx_ui_hierarchy` moved out of line to make that
  cheap — `chain_alloc_position_storage`).
- **Reshaped:** this chain has FOUR FIXED positions with holes allowed (`fx_count` is a high-water
  mark), not upstream's compact variable-length list. So `chain_reorder.c` is ours: audio FX only,
  move only (no insert/remove verbs), and **a move never crosses an empty position** — the slot save
  compacts, so a hole would not survive a reload. The shim refuses such a move with an answer
  (`chain_move_check.h`), and refuses while the render pool still has a lane in the chain.
  Since 2026-10-22 the save writes each insert's `"slot"` and the patch load puts it back there
  (`chain_patch.c`, `v2_load_audio_fx_at`), so a hole now DOES survive a reload; the refusal is
  kept as it was. Upstream has no holes (a compact list), so this is not one to offer.
- **Added here:** the same verb on the master, send and Move FX buses (`bus_fx_move.h`, with the
  master's LFO targets retargeted); a snapshot recall that finds the saved modules in another order
  moves them back before restoring state (`planReorders`, `shared/snapshot.mjs`) and reports the
  moves (`moved`) so the caller's own references follow.
- **dAVEBOx surface:** Move Up / Move Down rows under the loaded module in the FX browser
  (`openBrowse` → `browseMoveRows`, `davebox/ui/ui_sound.mjs`) — upstream's Move Left / Right rows,
  vertical. Automation, macro legs and the loaded-preset record follow a move
  (`chainFxMove` / `busFxMove`). `davebox/tests/js/test_fx_move_rows.mjs` performs the gesture.
- **NOT taken:** upstream's Shift+jog reorder gesture and its MIDI-FX section moves.

## Web mirror (#560) — ported ahead of the watermark (2026-09-29)

**Surface:** a browser page, `move.local:7700/mirror`, from the manager's "Mirror" nav link —
not an OLED screen. Opening it turns Mirror Display on for the session (this fork's `mirrorOn`
wrapper in `schwung-manager/main.go`, which upstream does not have). No dAVEBOx menu row.

| upstream | what | here |
|---|---|---|
| `da7f4bf1` #560 | `/mirror` draws the whole device under the screen (every LED, held controls); one `/stream-auto?v=2` stream carries frames, `surface`, `e16`, `hb`; per-client queue, evict-oldest, self-reconnecting page | **Ported.** `mirror.html` byte-identical to upstream's (its E16 code is inert here). `display_server.c` taken whole with `e16_mirror_shm.h`, so it stays upstream's file; nothing here creates the E16 segment. The three SHM names (`surface-live`, `e16-live`, `display-live`) are composed from `SCHWUNG_SHM_PREFIX`. Shim: `surface_live_scan_out` is the last statement of `shim_pre_transfer`, `surface_live_scan_in` the first of `shim_post_transfer` (this fork has no `xmos_log_slots` PREEND anchor). `test_display_server_streams.sh` fails on a missing python3 rather than skipping. Added here: `test_mirror_real_path.sh` (decoder → SHM → real server → page offsets, end to end), `test_surface_live_call_sites.sh` (hook placement + RT hazards), `mirror_test.go`. |
| `08f8b387` #565 | The device's sound on the stream (`audio_live_shm.h`, `event: pcm`), recorded with the video | **Ported 2026-10-08**, as upstream's current state: the commit plus #572's lap handling (`audio_live_lapped`, the hidden-tab queue cap) and #580's status text. Shim hunks identical to upstream's: the full mix pushes `unity_view` right after the capture snapshot; the fast path un-scales the mailbox by a smoothed 1/`shadow_master_volume` (the session's stored master volume is that same variable, so no second scale applies). Differences: the ring's name is composed from `SCHWUNG_SHM_PREFIX`; the page starts its AudioContext differently (built once, asked to resume on every gesture, `pcm` requested when it reports running — upstream awaits one `resume()` made from `pointerdown`, which is not an activation on iOS and never settles there, so Unmute stayed dead; upstream has the same fault and this could be offered back); the page keeps this fork's fingers overlay, whose input tracking runs inside the delayed visual update so fingers line up with the sound; `docs/DIAGNOSTICS.md` does not exist here (notes are in `HOST_REFERENCE.md`); its `scripts/install.sh` hunk is N/A. Reach: the `/mirror` page a session serves. A session always takes the full-mix path, so the fast-path hunk is carried but not exercised. |
| — (fork addition, 2026-10-13) | Narration: the mirror page records a microphone on the COMPUTER (`getUserMedia`, a device list) into the video | **Ours, not upstream's.** `mirror.html` is therefore NO LONGER byte-identical to upstream (the Mic list, level and meter; a future pull needs a hand merge). `schwung-manager` gained an https listener for the mirror routes only (`mirror_tls.go`, `-mirror-tls-port`, self-made certificate), because a browser gives a microphone only to a secure page. `display_server.c` and the shim are untouched. Generic — no module named — so it can be offered upstream. |

## Keep-list — paths this fork owns

Divergence is concentrated, and these are the files where an upstream change is most likely to
collide and most deserving of a careful read before taking:

| Path | Δ vs upstream | Why it diverges |
|---|---|---|
| `src/shadow/shadow_ui.js` | ~3.1k lines | Canvas contract (#520 port), edit-CC claims, Module Level row, Send/Move FX pickers, optional-readback normalization |
| `src/schwung_shim.c` | ~1.3k | Module-level render paths, edit-CC forwarding, `claims_edit_ccs`, remote-UI push |
| `src/host/shadow_chain_mgmt.c` + `.h` | ~890 | 4 FX blocks per slot, Send FX buses |
| `src/modules/chain/dsp/chain_patch.c`, `chain_host.c` | ~750 | fx3/fx4 routing and patch parse |
| `src/shadow/shadow_ui.c`, `src/host/shadow_constants.h` | ~570 | Fork-only JS bindings, SHM struct fields |
| `standalone/`, `davebox/` | all of it | Fork-only by construction — no upstream counterpart exists |
| `src/host/shadow_param_lane.h`, `src/host/shadow_param_lane_policy.h` | new (branch `param-transport`) | The param-transport write lane + its eligibility classifier — no upstream equivalent |
| `tests/host/test_shadow_param_lane.c`, `tests/host/test_param_lane_policy.c`, `tests/host/test_param_apply_set_dispatch.sh`, `tests/host/test_param_lane_wiring.sh` | new (branch `param-transport`) | Unit + structural pins for the lane and the one-dispatcher invariant |
| `src/host/render_pool.h` | new (2026-09-15) | The fork-join render pool under the per-slot chain render (`shadow_inprocess_render_to_buffer` restructured around it; `slot:parallel`, `master_fx:render_lanes`) — no upstream equivalent |
| `tests/host/test_render_pool.c`, `tests/host/test_render_pool_wiring.sh` | new (2026-09-15) | The pool's unit (plan, round, bail) and the structural pin on how the shim uses it |

## Still worth offering upstream

Not a carrying obligation — just the list of changes written generically enough to land upstream,
so the option stays visible.

| Change | In this tree | Upstream status |
|---|---|---|
| Send FX buses + generic FX-bus picker | `0d6402b6` (the Send FX half only) | **PR #121 OPEN**, parked on review time |
| Remote UI v2 — off-thread snapshots, lossless edits, server push | `c29abdf7` + the 7-commit push series | **PR #180 OPEN** |
| Let a module claim Undo/Copy/Delete (`claims_edit_ccs`) + its tests | `883b5f1e`, `df03a19c` | Not submitted. Supersedes upstream #154, which #175 reverted |
| Treat an empty param readback as absent, not as a value | `16368a97` | Not submitted |
| Text-entry function keys no longer overlap the last characters | `02e5ac2d` | Not submitted |
| One-dispatcher param SET extraction (`shadow_param_apply_set`) + the variable-length param write lane | branch `param-transport` | Not submitted — generic host change, no module named; fixes a real two-dispatcher class of bug (see the 09-05 lesson in `docs/HOST_REFERENCE.md`) |
| Module code is never unmapped: every loader opens with `MODULE_DLOPEN_FLAGS` (`RTLD_NODELETE`), so a module thread that outlives `destroy_instance` cannot resume in unloaded pages (`src/host/module_dlopen.h`) | 2026-10-06 | Not submitted — generic, no module named. Upstream has the same `destroy_instance` → `dlclose` pairs and the same crash |
| Host extensions by handshake (`move_plugin_host_ext_v1`), and the first one: `set_slot_param` — an overtake DSP writes a chain-slot parameter from its render, in order with the notes it sends, so a sequencer's per-step parameter value is in place for that step's note | 2026-10-06 | Not submitted — generic, no module named; adds nothing to `host_api_v1_t` |
| Host extension `set_tempo` — an overtake DSP that runs its own clock declares its tempo; `get_bpm()` answers with it exactly (playing, stopped, before the first Start) instead of measuring block-quantized internal clock ticks. A running Move clock still wins | 2026-10-10 | Not submitted — generic, no module named; adds nothing to `host_api_v1_t` |
| The chain's patch LIBRARY lists a name + path per file (`patch_entry_t`, cap 1024) and parses a patch only when it is loaded (`patch_scratch`); it rescans when the library dir's mtime moves. It embedded a full `patch_info_t` per entry and was capped at 32, cut SILENTLY to whichever 32 `readdir` returned — while the UI lists every file, so a pick by index loaded a different patch or nothing; and a patch added while an instance lived was invisible to it. ~5 MB less per chain instance | 2026-10-14 | Not submitted — generic; upstream has the same cap and the same silent cut (stock shows it too) |
| Host extension `set_move_info` — an overtake DSP publishes the session's key, scale, tempo and transport, and the shim's `schwung_move_info()` answers `move_info.h` readers with it (a seqlocked copy, `move_info_store.h`); withdrawn at unload | 2026-10-14 | Not submitted — upstream answers `move_info` from Move's own set; this is the overtake-owned alternative. Adds nothing to `host_api_v1_t` |
| `midi_fx_to_host` — a per-slot chain key, beside `midi_fx_pre_mode`: the notes a MIDI FX GENERATES (clock-driven or tick output, never a transform of a note the slot was sent) are also handed to an overtake DSP that exports `move_plugin_slot_midi_v1`, for a host-side sequencer to record. Chain export `chain_set_midi_fx_sink`, an MPSC ring, one drain after the overtake render; the saver carries the key | 2026-10-12 | Not submitted — generic, no module named; adds nothing to `host_api_v1_t`; inert without the module export |
| `midi_fx_host_route` — a per-slot chain key beside `midi_fx_to_host`: the MIDI FX's WHOLE output (transforms and generated notes) goes to the same sink INSTEAD of the slot's synth, so a host-side sequencer can borrow a slot's MIDI FX for a track whose instrument is elsewhere | 2026-10-14 | Not submitted — generic, no module named; rides the `midi_fx_to_host` sink, so it goes upstream with it or not at all |
| `EXT_MIDI_REMAP_HOLD_NOTES` — a cable-2 remap value `0x80 | out`: remap as a plain entry, but keep the NOTE-ONS from Move (shim block patch + `ext_midi_in.h`), so a module can play a Move track's keyboard itself — through effects of its own — while CC, pressure and bend still reach Move remapped | 2026-10-14 | Not submitted — generic; a value inside the existing table and binding, no layout change |
| The render pool (`render_pool.h` + the shim restructure) | 2026-09-15 | Not submitted — generic, no module named; `slot:parallel` is a plain slot key. Worth offering once the CM4 A/B exists (upstream's users are all on CM4) |

⚠ **Identify these by SUBJECT, not by hash.** Upstream rewrites history on every release, and this
fork has been renumbered by it before — a stale hash reads as "the work is missing" when it is
present and running. Re-find with `git log --grep` on the subject.

**PR branches live in `legsmechanical/schwung`, not here** (`send-fx-pr`, `fx-buses-pr`,
`upstream-pr/remote-ui-v2`). That fork is where PRs against upstream are staged; this one is the
davebox host. Do not look for them on `origin`.

Permanently fork-only, for contrast — never offer these: `MOVE_FX_BLOCKS = 4` and slot `fx3`/`fx4`
(upstream is deliberately 2), the Module Level series' shim half (`c88d6976` — `synth_volume` has
nothing to attach to upstream), and everything under `standalone/` and `davebox/`.

## Why `patches/` is nearly gone

The series was a rebase-survival tool. Every patch in it was a `format-patch` snapshot of a commit
already in this fork's `main`, re-applied by hand after each rebase onto upstream's rewritten
history — and re-applying was the *only* reason the snapshots existed.

This fork stopped rebasing. Slimming the host to what davebox needs means deletions, and deletions
conflict with everything, forever; the merge that brought davebox in-tree settled it. Without a
rebase there is nothing to re-apply, so the patches became a third copy of code that already lives
in `main` (verified: all 11 were fully present in the working tree when they were removed) and, for
the two upstreamable ones, on a PR branch as well. Three copies of the same change is not
redundancy, it is three things to keep in sync — and the README had already drifted, carrying stale
hashes and omitting two of its own patch files entirely.

What the patches genuinely recorded — provenance, upstream intent, expected conflicts — is above.
The code itself is where it always was: in `main`.

**Three survive**, and only because they track a still-open PR: `fx-blocks-local.patch` (#121) and
`remote-ui-responsivity.patch` + `remote-ui-push.patch` (#180). They are backups, not the carrier —
the live PR branches are in `legsmechanical/schwung`. Retire each when its PR merges; see
`patches/README.md`.

⚠ The plan for this phase said to keep the "#148 series". **#148 has merged** — the still-open PR
carrying that work is **#180**, so the bridge patch (`remote-ui-overtake-tools.patch`) was dissolved
and its two follow-ups kept instead.

Dissolved 2026-08-08 (P1). To recover one, find the removing commit with
`git log --diff-filter=D --oneline -- patches/` and read the file out of its parent
(`git show <sha>~1:patches/<name>.patch`) — or just regenerate it with `git format-patch -1 <sha>`
from the table above.
