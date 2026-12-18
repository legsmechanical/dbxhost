# Module Development Guide

> **Write modules for Schwung, not for this host.** This is upstream Schwung's
> module guide, carried here because dbxhost runs the same modules. The
> authoritative copy is upstream's:
> <https://github.com/charlesvestal/schwung/blob/main/docs/MODULES.md>.
>
> A module written and tested on stock Schwung needs nothing extra to run in a
> dAVEBOx session — keeping it compatible is this host's job, not the module's.
> Where this copy says "in dAVEBOx…" or "this fork…", it describes how this host
> honours the Schwung contract; it never adds to it. Host mechanisms that exist
> only here are dAVEBOx-internal and documented in
> `davebox/docs/reference/MODULE_HOSTING.md`, not in this guide — do not build a
> module on them.

Modules are self-contained packages that extend Schwung with new functionality.

## Module Structure

```
src/modules/your-module/
  module.json              # Required: module metadata
  ui.js                    # Optional: JavaScript UI
  ui_chain.js              # Optional: Signal Chain UI shim
  dsp.so                   # Optional: native DSP plugin
  dsp/                     # Optional: DSP source code
    your_plugin.c
  settings-schema.json     # Optional: per-module settings (web UI)
  config.json              # Mutable: written by schwung-manager (do not ship)
  secrets/                 # Mutable: 0600 secret files (do not ship)
    <key>.txt
```

## module.json

```json
{
    "id": "your-module",
    "name": "Your Module Name",
    "version": "1.0.0",
    "abbrev": "MOD",
    "description": "What your module does",
    "author": "Your Name",
    "ui": "ui.js",
    "ui_chain": "ui_chain.js",
    "dsp": "dsp.so",
    "api_version": 2
}
```

Required fields: `id`, `name`, `version`, `api_version`
Optional fields: `description`, `author`, `ui`, `ui_chain`, `dsp`, `defaults`, `capabilities`, `abbrev`

**Notes:**
- `api_version`: Use `2` for new modules (supports multiple instances, required for Signal Chain)
- `abbrev`: Short display name (3-6 chars) for Shadow UI slot display (e.g., "SF2", "Dexed", "CLAP")
- `module.json` is parsed by a minimal JSON reader. Use double quotes for keys, lowercase `true`/`false`, and avoid comments.
- Keep `module.json` reasonably small (the loader caps it at 8KB).
- `dsp`: any filename inside the module directory. The host loads whatever path you specify here, so `dsp.so`, `<module-id>.so`, or anything else is fine for standalone modules. **Exception — `audio_fx` modules used inside Signal Chain:** the chain host loads the FX directly as `modules/audio_fx/<id>/<id>.so` (it does not consult the FX's `module.json`), so audio FX shared libraries **must** be named `<module-id>.so`. Sound generators and MIDI sources loaded by the chain are hardcoded to `dsp.so`.

### `service`: a background process

A module that needs a process running all the time (a sync service, a
network bridge, a watcher) declares it, and Schwung Manager starts, limits and
supervises it:

```json
"service": { "exec": "service.sh" }
```

- Your module's `id` must be its folder name (it normally is). A service in a
  module whose id differs, or whose folder name appears in two install
  folders, is refused.
- `exec` is relative to your module folder and checked like a boot target's
  `exec`: it must stay inside the folder, a symlink out of it is refused, and
  it is made executable if it is not. The block takes `exec` and nothing else:
  no arguments, no options. Your script sets up anything more.
- **It runs as `ableton`, never root**, in its own session (`setsid`), with the
  module folder as its working directory and only `PATH`
  (`/usr/sbin:/usr/bin:/sbin:/bin`), `SCHWUNG_MODULE_DIR` and
  `SCHWUNG_MODULE_ID` in its environment. There is no `HOME`.
- **The manager sets the limits, not the module**: normal scheduling (never
  realtime), nice 10, CPU cores 0-2 (core 3 runs the audio callback), idle I/O
  priority, and the highest OOM score (1000), so if memory runs out the
  kernel kills your service first. Children your service starts inherit them. The service also gets
  `RLIMIT_NICE` and `RLIMIT_RTPRIO` limits, so it cannot raise its priority
  or become realtime. The CPU affinity is advisory: nothing stops a service
  moving itself to core 3, and it must not. A service is not part of the
  audio path and must not compete with it.
- stdout and stderr are appended to
  `/data/UserData/schwung/services/<id>.log`. Past 1 MB the manager cuts it to
  its last 256 KB (checked at each start and once a minute; while the manager
is not running nothing trims it, so a chatty service's log grows). The module page
  shows the last 50 lines.
- **Exit code 0 means finished on purpose**: the service is not restarted
  ("exited"), and anything it left running in its group is stopped. Any other exit, or a signal, restarts it after 1 s, then 2, 4,
  ... up to 60 s. Five crashes in a row, each within 30 s of starting, mark it
  "failed", and it is left alone until the user restarts it, switches it off
  and on, or the module is updated. A run longer than 5 minutes resets the
  backoff.
- Stop is SIGTERM to the process group, then SIGKILL after 10 s. Handle
  SIGTERM if you have state to save. The group also goes when the service
  ends on its own, with any exit code: a child left running in the
  background is stopped with it. A child that calls `setsid` leaves the group
  and is out of the manager's reach; do not do that.
- Services keep running when the manager restarts (and across
  `restart-move.sh`, which does not restart the manager). The manager writes
  `services/<id>.pid` (the pid and the process start time) and, when it
  starts, adopts a service that is still that same process, still leads its
  own session, runs as the service user and has `SCHWUNG_MODULE_ID` set to
  its id, rather than starting a second copy. Nothing else named by a pid
  file is adopted or signalled. Do not unset `SCHWUNG_MODULE_ID` before you
  exec your daemon. A service may `exec`
  its daemon; it stays the same process. An adopted service's exit code is
  unknown, so its exit counts as a crash.

**When it runs.** A first install through the manager switches the service
on and starts it. An update that adds a service to a module that had none
installs it switched off; the module page says "This update adds a background
service" and offers Enable. A module installed only because another one
requires it (`requires_modules`) never has its service switched on: it shows
as "Service found, not enabled" until the user enables it. An update keeps whatever the user chose, stopping
the service before the files change and starting it again after if it is on.
A module that arrives any other way (copied in, another installer) is shown
as "Service found, not enabled" and is never started on its own. The switch
lives in `/data/UserData/schwung/services.json`, which only the manager
writes. A record names the module folder and exec it switched on; if either
changes other than through a manager install, the service counts as not
enabled until the user enables it again. Uninstall stops the service and removes its record. A module deleted
from disk some other way has its service stopped when the manager next lists
services, and its record kept until the user forgets it (Disable does that
for a module that is gone).

**Enabling it from your own installer.** The manager's API is open to
requests from the device itself, so an installer working over SSH enables its
service with one request on the device:

```sh
wget -q -O /dev/null --post-data='' http://127.0.0.1:7700/api/services/<id>/enable
```

From the network the same API needs Move Manager's sign-in. The API:
`GET /api/services` (every service: `id`, `name`, `state`, `since`,
`restarts`, `enabled`, `update_added`, `error`) and
`POST /api/services/<id>/enable`, `/disable`, `/restart`. States are
`starting`, `running`, `restarting`, `stopped`, `exited`, `failed`,
`not_enabled`, `update_added`, `invalid` (the block was refused; `error` says
why) and `missing` (recorded, but the module is gone).

Use a service, not a boot target, for a background process: a boot target
replaces Schwung at boot instead of running beside it. The test module in
`tests/fixtures/service-module/` is a minimal example.

> **In a dAVEBOx session.** A session stops Schwung Manager and runs its own
> manager on the same port, so this host does what stock's manager does for the
> length of the session. It supervises the services of the modules installed in
> `/data/UserData/schwung`, through the same `services.json`,
> `services/<id>.pid` and `services/<id>.log`: a service already running is
> adopted, not started again; a crash is restarted with the same backoff and
> limits; and when the session ends, Schwung Manager adopts it back. Launching
> or leaving a session does not stop a service. The same API answers on
> `:7700` (open from the device, CSRF token from the network), and the status,
> switches and log are on the manager's System page. Installs, updates and
> uninstalls happen only in Schwung's own manager, so the rules above about
> them apply there.

### Capabilities

Add capability flags to enable special module behaviors. You can group them under
`capabilities` (recommended) or place them at the top level (the host searches
for keys anywhere in `module.json`).

```json
{
    "id": "your-module",
    "name": "Your Module",
    "version": "1.0.0",
    "api_version": 1,
    "capabilities": {
        "audio_out": true,
        "midi_in": true,
        "claims_master_knob": true
    }
}
```

| Capability | Description |
|------------|-------------|
| `audio_out` | Module produces audio |
| `audio_in` | Module uses audio input |
| `midi_in` | Module processes MIDI input |
| `midi_out` | Module sends MIDI output (chain MIDI FX, generator tools) |
| `touch_observe` | Sound generator receives raw capacitive touch edges for Knobs 1–8 (notes 0–7) and the jog wheel (note 9) in `on_midi`, in the same SPI frame, with `source == MOVE_MIDI_SOURCE_TOUCH` (5). That source is how a touch is told apart from a played note 0–9. Touches go to the synth ONLY — never to the slot's MIDI FX, LFO retrigger, audio FX or Move's track. Master-volume touch (note 8) and external-cable notes are excluded. Opt in only for latency-sensitive performance control. This host sends them in every mode, a dAVEBOx session included, as a copy: whatever the screen does with the same touch is unchanged. |
| `aftertouch` | Module uses aftertouch |
| `claims_master_knob` | Module handles volume knob (CC 79) instead of host |
| `claims_edit_ccs` | Module handles Undo (CC 56), Copy (CC 60) and Delete (CC 119) while its UI is on screen; they are withheld from Move firmware for that window. Default off — see "Copy / Delete / Undo" below. |
| `claims_ccs` | A list of CC numbers the module handles while its UI is on screen; they are withheld from Move firmware for that window. See "Claiming buttons" below. |
| `claims_edit_ccs` | Shorthand for `claims_ccs: [56, 60, 119]` — Undo, Copy and Delete. Default off. |
| `claims_surface` | A list of surfaces the module takes while its own screen is up: `"pads"`, `"steps"`. Presses and LEDs both, given back on every exit. See "Claiming the pads and steps" below. |
| `pre_capable` | (MIDI FX) The module GENERATES notes of its own — a pattern or step generator — so sending its output somewhere besides its own synth makes sense. A hint: stock's per-slot Pre/Post row is offered regardless. |
| `raw_midi` | Skip host MIDI transforms (velocity curve, aftertouch filter); module may also bypass internal MIDI filters when set |
| `raw_ui` | Module owns UI input handling; host won't intercept Back to return to menu (use `host_return_to_menu()` to exit) |
| `chainable` | Marks a module as usable inside Signal Chain patches (metadata) |
| `requires_continuous_processing` | Audio FX that owns non-trivial internal time (rolling loopers, granular, modulated delays/reverb). Keeps the slot's DSP rendering through silence instead of idle-parking it after the silence threshold, so the plugin's internal clock doesn't freeze and resume at a wrong offset. Read by `chain_host.c` as a flag — `true` or a non-zero number; null-checked so older chain DSPs still load. |
| `skip_led_clear` | Host skips clearing LEDs on module load/unload — preserves Move's native pad colors (useful for modules that overlay highlights on existing clip colors) |
| `default_forward_channel` | Default Forward Channel for shadow slots loading this module. `-2` = passthrough (preserve original MIDI channel, required for MPE), `1`–`16` = remap to a specific channel. |
| `button_passthrough` | Array of CC numbers the module wants Move to keep handling (e.g. `[85]` to let Play reach Move while the module is active). |
| `suspend_keeps_js` | Tool/overtake modules: pressing Back suspends the UI but the DSP keeps ticking; full exit requires Shift+Back. Useful for sequencers that should keep playing while you browse Move. |
| `component_type` | Module category: `sound_generator`, `audio_fx`, `midi_fx`, `utility`, `system`, `featured`, `overtake`, or `tool` |

> **Where these are read.** `src/host/module_manager.c` (used by the
> standalone host runtime) currently parses only `claims_master_knob`,
> `raw_midi`, and `raw_ui`. The remaining flags are honored in the
> shim and shadow UI code paths that actually run on device — search
> for the flag name in `src/schwung_shim.c`, `src/shadow/shadow_ui.{c,js}`,
> and `src/modules/chain/dsp/chain_host.c` to find the consumer.

### Tool Config

Tool modules (`"component_type": "tool"`) appear in the Tools menu and support additional options via `tool_config`:

```json
{
    "tool_config": {
        "interactive": true,
        "skip_file_browser": true
    }
}
```

| Field | Description |
|-------|-------------|
| `interactive` | Tool takes over the UI (like an overtake module) rather than running headlessly |
| `skip_file_browser` | Tool does not use the file browser on launch (goes straight to its own UI) |
| `input_extensions` | Array of file extensions the tool accepts (e.g., `[".wav"]`) |
| `allow_new_file` | Show a "+ New File" action in the file browser |
| `command` | Shell command to run for non-interactive tools |
| `overtake` | `true` to use overtake display mode (full LED clear, ~500ms init delay, Shift+Vol+Jog-Click exit). Default is `false`. |
| `stems` | Array of stem names a separation tool produces, used for the progress readout |
| `processing_ratio` | Wall time as a fraction of the input's duration, used only for the "about N remaining" estimate. `0.5` means a 4-minute file takes about 2 minutes. Default `0.5`. |

Interactive tools use `host_exit_module()` to return to the tools menu when the user presses Back.

#### Hiding a tool from the menu

A top-level `"hidden": true` in `module.json` keeps a tool out of the Tools menu:

```json
{
    "id": "my-tool",
    "component_type": "tool",
    "hidden": true
}
```

`hidden` controls **browsability only — it does not make the tool unlaunchable.**
Anything that names an exact `id` still opens it: `host_open_file_in_tool(path, id)`
and the `open_tool_cmd.json` request path both resolve against a hidden-inclusive
scan. That is the point of the flag — a tool that is always reached by an explicit
request (opened by another module, or booted into on startup) can stay off a menu
where picking it would be meaningless or wrong, without becoming unreachable.

The Tools menu itself is the only browsable surface, so a hidden tool is invisible
to the user but fully functional when something asks for it by name.

**`processing_ratio` is a measurement, not an aspiration, and it should err
LONG.** An estimate that runs out while the tool is still working reads as a
hang; one that finishes early reads as a pleasant surprise.

A tool that ships several engines of different speeds puts a `processing_ratio`
on each entry of `tool_config.engines[]` instead; the per-engine value wins over
the module-level one.

The module-level field went unread for the life of the field — `getToolProcessingRatio()`
consulted only the per-engine value and otherwise returned a hardcoded `0.5`.
It stayed invisible because the single module declaring it declared `0.5`, the
same number as the default, so a working declaration and an ignored one were
indistinguishable. It surfaced only when that module corrected itself to a
measured figure and the on-screen estimate did not move.
`tests/host/test_tool_processing_ratio.sh` now runs both copies of the function
— `shadow_ui.js` drives the confirm screen, `shadow_ui_tools.mjs` the processing
screen — against the same cases and fails if they disagree.

### Defaults

Use `defaults` to pass initial parameters to DSP plugins at load time:

```json
{
    "defaults": {
        "preset": 0,
        "output_level": 50
    }
}
```

## Declaring a bus your module ships with

`capabilities.default_buses` hands your own effects over as a BUS — a container
of ordinary inserts — rather than baking them in:

```json
"capabilities": {
  "default_buses": [{
    "name": "Drum Bus",
    "voices": "*",
    "fx": [
      { "module": "dr32-fx", "params": { "effect": "Crunch" } },
      { "module": "clap", "params": { "plugin_id": "Pop3" }, "preset": "Glue" }
    ]
  }]
}
```

Shipping a multi-stage effect as ONE insert loses the only thing anyone wants
from it: swapping just the compressor, or putting a drive between two stages. As
a bus, every stage is a normal chain position — reorderable, bypassable with
`Mute`+`Jog Click`, an LFO target, swappable, removable.

**A bus, not the slot chain, and the difference is real.** A bus catches the
VOICES; the slot chain catches your whole output including anything you sum
internally. A bus also keeps your glue out of the slot positions the user wants
for their own effects.

**A bus returns BEFORE `fx1`**, so the user's slot effects see the glued result
— and sends are tapped post-insert, so a bus feeding Send A sends the glued
signal rather than the raw voices.

`voices: "*"` routes every voice you publish in `split_voices`. A list routes
those; an id you do not publish is dropped rather than written, since each
`bus<N>:voices` write is a whole-list replace and the host would otherwise keep
it as an orphan.

Same rules as `default_fx`: it fires on an interactive pick only, and only into
a slot with **no buses**. A slot that has buses has been arranged by somebody,
and adding to it silently re-routes their voices.

**Shipping several effects from one binary is the normal case.** Airwindows does
it — one `.so`, 500+ effects, chosen by `plugin_id`. `plugin_api_v2` is
multi-instance, so declaring the same module four times with a different
`effect` each is four ordinary instances of one file.

⚠ **The params for a declared insert are QUEUED, not written immediately, and a
module author does not have to care — but should know why the values appear a
frame or two late.** A bus insert is loaded by the bus WORKER (`chain_bus.c`,
off the RT thread) and its `set_param` drops anything arriving before the
instance exists. Seeding writes microseconds after the create, so without the
queue every declared param was dropped and each insert came up as its module's
default. The host retries for ~2 s and then gives up with a log line.

## Per-Module Settings

A module that wants user-configurable settings exposed in the
Schwung Manager web UI ships a `settings-schema.json` next to its
`module.json`. schwung-manager auto-discovers it and renders a
Settings section inline on the module's detail page
(`http://move.local:7700/modules/<id>`). Saved values land in
`<module_dir>/config.json`; password-typed fields land in
`<module_dir>/secrets/<key>.txt`. The module reads its own values
at runtime via `host_read_file`.

Available since host **0.9.8** — set `min_host_version` accordingly
in your `module.json` and catalog entry if your module depends on
this system.

**On this host the form is on the Settings page (`/config`)**, one
section per installed module that ships a schema, below the host's own
settings; there is no module detail page. The endpoints are upstream's
(`/modules/<id>/settings/values|set|clear`), and the files are the same
ones: this host's `modules/<category>/` links into Schwung's tree, so a
value set here is the `config.json` Schwung's manager shows and your
module reads, and the other way round.

### Schema fragment

```json
{
    "id": "your-module",
    "label": "Your Module",
    "items": [
        { "key": "enabled", "label": "Enabled", "type": "bool", "default": true },
        { "key": "mode", "label": "Mode", "type": "enum",
          "options": ["Off", "Low", "High"], "values": ["off", "low", "high"], "default": "off" },
        { "key": "ratio", "label": "Ratio", "type": "float", "min": 0, "max": 1, "step": 0.01, "default": 0.5 },
        { "key": "label", "label": "Label", "type": "string", "default": "" },
        { "key": "system_prompt", "label": "System Prompt", "type": "textarea",
          "rows": 12, "default_source": "default_system_prompt.txt" },
        { "key": "api_key", "label": "API Key", "type": "password",
          "help": "Get a free key at", "help_url": "https://example.com/" }
    ]
}
```

**Required:** the schema's `id` MUST equal the parent directory
name (matches the module's catalog id). Mismatched fragments are
silently dropped at discovery time — this prevents a tampered
schema from impersonating a neighbor module.

**Two layouts are accepted.** The flat shorthand above (single
implicit section), or explicit sections:

```json
{
    "id": "your-module",
    "sections": [
        { "id": "general",  "label": "General",  "items": [...] },
        { "id": "advanced", "label": "Advanced", "items": [...] }
    ]
}
```

### Field types

| Type | Storage | Notes |
|------|---------|-------|
| `bool` | `config.json` | Renders as a toggle. |
| `enum` | `config.json` | Pair `options[]` (display labels) with `values[]` (saved values). |
| `int` | `config.json` | Supports `min`, `max`, `step`. |
| `float` | `config.json` | Supports `min`, `max`, `step`. |
| `string` | `config.json` | Single-line text input. |
| `textarea` | `config.json` | Multi-line. Set `rows` for height. Use `default_source` to load a default from a file shipped with the module. |
| `password` | `<module>/secrets/<key>.txt` (0600) | Never round-tripped through the web UI. Field shows `••••••••` when set, with an `(×)` button to clear. Optional `help` + `help_url` render under the input. |

Common item fields: `key` (snake_case, required), `label`
(required), `type` (required), `default` (any JSON value matching
the type), `default_source` (textarea only, path relative to the
module dir, must stay inside it).

### Reading values at runtime

The module owns its own defaults — schwung-manager only writes
saved values, never schema defaults. Read your config from
`<module_dir>/config.json`:

```javascript
const MODULE_DIR = "/data/UserData/schwung/modules/tools/your-module";

const cfg = JSON.parse(host_read_file(MODULE_DIR + "/config.json") || "{}");
const enabled = cfg.enabled === undefined ? true : !!cfg.enabled;  // schema default: true
const mode    = cfg.mode || "off";
const ratio   = cfg.ratio === undefined ? 0.5 : cfg.ratio;

const apiKey = (host_read_file(MODULE_DIR + "/secrets/api_key.txt") || "").trim();
```

For a more robust pattern that reads `default` and `default_source`
straight out of the schema and merges them under saved values, see
`src/modules/tools/config-test/ui.js`.

To pick up changes the user makes in the web UI without a reload,
re-read `config.json` periodically from `tick()` (e.g. once a
second).

### Upgrade and uninstall behavior

- `settings-schema.json` is **overwritten** by the new tarball on
  every install/upgrade — it ships with the module and reflects
  the version's feature set.
- `config.json` is **preserved** across upgrades. The user's saved
  values survive.
- `secrets/*.txt` are **preserved** across upgrades. API keys
  survive.
- `default_source` files (e.g. `default_system_prompt.txt`) are
  **overwritten** — they're part of the shipped module.

Uninstall removes the entire module directory atomically — schema,
config, and secrets all go away together.

**Do not ship `config.json` or `secrets/` in your release tarball.**
schwung-manager defends against this by snapshotting and restoring
both before/after extraction, but the cleanest module tarball
contains neither.

### File ownership

schwung-manager runs as root on the device but the module's
`ui.js` runs as `ableton`. schwung-manager `Lchown`s every file
it writes inside a module directory (`config.json`, `secrets/`,
each secret file) to `ableton:users` so the module can read its
own values.

### Build script

If you have files referenced by `default_source`, make sure your
build/packaging includes them. The main repo's `scripts/build.sh`
copies `*.{js,mjs,json,sh,py,txt}` from `src/modules/`; module
repos typically mirror that pattern.

## Remote UI Custom HTML (web_ui.html)

A module that wants a fully custom browser-based UI ships a
`web_ui.html` next to its `module.json`. schwung-manager
auto-discovers it and loads it in a sandboxed iframe on the Remote
UI page (`http://move.local:7700/remote-ui`) whenever the module
is loaded as the synth component of a shadow slot. The iframe
replaces the auto-generated knob/slider UI for that component;
the slot's FX and MIDI FX sections still render below it.

**Any component can supply one** — the synth, an audio FX in any of
this host's four FX positions (`fx1` … `fx4`), the MIDI FX (`midi_fx1`),
an insert on a Move track (`move_fx:<n>:fx<k>`) or a Master FX position
(`master_fx:fx1` … `master_fx:fx4`). The manager appends
`?component=<comp>` to the panel's URL and exposes it as
`schwungRemote.component`, so build your keys from it — an FX panel
must write `fx1:mix`, not `synth:mix`. A page opened with `?master_fx=1`
subscribes to the master bus and writes through `set_master_fx_param`.
A module installed under `modules/utilities/` or `modules/other/` has its
panel and assets found like any other.

**The panel is sized to its content.** `schwung-remote-api.js` reports the
page's body height to the page it is framed in — on either transport, so a
panel the host frames on its own connection is sized too — and the frame
follows it, clamped to 200–4000 px. A popped-out window reports nothing.

**Values a write moves are re-read.** After a write to a chain
component the manager re-reads that component's values once the gesture
has been quiet for 250 ms and pushes them, so params a macro moved do not
stay stale on screen.

### File layout

```
modules/<category>/<your-module>/
  module.json
  web_ui.html         # entry point loaded into the iframe
  assets/             # optional: any sibling files (js, css, png, …)
    app.js
    style.css
```

Anything under the module directory is served at
`/api/remote-ui/module-assets/<module-id>/<path>` (see
`handleModuleWebUIAsset` in `schwung-manager/main.go`). Relative
URLs in `web_ui.html` (e.g. `<link href="assets/style.css">`)
resolve against that prefix, so a single module folder is
self-contained.

The asset endpoint rejects `..`, absolute paths, and any
`module.json`/`config.json`/`secrets/` request — those stay
private to the device.

### schwungRemote JavaScript API

schwung-manager exposes a small postMessage bridge to the iframe.
Include the bundled helper to get a Promise-based wrapper:

```html
<script src="/static/schwung-remote-api.js"></script>
<script>
  // Subscribe to parameter changes (hardware knobs, other clients).
  schwungRemote.onParamChange(function (params) {
    // params is { "synth:cutoff": "0.42", ... }
  });

  // Read a single value (resolves with the current cached string).
  schwungRemote.getParam("synth:cutoff").then(function (val) { ... });

  // Write a value. Fire-and-forget; goes straight to the device.
  schwungRemote.setParam("synth:cutoff", "0.75");

  // Read structural metadata once on load.
  schwungRemote.getHierarchy().then(function (hier) { ... });   // ui_hierarchy
  schwungRemote.getChainParams().then(function (params) { ... }); // chain_params array
</script>
```

| Method | Direction | Notes |
|--------|-----------|-------|
| `onParamChange(cb)` | device → iframe | Subscribes the iframe to all `param_update` messages for the active slot. Includes hardware knob changes and updates from other browser clients. |
| `getParam(key)` | local cache | Returns the **last value the iframe has seen** for `key`, not a fresh device read. If you need a value before any update has arrived, call `onParamChange` first and seed from the initial burst. |
| `setParam(key, value)` | iframe → device | Goes through the WebSocket `set_param` path. Value is coerced to a string. |
| `getHierarchy()` | local cache | Returns the parsed `ui_hierarchy` object for the page's component (or `null` if the module didn't expose one). |
| `getChainParams()` | local cache | Returns the parsed `chain_params` array for the page's component (or `null`). |
| `component` | property | The chain component the page edits — `"synth"`, or the position an audio/MIDI effect sits in (`"fx1"`…). A popped-out page reads it from its `?component=` query (beside `slot=`), so prefix your keys with it: the same effect can sit in any position. A page opened with `?component=` receives that component's values only (plus the slot-level keys when it is `synth`); without it, the whole slot's. |

**Param keys are component-prefixed.** Use `"synth:cutoff"`, not
`"cutoff"`. Slot-level keys like `slot:volume` and `knob_1_value`
also flow through `onParamChange` if you want to mirror the
slot/knob state.

### Iframe sandbox

The iframe is created with `sandbox="allow-scripts allow-same-origin"`.
That means:
- `<script>` runs and `fetch`/`XHR` to same-origin URLs works.
- No top-level navigation, popups, form submission, or pointer
  lock — design the UI to stay in-frame.
- No access to the parent window beyond `window.parent.postMessage`,
  which is exactly what `schwungRemote` uses.

### Minimal example

```html
<!doctype html>
<html><head><meta charset="utf-8"><title>My Module</title>
<style>
  body { font-family: system-ui; margin: 1em; }
  input[type=range] { width: 100%; }
</style>
</head><body>
  <label>Cutoff <input id="cutoff" type="range" min="0" max="1" step="0.01"></label>

  <script src="/static/schwung-remote-api.js"></script>
  <script>
    const cutoff = document.getElementById("cutoff");
    cutoff.addEventListener("input", () => {
      schwungRemote.setParam("synth:cutoff", cutoff.value);
    });
    schwungRemote.onParamChange((params) => {
      if (params["synth:cutoff"] !== undefined) {
        cutoff.value = params["synth:cutoff"];
      }
    });
  </script>
</body></html>
```

### Notes

- The custom UI **adds to**, not replaces, the hardware UI on the
  Move display. Modules still need a working `ui.js` (or a chain
  shim) — the iframe only affects the browser view.
- `web_ui.html` is reloaded whenever the slot's synth module
  changes. Persist any iframe-side UI state via `setParam` or
  your own storage; don't rely on the iframe surviving slot swaps.
- Available since schwung-manager landed the Remote UI custom
  HTML support. Bump `min_host_version` in your catalog entry if your
  module depends on it.
- **Extra keys reach the page.** A value a widget names but that owns no
  cell — `viz.extra_keys` / `viz.extraKeys`, or an `as_page` canvas param's
  own `extra_keys` / `extraKeys`, under the device's cap of four per
  declaration and 16 per component — arrives through `onParamChange` like
  any other `"<component>:<key>"`: with the initial values, after any change
  to the component's params (an extra key is derived, so no write names it),
  and on a 500 ms heartbeat for what no write announces (the transport, a
  worker thread). Only values that moved are re-sent. A widget extra declared
  `"live": true` in `chain_params` is carried the same way, read as
  `<key>:effective` with the plain key as the fallback — at the heartbeat's
  pace, not the device's every tick.
- On this host the socket refuses writes that would make the host load
  code or open a file by the name it is given — any `…:module` key (a
  chain, Master FX, send FX or Move FX position), `load_file`,
  `overtake_dsp:load`, and the running tool's file-path keys — with an
  `error` reply. Loading modules and choosing files happen on the device.
  A page may open the socket only from the address it reached the manager
  by, so a page must be served by the manager (as `web_ui.html` is).

### Remote UI for overtake tools (the Tool tab)

Overtake tools (dsp.so loaded by the shim as `overtake_dsp`, not a chain slot)
get their own browser view: schwung-manager serves the tool's `web_ui.html`
under the **Tool tab**, addressed via the `overtake_dsp:<key>` param prefix.

- **Opt in** by answering `get_param("module_id")` with your module id. The
  manager probes it to discover the active tool, announces arrival/departure
  to open Tool tabs, and serves `web_ui.html` from your module folder.
  ⚠ The answer is used as a **directory name** — `modules/<category>/<module_id>/web_ui.html` —
  so it must be the id your module actually *installs under*, not a constant baked into the
  DSP. If your build can produce more than one id (a `-test` variant, a successor build, a
  rename), inject it at compile time rather than hardcoding it: a mismatch points the manager
  at a directory that does not exist, and the only symptom is that the remote UI never appears.
- **Reads**: the manager seeds and refreshes the browser from
  `get_param("state")` — return a **flat JSON object of delimited string
  values** (nested arrays/objects are dropped by the param explosion).
- **Writes**: browser `setParam` calls with values under 256 bytes arrive as
  ordinary `set_param` dispatched from the shim's **web-set ring drain**
  (lossless, ~one SPI frame, immune to param-mailbox contention); larger
  values take the shadow_param mailbox (serialized round-trip, up to 64 KB).
  **No per-buffer coalescing** on either path (unlike the on-device JS
  channel). Ordering across the two paths is not guaranteed — keep any
  op-sequencing within one size class.
- **Off-audio-thread snapshots (optional)**: answer
  `get_param("remote_snapshot_rt_safe")` with `"1"` and the host serializes
  your `"state"` snapshot on a low-priority worker thread into a cached,
  rev-stamped double buffer; the audio thread then serves browser pulls with
  a single memcpy instead of running your serializer in the SPI frame budget.
  **Contract:** every byte of instance memory reachable by your `"state"` /
  `"rui_poll"` get_param must stay valid for the LIFETIME of the instance —
  never freed or realloc'd by `render_block` OR `set_param` (frees only in
  `destroy_instance`; use grow-only / clear-and-keep pools). Torn or
  one-rev-stale snapshots are acceptable (the manager re-pulls until the
  snapshot's own rev matches the digest); a use-after-free is not. Include
  your current rev in the `"state"` JSON so the manager can tell what it
  received. Note: a BULK_GET (request_type 3) of `"state"` bypasses this
  cache and runs your serializer on the audio thread — don't put `"state"`
  in bulk reads if you opt in.
- **Live sync (optional but recommended)**: expose a monotonic edit counter
  and a cheap digest, and the host pushes changes to the browser on-change:
  - `get_param("rui_poll")` → `rev:on:tick:bpm[:devms]` — `rev` bumps on every
    snapshot-visible edit; `on/tick/bpm` describe transport; `devms` (playing
    only — the stopped digest must stay byte-stable) is a free-running
    device-clock ms that lets the browser time-base its playhead independent
    of delivery latency. The shim probes this in-process every few frames and
    pushes changes through the notify ring; without it the manager falls back
    to polling.
  - Key-naming convention: keys suffixed `_ruisel` / `_cc_focus` and the key
    `transport` are treated as selection/transport (the manager echoes
    snapshots to their sender immediately instead of applying the editing
    quiet-window).
- Worked example (full contract, coordinate system, gotchas): dAVEBOx's
  `davebox/docs/reference/REMOTE_UI.md`; pipeline internals: the remote-UI push
  series in `schwung-manager/remote_ui.go` and `src/schwung_shim.c`, summarized in
  `docs/UPSTREAM.md` (upstream PR #180).

## Drop-In Modules

Modules are discovered at runtime from `/data/UserData/schwung/modules`.
To add a new module, copy a folder with `module.json` (plus `ui.js` and `dsp.so`
if needed) and either restart Schwung or call `host_rescan_modules()` in
your UI. No host recompile is required for new modules or UI updates.

## JavaScript UI (ui.js)

Module UIs are loaded as ES modules, so you can import shared utilities:

```javascript
import {
    MoveMainKnob, MoveShift, MoveMenu,
    MovePad1, MovePad32,
    MidiNoteOn, MidiCC
} from '../../shared/constants.mjs';

/* Module state */
let counter = 0;

/* Called once when module loads */
globalThis.init = function() {
    console.log("Module starting...");
    clear_screen();
    print(2, 2, "Hello Move!", 2);
}

/* Called every frame (~60fps) */
globalThis.tick = function() {
    // Update display here
}

/* Handle MIDI from external USB devices */
globalThis.onMidiMessageExternal = function(data) {
    // data = [status, data1, data2]
}

/* Handle MIDI from Move hardware */
globalThis.onMidiMessageInternal = function(data) {
    const isNoteOn = data[0] === 0x90;
    const note = data[1];
    const velocity = data[2];

    // Ignore capacitive touch from knobs
    if (note < 10) return;

    // Handle pad press
    if (isNoteOn && note >= 68 && note <= 99) {
        console.log("Pad pressed: " + note);
    }
}
```

### Signal Chain UI Shims

Modules can expose a full-screen UI when used as a Signal Chain MIDI source by
adding `ui_chain.js` (or setting `"ui_chain"` in `module.json` to a different
filename). The file should set `globalThis.chain_ui`:

```javascript
globalThis.chain_ui = {
    init,
    tick,
    onMidiMessageInternal,
    onMidiMessageExternal
};
```

Do not override `globalThis.init` or `globalThis.tick` in `ui_chain.js`.

UI-only loads restore the host's callbacks; a callback a module leaves out is
`null`, never the host's own. A tool launched from the Tools menu receives
external MIDI in `onMidiMessageExternal` while it is the active tool, and stops
when it is hidden, exited or suspended. Component editors leave external MIDI
with the host.
Make sure to ship `ui_chain.js` in your build/install step if you use it.

In dAVEBOx's module screen, `shadow_component_trailing_menus()` / `shadow_component_run_action()`
(docs/API.md, "Trailing pages for a module-owned param grid") answer with dAVEBOx's own My Presets
and Module rows — the ones its editor offers. A row that opens a screen brings the module back
reloaded, with `restorePage(name, { enter })` naming the page the row was on; Save and Save As call
`onPresetsChanged()`.
The host itself ignores `ui_chain`; it is consumed by the Signal Chain UI when
loading a MIDI source module.

Example `ui_chain.js` wrapper:

```javascript
import {
    init,
    tick,
    onMidiMessageInternal,
    onMidiMessageExternal
} from './ui_core.mjs';

globalThis.chain_ui = {
    init,
    tick,
    onMidiMessageInternal,
    onMidiMessageExternal
};
```

#### Back-button handling (`handleBack`)

A chain module's `ui_chain.js` may export `handleBack()`. When the shadow UI is in
COMPONENT_EDIT with your module's chain UI loaded, a Back press calls your
`handleBack()` first:

- return a **truthy** value to **consume** Back (you handled internal navigation
  — e.g. popped your own sub-view);
- return **falsy** / omit the method to let the host handle Back (unload the module
  UI and return to the chain editor).

Only consume Back while you actually have somewhere to go back *to*. If `handleBack()`
always returns truthy the user can never leave your module via Back — it is the only
host-processed exit in this screen, so the sole remaining way out is to exit shadow mode.

#### Claiming buttons (`capabilities.claims_ccs`, `claims_edit_ccs`)

Move's buttons reach Move firmware by default and are **not** forwarded to
modules. A module that wants some of them for its own gestures opts in:

```json
{
  "capabilities": {
    "claims_edit_ccs": true,
    "claims_ccs": [85, 58]
  }
}
```

While that module's UI is on screen, the three CCs are delivered to it via
`onMidiMessageInternal` **and withheld from Move firmware**, so a press cannot
double-fire into Move's own undo / copy / delete — e.g. hold Copy + tap a pad
to target it, without also copying the Move drum pad behind the screen. They
join the set a module already receives there (jog wheel/click, Back, track
buttons, knobs, Mute).

The claim applies in the hierarchy editor, component edit/params screens, and a
`type: "canvas"` UI (fullscreen or co-run overlay). Leave any of those and the
buttons return to Move immediately.

> **Opt-in is the whole point.** An earlier version blocked these three
> unconditionally whenever the shadow display was up, and was reverted: it stole
> Move's native Undo during ordinary chain use, so you could not undo a note edit
> while any Schwung module was on screen. Modules that do not declare the
> capability are unaffected, and Move keeps its own buttons everywhere else.

**Mute (CC 88) is not claimable** — Move-native Mute+Pad depends on it reaching
firmware.
`claims_edit_ccs: true` is shorthand for Undo (CC 56), Copy (CC 60) and
Delete (CC 119) — the drum-rack trio. `claims_ccs` lists any others by CC
number; the two combine.

While that module's UI is on screen, a claimed button is delivered to the
module (a `type: "canvas"` UI receives it in `onMidi`; on the knob grid Undo,
Copy and Delete drive the instance copy/clear gesture under *Child Selectors*)
**and withheld from Move firmware**, so a press cannot double-fire into Move's
own action — hold Copy and tap a pad without also copying the Move clip behind
the screen. The claim applies on the knob grid, the hierarchy editor, the
component edit/params screens, and a canvas UI (fullscreen or co-run overlay).
Leave any of those and the buttons return to Move immediately; the shim also
drops every claim on its own when the shadow display closes, so a shadow UI
that exits without reconciling cannot strand one.

> **Opt-in is the whole point.** #154 withheld Undo/Copy/Delete unconditionally
> whenever the shadow display was up, and #175 reverted it: it stole Move's
> native Undo during ordinary chain use, so you could not undo a note edit
> while any Schwung module was on screen. Modules that declare no claim are
> unaffected, and Move keeps its own buttons everywhere else.

**What cannot be claimed.** The controls the host itself owns are refused by
the shim whatever a module lists, and the shadow UI logs the refusal: Shift,
Menu and Back (how you leave a screen), the jog wheel and click, the eight
knobs and the master knob, the four track buttons, Mute (Move-native Mute+Pad
depends on it reaching firmware), and the two jack-detect CCs. Everything
else is the module's to claim, transport included: a module that claims Play
(CC 85) takes Move's transport button away while its UI is up, which is what
a claim means.

**Shift is the host's.** A press with Shift held is never claimed:
Shift+Copy / Shift+Delete stay the host's snapshot and recall over a claiming
module, and a module gets the bare buttons only.

Press/release pairing is latched per button: whoever receives the press also
receives the release, even if the claim changes mid-hold. Neither Move nor the
module can be left believing a button is still held.

#### Claiming the pads and steps (`capabilities.claims_surface`)

A module that draws its own screen (`ui_chain.js`) and paints the pads or step
buttons can take them for as long as that screen is up:

```json
{ "capabilities": { "claims_surface": ["pads"] } }
```

- **`"pads"`** sends every pad press to the module, as `host_pad_block` does,
  without the module raising it.
- **`"steps"`** sends every step press to the module; none reaches the
  sequencer underneath. Only claim the steps if the module uses them.
- **The LEDs are the module's** while it holds them: nothing else repaints them
  over its colours, and on every exit they are given back and repainted.
- **`onSurfaceClaimed(bits)`**, optional, in `globalThis.chain_ui`: called each
  time the module gains a surface it did not hold, with `bits` = `1` pads,
  `2` steps — its cue to paint them.

Unknown surface names are ignored. In a dAVEBOx session the surfaces are
dAVEBOx's, so it is dAVEBOx that stands aside and repaints.

**Play and Record on a module's own screen.** They reach the module, as every
CC does, and still reach the transport, unless the module lists them in
`claims_ccs`, which makes them the module's alone.

#### Pad presses in a canvas UI

While a `type: "canvas"` overlay is open, the host also forwards Move's raw
hardware pad notes — **68-99**, where `padIndex = note - 68` — to the canvas's
MIDI handler. This mirrors the existing rule for the jog/knob capacitive touch
notes (8-9): it applies only while a canvas is on screen, so nothing changes
for any other module or screen.

Delivery is **passive and additional**. Normal routing is untouched, so the pad
still plays exactly as it did; the canvas merely also learns that a finger hit
it. Never sound these — the ordinary note is already on its way to the synth,
and playing them too would double-trigger every pad.

This is the only way to know a pad was *physically pressed*. Move converts a
press into an ordinary note before playing it, so by the time a note reaches a
module the press and a sequenced note are identical — same status byte, channel,
note number and `MOVE_MIDI_SOURCE_*` (measured on device). Nothing downstream
can reconstruct the difference. A drum module that wants to focus the pad you
just hit for editing, even while a pattern plays, needs this:

```js
onMidi: function (ctx, s, payload) {
    const d = payload && payload.data;          /* [status, note, velocity] */
    if (!d || (d[0] & 0xF0) !== 0x90 || d[2] === 0) return false;
    const pad = d[1] - 68;
    if (pad < 0 || pad > 31) return false;
    focusPad(ctx, pad);
    return true;                    /* observation only — never sound it */
}
```

This holds during **co-run** too, where the canvas is an overlay over a still-
running tool. Pads are normally tool-kept (`CORUN_GRP_PADS` is in the default
keep mask — the tool must have them, it is what plays them), and the co-run
dispatcher otherwise drops every tool-kept event before the canvas. Pads are
the one exception, precisely because the canvas only *observes* them: the hook
fires and the event still falls through to the tool untouched. So a drum canvas
follows the pad whether the notes come from Move-native play or from a tool
co-running above it.

### Menu Layout Helpers

For list-based screens (title/list/footer), use the shared menu layout helpers:

```javascript
import {
    drawMenuHeader,
    drawMenuList,
    drawMenuFooter,
    menuLayoutDefaults
} from '../../shared/menu_layout.mjs';

const items = [
    { label: "Velocity", value: "Hard" },
    { label: "Aftertouch", value: "On" }
];

drawMenuHeader("Settings");
drawMenuList({
    items,
    selectedIndex,
    listArea: {
        topY: menuLayoutDefaults.listTopY,
        bottomY: menuLayoutDefaults.listBottomWithFooter
    },
    valueAlignRight: true,
    getLabel: (item) => `${item.label}:`,
    getValue: (item) => item.value
});
drawMenuFooter("Back:back  </>:change");
```

`drawMenuList` will derive row count from the list area and scroll automatically. When `valueAlignRight` is enabled, labels are truncated with `...` if they would overlap the value.

## Menu System

For modules that need hierarchical settings menus, the shared menu system provides a complete solution for navigation, input handling, and rendering.

### Menu Item Types

Import factory functions from `menu_items.mjs`:

```javascript
import {
    MenuItemType,
    createSubmenu,
    createValue,
    createEnum,
    createToggle,
    createAction,
    createBack,
    formatItemValue,
    isEditable
} from '../../shared/menu_items.mjs';
```

| Type | Factory | Description |
|------|---------|-------------|
| `SUBMENU` | `createSubmenu(label, getMenu)` | Navigate to child menu |
| `VALUE` | `createValue(label, {get, set, min, max, step, fineStep, format})` | Numeric value with range |
| `ENUM` | `createEnum(label, {get, set, options, format})` | Cycle through string options |
| `TOGGLE` | `createToggle(label, {get, set, onLabel, offLabel})` | Boolean on/off |
| `ACTION` | `createAction(label, onAction)` | Execute callback on click |
| `BACK` | `createBack(label)` | Return to parent menu |

Example menu definition:

```javascript
function getSettingsMenu() {
    return [
        createEnum('Velocity', {
            get: () => host_get_setting('velocity_curve'),
            set: (v) => { host_set_setting('velocity_curve', v); host_save_settings(); },
            options: ['linear', 'soft', 'hard', 'full']
        }),
        createValue('AT Deadzone', {
            get: () => host_get_setting('aftertouch_deadzone'),
            set: (v) => { host_set_setting('aftertouch_deadzone', v); host_save_settings(); },
            min: 0, max: 50, step: 5, fineStep: 1
        }),
        createToggle('Aftertouch', {
            get: () => host_get_setting('aftertouch_enabled') === 1,
            set: (v) => { host_set_setting('aftertouch_enabled', v ? 1 : 0); host_save_settings(); }
        }),
        createSubmenu('Advanced', () => getAdvancedMenu()),
        createBack()
    ];
}
```

### Menu Navigation

The `menu_nav.mjs` module handles all input for menu navigation:

```javascript
import { createMenuState, handleMenuInput } from '../../shared/menu_nav.mjs';
import { createMenuStack } from '../../shared/menu_stack.mjs';

const menuState = createMenuState();
const menuStack = createMenuStack();

// Initialize with root menu
menuStack.push({ title: 'Settings', items: getSettingsMenu() });

// In onMidiMessageInternal:
function onMidiMessageInternal(data) {
    if ((data[0] & 0xF0) === 0xB0) {  // CC message
        const cc = data[1];
        const value = data[2];
        const current = menuStack.current();

        const result = handleMenuInput({
            cc, value,
            items: current.items,
            state: menuState,
            stack: menuStack,
            shiftHeld: isShiftHeld,
            onBack: () => host_return_to_menu()
        });

        if (result.needsRedraw) {
            redraw();
        }
    }
}
```

**Navigation behavior:**
- **Jog wheel**: Scroll list (navigation) or adjust value (editing)
- **Jog click**: Enter submenu, start/confirm edit, execute action
- **Up/Down arrows**: Scroll list
- **Left/Right arrows**: Quick-adjust values without entering edit mode
- **Back button**: Cancel edit or go back in menu stack

### Encoder Acceleration

When editing numeric values with the jog wheel, acceleration provides smooth control:

```javascript
import { decodeDelta, decodeAcceleratedDelta } from '../../shared/input_filter.mjs';

// Simple delta (±1) for navigation
const delta = decodeDelta(ccValue);

// Accelerated delta for value editing
// Slow turns = step 1, fast turns = step up to 10
const accelDelta = decodeAcceleratedDelta(ccValue, 'my_encoder');
```

- Slow turns (<150ms between events): step = 1 (fine control)
- Fast turns (<25ms between events): step = 10 (coarse control)
- In between: interpolated step size
- Hold **Shift** for fine control (always step 1)

### Text Scrolling

Long labels automatically scroll after a delay:

```javascript
import { createTextScroller, getMenuLabelScroller } from '../../shared/text_scroll.mjs';

// Use singleton for menu labels
const scroller = getMenuLabelScroller();

// In tick():
scroller.setSelected(selectedIndex);  // Reset scroll on selection change
if (scroller.tick()) {
    redraw();  // Scroll position changed
}

// When rendering:
const displayText = scroller.getScrolledText(fullLabel, maxChars);
```

**Scroll behavior:**
- 2 second delay before scrolling starts
- ~100ms between scroll steps
- 2 second pause at end, then reset

### Menu Stack

For hierarchical menus with back navigation:

```javascript
import { createMenuStack } from '../../shared/menu_stack.mjs';

const stack = createMenuStack();

// Push root menu
stack.push({ title: 'Main', items: mainMenuItems });

// Navigate to submenu
stack.push({ title: 'Settings', items: settingsItems, selectedIndex: 0 });

// Go back
stack.pop();

// Get current menu
const current = stack.current();  // { title, items, selectedIndex }

// Get breadcrumb path
const path = stack.getPath();  // ['Main', 'Settings']
```

## Native DSP Plugin

For audio synthesis/processing, create a native plugin implementing the C API.

### Plugin API v2 (Recommended)

V2 supports multiple instances and is **required for Signal Chain integration**:

```c
#include "host/plugin_api_v1.h"  /* v2 API is defined in this file */

typedef struct my_instance {
    // Your synth state here
    float sample_rate;
    int preset;
} my_instance_t;

static void* create_instance(const char *module_dir, const char *json_defaults) {
    my_instance_t *inst = calloc(1, sizeof(my_instance_t));
    inst->sample_rate = 44100.0f;
    // Parse json_defaults if needed
    return inst;
}

static void destroy_instance(void *instance) {
    free(instance);
}

static void on_midi(void *instance, const uint8_t *msg, int len, int source) {
    my_instance_t *inst = (my_instance_t*)instance;
    // source: 0 = internal (Move), 1 = external (USB)
}

static void set_param(void *instance, const char *key, const char *val) {
    my_instance_t *inst = (my_instance_t*)instance;
    // Handle parameter changes
}

static int get_param(void *instance, const char *key, char *buf, int buf_len) {
    my_instance_t *inst = (my_instance_t*)instance;
    // Return parameter value, ui_hierarchy, chain_params, etc.
    // For a key you do not recognize, return a NEGATIVE value — see below.
    return -1;
}

static void render_block(void *instance, int16_t *out_lr, int frames) {
    my_instance_t *inst = (my_instance_t*)instance;
    // Generate 'frames' stereo samples
    // Output format: [L0, R0, L1, R1, ...]
}

/* Export the plugin API */
static plugin_api_v2_t api = {
    .api_version = 2,
    .create_instance = create_instance,
    .destroy_instance = destroy_instance,
    .on_midi = on_midi,
    .set_param = set_param,
    .get_param = get_param,
    .render_block = render_block,
};

plugin_api_v2_t* move_plugin_init_v2(const host_api_v1_t* host) {
    return &api;
}
```

### `get_param` return value: unknown keys must be NEGATIVE

The return value is a length, and the host treats the two "no value" cases
differently:

| return | host behaviour | reaches JS as |
|---|---|---|
| `< 0` | request is flagged as an error | `null` |
| `0`   | request **succeeds** with a zero-length value | `""` (empty string) |

**Return a negative value for any key you do not recognize.** Returning `0`
says you answered and the value genuinely is empty, which is a different
statement. Reserve `0` for keys you own that can legitimately be empty (an
unset name, say).

This matters because the Shadow UI probes **optional** readbacks on the params
it displays — `<key>:base` and `<key>:modulated`, which only a target with a
modulation system implements. A module that returns `0` for those unknown keys
is reporting "the base value is the empty string", and a consumer that tests
only for `null` will believe it: the row renders blank, shows a spurious `~`
(modulated) marker because live `!=` base, and silently refuses edits because
the edit seeds from `""`. The Shadow UI now normalizes `""` to absent for these
optional readbacks, so a module getting this wrong no longer breaks the row —
but the convention above is still the contract, and other consumers may be less
forgiving.

### Runtime Modulation Callbacks (Chain Host)

When a plugin runs inside Signal Chain, `host_api_v1_t` may provide optional modulation callbacks:

```c
int (*mod_emit_value)(void *ctx,
                      const char *source_id,
                      const char *target,
                      const char *param,
                      float signal,
                      float depth,
                      float offset,
                      int bipolar,
                      int enabled);
void (*mod_clear_source)(void *ctx, const char *source_id);
void *mod_host_ctx;
```

Use these to publish temporary modulation overlays without overwriting a target parameter's saved base value.

Guidelines:
- `source_id`: stable ID for the modulation source instance/lane.
- `target`: `"synth"`, `"fx1"`, `"fx2"`, `"midi_fx1"`, or `"midi_fx2"`.
- `enabled=0` or `mod_clear_source(...)`: clears that source's contribution.
- Missing/stale targets should fail silently (do not crash or spam logs).
- Multiple sources can target the same parameter; the host sums contributions and clamps to target range.

### Plugin API v1 (Deprecated)

V1 is a singleton API - only one instance can exist. **Do not use for new modules:**

```c
#include "plugin_api_v1.h"

static int on_load(const char *module_dir, const char *json_defaults) {
    return 0;  // 0 = success
}

static void on_unload(void) { }

static void on_midi(const uint8_t *msg, int len, int source) { }

static void set_param(const char *key, const char *val) { }

static int get_param(const char *key, char *buf, int buf_len) {
    return -1;
}

static void render_block(int16_t *out_lr, int frames) { }

static plugin_api_v1_t api = {
    .api_version = 1,
    .on_load = on_load,
    .on_unload = on_unload,
    .on_midi = on_midi,
    .set_param = set_param,
    .get_param = get_param,
    .render_block = render_block,
};

const plugin_api_v1_t* move_plugin_init_v1(const host_api_v1_t* host) {
    return &api;
}
```

### Building DSP Plugins

Add to `scripts/build.sh`:

```bash
"${CROSS_PREFIX}gcc" -g -O3 -shared -fPIC \
    src/modules/your-module/dsp/your_plugin.c \
    -o build/modules/your-module/dsp.so \
    -Isrc -Isrc/modules/your-module/dsp \
    -lm
```

## JS ↔ DSP Communication

Use `host_module_set_param()` and `host_module_get_param()` in your UI:

```javascript
// In ui.js
host_module_set_param("preset", "5");
let current = host_module_get_param("preset");
```

The DSP plugin receives these in `set_param()` and `get_param()`.

## Shadow UI Parameter Hierarchy

Modules expose a navigable parameter hierarchy to the Shadow UI via `ui_hierarchy` in module.json or `get_param("ui_hierarchy")`. The hierarchy uses a **levels dictionary** format with named levels:

```json
{
  "ui_hierarchy": {
    "levels": {
      "root": {
        "name": "My Synth",
        "params": [
          {"key": "cutoff", "name": "Cutoff", "type": "int", "min": 0, "max": 127},
          {"key": "mode", "name": "Mode", "type": "enum", "options": ["LP", "HP", "BP"]},
          {"level": "advanced", "label": "Advanced Settings"}
        ],
        "knobs": ["cutoff", "mode"]
      },
      "advanced": {
        "name": "Advanced",
        "params": [
          {"key": "drive", "name": "Drive", "type": "float", "min": 0, "max": 1}
        ],
        "knobs": ["drive"]
      }
    }
  }
}
```

### Level Fields

| Field | Description |
|-------|-------------|
| `name` / `label` | Display name for the level |
| `params` | Array of parameter items (see below) |
| `knobs` | Array of parameter keys mapped to physical knobs 1-8. A level's `knobs` need not appear in its own `params` — a menu-root or page-select level may map knobs to the parameters of the page it fronts. A mapped knob is suppressed only while its own listed param is hidden by a `visible_if` that evaluates false. A `null` entry leaves that knob empty (see below). |
| `list_param` / `count_param` / `name_param` | For preset browser levels |
| `items_param` / `select_param` | For dynamic item selection levels |
| `child_prefix` / `child_count` / `child_label` | For repeated elements (see below) |
| `visible_if` | Optional conditional visibility rule for this level |

#### `null` in `knobs` — a knob with nothing on it

`knobs` is positional: entry *n* is knob *n+1* (entries 8-15 are knobs 1-8 of the
level's second page, and so on). A literal `null` keeps that position empty, so
you can put a group where it belongs instead of where the count happens to land:

```json
"knobs": ["gain", "pan", null, null, "send1", "send2", "send3"]
```

puts Volume and Pan on knobs 1-2 and the three sends together on row two
(knobs 5-7). Without the holes the sends land on knobs 3-5 — two beside Pan, one
alone underneath.

- The empty knob draws as a gap, does nothing when turned, and is never read.
- A trailing `null` describes nothing and is dropped.
- Params from `params[]` that are on no knob still fill the page, **after** your
  last knob, never into a hole you left.
- A page with a hole is treated as hand-laid-out: the planner does not move an
  envelope or other group across the row break on that page (see the
  one-row rule in `docs/PARAM_PAGES.md`).
- Only an explicit `null` makes a hole. A key hidden by `visible_if` still closes
  up as before.

### Parameter Item Types

Each entry in `params` is either:

- **Editable param**: `{"key": "cutoff", "name": "Cutoff", "type": "int", "min": 0, "max": 127}`
- **Navigation link**: `{"level": "advanced", "label": "Advanced Settings"}`

**Important:** Use `key` (not `param`) for editable parameter objects. Metadata (type, min, max) can come from either the hierarchy or `chain_params`.
On this host, as in Schwung 1.10, the chain's metadata for a component is the hierarchy's inline
params — a key declared on several levels keeps its first declaration — plus every `float`, `int` or
`enum` entry of `chain_params` the hierarchy does not declare. That table is what the chain serves as
`chain_params` when the module does not answer that key itself.

**`reload_level`** (chain_params flag, opt-in): set `"reload_level": true` on
an editable param whose edit changes *which params the component exposes* — a
plugin that hosts multiple effects/instruments and re-emits a different
`ui_hierarchy` + `chain_params` per selection. Editing such a param then
re-fetches both and rebuilds the current level in place, so labels, knob names
and row count follow the selection without leaving and re-entering the block.
Default-off; the preset-browser and dynamic-item levels already refresh this
way. Example: the `zdl` module's `Effect` enum (one of ~830 Zoom effects, each
with its own knob layout).

### Parameter Types

| Type | Fields | Description |
|------|--------|-------------|
| `int` | `min`, `max` | Integer value with knob control |
| `float` | `min`, `max`, `step` | Float value (0.0-1.0 typical) |
| `enum` | `options` | List of string options |
| `filepath` | `root`, `start_path`, `filter` | Opens Shadow UI file browser and stores selected path |
| `module_picker` | `allow_none`, `allow_self`, `allowed_targets`, `param_key` | Dynamic enum from loaded chain components |
| `parameter_picker` | `target_key`, `numeric_only`, `allow_none` | Dynamic enum from selected target's exposed params |
| `mode` | `options` | Mode selector (like enum, triggers mode switch) |
| `note` | `mode`, `min_note`, `max_note` | Generated note selector (`single` uses note names only, `multi` includes octaves) |
| `rate` | `include_bars`, `bars_mode`, `include_triplets` | Generated musical rate list (divisions, triplets, bars) |
| `wav_position` | `display_unit`, `mode`, `filepath_param`, `min`, `max`, `step`, `shift_increment_multiplier` | Numeric position/trim param with waveform preview and marker |
| `string` | none (or `default`/`value`) | Opens on-screen text entry keyboard on edit |
| `canvas` | `display_value_type`, `canvas_script`, `canvas_overlay`, `show_footer`, `show_value` | Opens fullscreen module-defined canvas UI when clicked |

`rate.bars_mode` values:
- `bars-every` (default): every bar count from `16` down to `1`
- `bars-simple`: `16, 8, 4, 2, 1`
- Legacy aliases are still accepted: `pow2` -> `bars-simple`, `all` -> `bars-every`

Rate options are emitted from slowest to fastest timing, for example:
`16 bars, ... 2 bars, 1 bar, 1/1T, 1/2, 1/2T, 1/4, ...`

`wav_position` and `canvas` behavior details are documented in dedicated subsections below:
- `wav_position` in module.json
- `canvas` in module.json

`visible_if` can be attached to level entries and param entries:

```json
{
  "param": "sync",
  "equals": true
}
```

Supported condition fields:
- `equals`, `not_equals`
- `gt`/`greater_than`/`greater`
- `lt`/`smaller_than`/`smaller`
- `truthy`, `falsey`/`falsy`

Visibility is evaluated dynamically; hidden entries are removed from list navigation and knob mappings for that level.
A condition's `param` does not need a knob of its own. A condition declared on a child level is read
for the instance the grid is showing when the gate is per-instance. **List the key on the level** to
make it so — that is the rule the condition itself is evaluated by: `{ "param": "type" }` on a
`child_prefix: "pad"` level that lists `type` reads `pad3_type` while pad 3 is shown. (The gate lane
also treats a key as per-instance when the module declares the concrete key, `pad3_type`, but the
evaluator does not, so do not rely on that alone.) A key the level does not list is module-wide and
read bare (DR32's `ui_engine`, which describes the focused pad and is served under that one name).

### Child Selectors (for repeated elements)

For synths with multiple similar elements (tones, operators, parts), use child selectors:

```json
{
  "levels": {
    "tones": {
      "name": "Tones",
      "child_prefix": "nvram_tone_",
      "child_count": 4,
      "child_label": "Tone",
      "params": [
        {"key": "cutofffrequency", "name": "Cutoff"},
        {"key": "resonance", "name": "Resonance"},
        {"key": "level", "name": "Level"}
      ],
      "knobs": ["cutofffrequency", "resonance", "level"]
    }
  }
}
```

The Shadow UI will show a selector (Tone 1, Tone 2, etc.) and prefix parameter keys with `child_prefix` + index (e.g., `synth:nvram_tone_0_cutofffrequency`).

On this host, as in Schwung 1.10, the chain types an instance key with the metadata of the base key its
level declares — through `child_prefix` or `child_key_template` (with `child_index_base`,
`child_index_digits`), bounded by `child_count` — so an LFO, a modulation target, a knob mapping or a
value readout on one instance uses the declared range, type and format.

### Example: Chord MIDI FX Hierarchy

```json
{
  "levels": {
    "root": {
      "name": "Chord",
      "params": [
        {"key": "type", "name": "Type", "type": "enum",
         "options": ["none", "major", "minor", "dim", "aug", "sus2", "sus4", "power", "octave"]},
        {"key": "inversion", "name": "Inversion", "type": "enum",
         "options": ["root", "1st", "2nd", "3rd"]},
        {"key": "strum", "name": "Strum", "type": "int", "min": 0, "max": 100}
      ],
      "knobs": ["type", "inversion", "strum"]
    }
  }
}
```

## Chain Parameters (Knob Mappings)

Modules can expose quick-access knob mappings via `chain_params`. This can be defined statically in `module.json` or dynamically via `get_param("chain_params")`.
A `module.json` with no `chain_params` falls back to the first `params` array of its
`ui_hierarchy`; on this host that holds on every effect bus (Master, Send and Move FX).

### Static Definition (module.json)

For modules with fixed parameters, define in capabilities:

```json
{
  "capabilities": {
    "chain_params": [
      {
        "key": "cutoff",
        "name": "Cutoff",
        "type": "int",
        "min": 0,
        "max": 127,
        "default": 64
      },
      {
        "key": "type",
        "name": "Filter Type",
        "type": "enum",
        "options": ["lowpass", "highpass", "bandpass"],
        "default": "lowpass"
      }
    ]
  }
}
```

#### Copying and clearing an instance — hold Copy or Delete, then pick

A drum rack's oldest gesture: hold **Copy**, hit a pad, hit another, and the
second now sounds like the first. The knob grid offers it to any child level,
once the module has claimed the buttons (`capabilities.claims_edit_ccs`; Move
keeps them otherwise):

- **Hold Copy** on an instance's page: that instance is the source. Every
  instance that becomes focused while Copy is held — a pad hit through
  `child_index_param` (the param a module writes to say which instance it is
  on, so the grid follows the played pad), or a pick from the instance list —
  is pasted into.
- **Hold Delete**: every instance that becomes focused is cleared.
- **Undo** puts back the last instance overwritten (one level).

What is copied is the level's **`child_copy_keys`**, in declared order (that
is also the write order, so list the sample first), or the level's own params
when none are declared. Declare the list: "what the page shows" is a weak
default. A pad's level-affecting params with no cell — a gain, a velocity
depth — would be skipped and the copy would be quieter than its source, and
a key that is a *pointer* (a position within this pad's folder, an identity
like its note) must not be copied at all.

```json
"pads": {
  "child_prefix": "pad", "child_count": 32,
  "child_index_param": "ui_current_pad",
  "child_copy_keys": ["sample", "start", "end", "transpose", "gain", "volume", "pan"],
  "knobs": ["start", "end", "transpose", "volume", "pan"]
}
```

Clear writes each key's declared `default`; a key without one is left alone,
and a filepath without one is written `""`. A key whose read does not complete
cancels the whole operation — a copy missing one key would leave the target's
own value in place and still report a paste — so declare keys the module
actually serves. The focused instance itself is
not touched by Delete going down — only the instances you pick while holding
it — so a pad already on screen is cleared by picking another first.

In a dAVEBOx session the same gesture works on the module's page in sound
mode: the three buttons are the module's while a claiming module's page is
up, and dAVEBOx's own Undo, Copy and Delete return the moment you leave it.
Shift+Copy and Shift+Delete stay the session's snapshot store and recall.

### Dynamic Definition (get_param)

For modules with state-dependent parameters:

```c
int get_param(void *instance, const char *key, char *buf, int buf_len) {
    if (strcmp(key, "chain_params") == 0) {
        const char *json = "["
            "{\"key\": \"cutoff\", \"name\": \"Cutoff\", \"type\": \"int\", \"min\": 0, \"max\": 127, \"value\": 64},"
            "{\"key\": \"resonance\", \"name\": \"Resonance\", \"type\": \"int\", \"min\": 0, \"max\": 127, \"value\": 32}"
        "]";
        strncpy(buf, json, buf_len);
        return strlen(json);
    }
    return -1;
}
```

### Parameter Types

Use the canonical type list in `Shadow UI Parameter Hierarchy -> Parameter Types`.
For `chain_params`, the same types apply, and `default`/`value` can be used to provide initial values.

#### `filepath` in module.json

Use `type: "filepath"` in `capabilities.chain_params` to let Shadow UI open a reusable file browser.

```json
{
  "capabilities": {
    "chain_params": [
      {
        "key": "sample_file",
        "name": "Sample File",
        "type": "filepath",
        "root": "/data/UserData",
        "start_path": "/data/UserData/UserLibrary/Samples",
        "filter": ".wav",
        "default": ""
      }
    ]
  }
}
```

`filepath` fields:

- `key` (required): Parameter key passed to `set_param`.
- `name` (required): Label shown in Shadow UI.
- `type` (required): Must be `"filepath"`.
- `root` (optional, recommended): Absolute folder where browsing starts and is constrained.
- `start_path` (optional): Absolute folder or file path used as the initial location when current value is empty.
- `filter` (optional): File extension filter as a string or array, for example `".wav"` or `[".wav", ".aif"]`.
- `live_preview` (optional): When true, moving the file-browser cursor over files temporarily sets the parameter to that file until the user confirms or cancels.
- `browser_hooks` (optional): Event hooks to run additional parameter writes at browser lifecycle points. Supported keys: `on_open`, `on_preview`, `on_cancel`, `on_commit`.
- `default` or `value` (optional): Initial absolute path. If the path exists and is inside `root`, the browser opens to the parent folder and highlights the file.

Behavior notes:

- Selected files are stored as absolute paths.
- Initial browser location priority is: current/default value, then `start_path`, then `root`.
- If the chosen start location is missing, invalid, or outside `root`, the browser falls back to `root`.
- With `live_preview: true`, preview changes are temporary: Back cancels and restores the original value, Click commits the highlighted file.
- `browser_hooks` action format is `{ "key": "<param>", "value": "<string>", "restore": true|false }`. Non-prefixed keys are resolved against the active component prefix.
- `browser_hooks` supports value placeholders: `$path`/`$selected_path` and `$filename`/`$selected_filename`.
- For pad samplers, you can suspend auto-pad switching while browsing by adding `{"key":"ui_auto_select_pad","value":"off","restore":true}` to `browser_hooks.on_open`.
- Example user sample file path: `/data/UserData/UserLibrary/Samples/Drums/Kick01.wav`.

#### `wav_position` in module.json

Use `type: "wav_position"` for numeric position/trim controls with waveform visualization in edit mode.

`wav_position` fields:

- `key` (required): Parameter key passed to `set_param`.
- `name` (required): Label shown in Shadow UI.
- `type` (required): Must be `"wav_position"`.
- `display_unit` (optional): `percent`, `ms`, `sec`/`s` (default `percent`). In `percent` mode values are stored internally as normalized `0..1` and displayed as `0..100%`.
- `mode` (optional): `position`, `start`, `end` (legacy aliases: `trim_front`, `trim_end`).
- `filepath_param` (recommended): Key of the linked filepath parameter containing the WAV source.
- `min`, `max`, `step` (optional): Numeric range and increment for editing. Defaults: `percent` uses `0..1` with `step: 0.01`; `ms` uses `step: 1`; `sec` uses `step: 0.01`.
- `shift_increment_multiplier` (optional): Multiplier for Shift fine-step (default `0.1`; alias `shift_step_multiplier`).

Behavior notes:

- Waveform view opens only while the parameter is in edit mode.
- `mode: start` and `mode: end` use side-aware waveform rendering for trim workflows.
- On filepath selection commit, empty linked `mode: end` params are initialized to file end (`1.0` internal / `100%` displayed in percent mode, WAV duration for `ms`/`sec`).

#### `canvas` in module.json

Use `type: "canvas"` to open a module-defined fullscreen canvas UI from the hierarchy editor.

`canvas` fields:

- `key` (required): Parameter key passed to `set_param`.
- `name` (required): Label shown in Shadow UI.
- `type` (required): Must be `"canvas"`.
- `display_value_type` (optional): `string`, `int`, `float`, or `percent` formatting for value display.
- `canvas_script` (optional): Script path relative to module root (default `canvas.js`), supports `file.js#overlay_name`.
- `canvas_overlay` (optional): Named overlay object selector (aliases: `canvas_target`, `overlay`).
- `show_footer` (optional): Show/hide footer in canvas view (default `true`; alias `showfooter`).
- `show_value` (optional): Show/hide parameter value in hierarchy and canvas footer (default `true`; alias `showvalue`).
- `page_first` (optional, with `as_page`): Plan this page BEFORE its level's knob grid instead of after it (default `false`). For a module whose drawn page is what you open it for — a browser — so it is the page you land on. It still carries the level's knobs.
- `extra_keys` (optional): Up to four additional parameter values used by an authored canvas page or bounded fullscreen live feed. An `as_page` canvas reads them on the page's staggered rotation **even when its level has no knobs**, so a knobless canvas page still draws live values.
- `fullscreen_live_ms` (optional): In fullscreen mode, refresh declared `extra_keys` at this interval and call `onValues(ctx, { values, nowMs })`. Clamped to at least 50 ms; omit it for no fullscreen reads. Keys are read one per tick and delivered together; a read that did not complete is `null`. Same contract as stock 1.5 (upstream #530); dAVEBOx's module canvas honours it.

Behavior notes:

- Clicking the parameter enters a dedicated fullscreen canvas view.
- Set `show_value: false` for button-style canvas entries that should not show a value.
- The loaded script should expose `globalThis.canvas_overlay` (or `globalThis.canvas_overlays`) with hooks such as `onOpen`, `onMidi`, `onValues`, `tick`, `draw`, `onClose`, `onExit`.
- Take meter / playhead values from the bounded `onValues` payload rather than reading on the draw path.
- In dAVEBOx's module canvas, `onMidi` also receives external MIDI (a USB-A keyboard) as
  `{ source: "external", data }` — the note still plays on the track — and the jog touch (note 9)
  and knob touches (notes 0–7) as internal notes, as on stock. Every canvas `ctx` dAVEBOx builds
  (fullscreen, page, page hooks, hosted bank editor) answers `ctx.sourcePath()` with the script's
  own path.

**Text from a page (`ctx.openTextEntry`, `onTextEntry`).** From a page's hooks,
`ctx.openTextEntry({ title, initial })` opens the on-screen keyboard over the page — a search, a
name. It opens when the hook returns, and the answer comes back through the page's
**`onTextEntry(ctx, { text, cancelled })`** hook with a fresh `ctx` (so it can `setParam`).
Cancelling answers too, with `text: null`. It returns `false` (and opens nothing) when a keyboard
is already up. In dAVEBOx's module editor the keyboard is the shared one (the Save As keyboard) and
the answer is delivered on the tick after it closes; a Back that cancels it does not also leave the
page. **`ctx.openFileInTool(path, toolId)`** exists and returns `false` there, as does
`host_open_file_in_tool` on a module's own screen (`ui_chain.js`): a tool launched from inside a
dAVEBOx session cannot return to it.

**A canvas as a page (`as_page: true`).** Instead of a cell you click into, the canvas becomes a
page in the level's jog rotation carrying that level's own knobs; add `preset_browser: true` and it
IS the level's preset browser (first page). The host draws the header, touch strip and footer and
calls the overlay's **`drawPage(ctx, payload)`** — not `draw` — for the band between them. `ctx`
is frame-scoped: `(0,0)` is the band's top-left, `ctx.width`/`ctx.height` its size, and nothing
drawn can reach the chrome. `payload` is `{ key, values, base, keys, touched, preset, nowMs,
width, height }` — `values` are the live (modulation-merged) values, `base` the knob positions,
`preset` is `{ name, index, count, entered }` on a browser page and `null` otherwise. It is a draw
path: no `getParam` (declare off-page keys in `extra_keys`). A `drawPage` that throws is disabled
(the page shows its chrome with an empty body) until the page is next entered. The same
`canvas.js` evaluation serves the page and the module's in-grid widgets.

#### The parameter card (`card_script`)

A **card** is a picture a module draws over the whole page while one of its
knobs is held or has just been turned, gone the moment you let go. Use it when a value needs more room
than a 17×15 box — a crossfade sitting between two named anchors, a feedback
amount that computes to a repeat count, a mode whose meaning is a diagram.

Declare it on the parameter, in the same `chain_params` entry the rest of the
knob comes from:

```json
{ "key": "blend", "name": "Blend", "type": "float", "min": 0, "max": 1,
  "card_script": "cards.js#blend_card", "card_w": 96, "card_h": 44 }
```

- `card_script` (required to get a card): `file.js#exportName`, spelled exactly
  like `canvas_script`. The file is resolved from the module root, and the
  export is looked up on `globalThis`.
- `card_w` / `card_h` (optional): the size you want, in pixels. Defaults are
  96×34; anything nonsense (zero, negative, NaN, a string) falls back to the
  default, and anything larger than the panel is clamped to it.

Then export the drawer:

```javascript
globalThis.blend_card = function (ctx, o) {
    ctx.print(1, 0, o.name, 1);
    ctx.print(o.w - 1 - ctx.textWidth(o.value), 0, o.value, 1);
    const v = Number(o.raw);
    if (isFinite(v)) ctx.fillRect(0, 12, Math.round(o.w * v), 6, 1);
};
```

**The card is not the screen.** `(0,0)` is the
inside of the card — the host has already cleared it and drawn its border — and
`ctx.width` / `ctx.height` (also `o.w` / `o.h`) are that inside, not the display.
There is no accessor that reaches absolute space and nothing you draw outside
the card can land, which matters twice here: the size is per parameter, so
coordinates authored against one card are wrong on the next, and a card that
could paint past its own border would eat the page it exists to float over.
**Size everything against `o.w` / `o.h`; never write a fixed screen offset.**

**You get the value; you cannot read it.** `o.name` is the parameter's name,
`o.value` is the same formatted reading the header would show, and `o.raw` is
the wire value — **and `o.raw` may be `null`**, meaning the module did not answer
that read. Draw a word and stop when it does; a read that did not answer must
never become a picture. There is no `getParam` on this path (~2.8 ms, against a
1.68 ms whole-page render).

**One strike.** A drawer that throws is retired for the session, the card is
left as an empty frame rather than a hole, and the parameter goes back to
drawing like any other — which is also what a host too old to know `card_script`
shows, so the degraded state is one you already ship.

**Keep the card file small and separate from `canvas.js`.** The host evaluates
the script on the first touch of a declaring knob. If your bank editor lives in
the same file, that whole file is evaluated on a gesture to reach one drawing
function.

#### Dynamic Target Pickers

Use `module_picker` and `parameter_picker` for chain-aware target routing without custom UI code.

- `module_picker`: Renders as a normal enum editor whose options are refreshed from currently loaded chain components.
- `parameter_picker`: Renders as a normal enum editor whose options are refreshed from the component selected by `target_key`.
- `allow_none` (optional, default true): Includes an empty option for clearing assignment.
- `allow_self` (module_picker only, optional, default false): Allows selecting the hosting component itself.
- `allowed_targets` (module_picker only, optional): Comma-separated string or array of target IDs to whitelist.
- `param_key` (module_picker, optional): Companion parameter key to clear when target changes (for example `lfo1_target_param`).
- `target_key` (parameter_picker, recommended): Companion key holding selected module target.
- `numeric_only` (parameter_picker, optional, default true): Restricts options to float/int parameters.

These map to knobs 1-8 in the Shadow UI for quick access.

#### Additional Type Examples

```json
{
  "capabilities": {
    "chain_params": [
      { "key": "root_note", "name": "Root", "type": "note", "mode": "multi", "min_note": 24, "max_note": 96 },
      { "key": "lfo_rate", "name": "Rate", "type": "rate", "include_bars": true, "bars_mode": "bars-every", "include_triplets": true },
      { "key": "sample_file", "name": "Sample", "type": "filepath", "root": "/data/UserData/UserLibrary/Samples", "filter": [".wav", ".aif"] },
      { "key": "start_ms", "name": "Start", "type": "wav_position", "display_unit": "ms", "mode": "start", "filepath_param": "sample_file", "min": 0, "max": 5000, "step": 1, "shift_increment_multiplier": 0.05 },
      { "key": "label", "name": "Label", "type": "string", "default": "Init" },
      { "key": "draw", "name": "Draw", "type": "canvas", "display_value_type": "percent", "canvas_script": "canvas.js#draw_overlay", "canvas_overlay": "draw_overlay", "show_footer": false }
    ]
  }
}
```

```json
{
  "ui_hierarchy": {
    "levels": {
      "root": {
        "params": [
          { "key": "sync", "name": "Sync", "type": "enum", "options": ["Off", "On"] },
          { "key": "lfo_rate", "name": "Rate", "visible_if": { "param": "sync", "equals": "On" } },
          { "level": "advanced", "label": "Advanced" }
        ]
      },
      "advanced": {
        "visible_if": { "param": "sync", "truthy": true },
        "params": [
          { "key": "label", "name": "Label", "type": "string" }
        ]
      }
    }
  }
}
```

#### An envelope that switches shape — `role: "mode"`

Some envelopes run the same knobs as two shapes — DR32's pads switch between **A-H-D** (a timed hold
at the peak, then decay to silence) and **A-S-R** (full level while the pad is held, then the Decay
knob is the release, and Hold does nothing). Put the switch in the envelope group as `role: "mode"`
with `span: false`, so it keeps its own cell and only lends the picture its value:

```json
{ "key": "env_mode", "type": "enum", "options": ["A-H-D", "A-S-R"],
  "viz": { "group": "amp", "role": "mode", "span": false } }
```

An option naming A-H-D (or `AHD`, `One Shot`, `Trigger`) draws attack, hold and decay; one naming
A-S-R (or `ASR`, `Gate`, `Sustain`) draws attack, a full-level sustain, and your `decay` (or
`release`) as the fall. Any other option draws the declared roles unchanged, and so does an older host.
Same as stock 1.5 (upstream #545).

#### A cell your module draws itself — `viz.kind: "custom:<name>"`

A knob cell can be drawn by the module instead of by a built-in widget: a
waveform, a mouth, a mode picture. Two halves, and both are required.

**1. Declare the kind on the parameter** in `capabilities.chain_params`:

```json
{ "key": "level", "name": "Level", "type": "float", "min": 0, "max": 1,
  "viz": { "kind": "custom:wtmeter" } }
```

`custom:` is a reserved prefix — no built-in kind will ever use it.

**2. Supply the drawer in `canvas.js`** in the module's own directory (the
file name is fixed; `canvas_script` does not change which file is read for
cells). It must assign `globalThis.canvas_overlay`:

```js
globalThis.canvas_overlay = {
    widgetKind: "custom:wtmeter",          // one kind, drawn by drawCell
    drawCell(ctx, { values, group }) {
        const v = Number(values[group.keys[0]]);
        ctx.fillRect(0, ctx.height - 1, ctx.width, 1, 1);
        /* ... */
    },
    // More than one kind: an array of names sharing drawCell (tell them apart
    // by group.keys), or an object giving each kind its own drawer:
    widgetKinds: { "custom:wtmode": { draw(ctx, payload) { /* ... */ }, nominal: null } },
};
```

**The rules a drawer lives under:**

- **The frame is the cell, not the screen.** `(0,0)` is the cell's top-left and
  `ctx.width` / `ctx.height` are the cell's; everything outside is clipped. Size
  against them — the same widget is handed many frame sizes. `ctx` offers
  `fillRect`, `setPixel`, `line`, `fillCircle`, `drawCircle`, `drawArc`,
  `print` and `textWidth` (`src/shared/param_pages/frame_ctx.mjs`).
- **You are given values; you cannot read them.** There is no `getParam` on the
  draw path — one read costs more than drawing the whole page. What a picture
  needs from a key with no cell on the page goes in `viz.extra_keys`. Those
  are read on the value rotation, a few times a second; declare one
  `"live": true` in its `chain_params` entry (a meter, a playhead) and its
  `<key>:effective` is also read every tick, handed to the widget in `values`.
  Live keys share one such read per tick and take turns, so declare only what
  animates. `live` applies to a widget's `viz.extra_keys`, not to a canvas
  page's own `extra_keys`.
- **The label is not yours.** The host draws every cell's label.
- **One strike.** A drawer that throws is disabled for the session and the
  built-in widget draws instead; the throw is in `debug.log`.

**When it is loaded.** `canvas.js` is read when the module editor opens on the
component, and only if a `chain_params` entry declares a `custom:` kind — a
module declaring none never has the file read. Once per module per visit to the
editor, never per frame; the script is evaluated with the host's own globals
saved and restored, so assigning `init`/`tick` there cannot break the host.

**Every failure draws something correct.** A kind that is not registered — a
typo, a missing or throwing `canvas.js`, no `drawCell` for the kind, or an
older host that has never heard of it — leaves the parameter to the built-in
widget it would otherwise get. So a broken widget looks like an ordinary dial;
check `debug.log` for a `widgets:` line naming the module and the reason. A
failed load is retried the next time the editor is opened, so a repaired file
needs no restart.

⚠ In dAVEBOx this is the module editor (Sound menu → a block → its pages).
Reference module: upstream `src/modules/audio_fx/widget-test/` (this fork keeps
its `module.json` + `canvas.js` as the test fixture
`davebox/tests/fixtures/widget-test/`).

### `max_param` is NOT supported — publish a real `max`

Some modules declare `"max_param": "preset_count"` (or similar) hoping the host
will resolve the bound at runtime. **Nothing has ever consumed it.** It is
parsed and then read by no one, in C or in JS.

It also *damaged* the parameter it decorated: the parser set an internal
`max_val = -1` marker that the chain host serialised literally, so a param
declaring `max_param` with no literal `max` published `{"min":0,"max":-1}` — an
inverted range. That marker is gone; a `max_param` declaration is now recorded
and otherwise inert, and your declared `max` survives.

It is deliberately not implemented, because the two real uses disagree about
what the referenced key means:

```
preset        max_param="preset_count"   wants count - 1
laneN_pulses  max_param="laneN_steps"    wants the value
```

Picking one convention would silently be wrong for the other, which is the exact
failure this field already caused once.

**Do this instead:** emit a real `max`. Every module using `max_param` builds its
`chain_params` string at runtime from `get_param`, so it already knows the number
at the moment it serialises:

```c
/* not: "min":0,"max_param":"preset_count"   */
offset += snprintf(buf + offset, buf_len - offset,
    "{\"key\":\"preset\",\"type\":\"int\",\"min\":0,\"max\":%d}",
    preset_count > 0 ? preset_count - 1 : 0);
```

A knob declared `0..9999` against 27 real presets is ~99.7% dead travel.

### Recognized Units

The shared shadow-UI formatter (`src/shared/param_format.mjs`) renders any
`chain_params` entry that declares a `unit` field consistently across modules.
Recognized units:

| Unit  | Behavior                                                 | Example display     |
|-------|----------------------------------------------------------|---------------------|
| `dB`  | Signed, decimals from `step` (fallback 1)                | `-6.0 dB`           |
| `Hz`  | Auto-scales to kHz at >= 1000                            | `440 Hz`, `1.50 kHz`|
| `ms`  | Non-negative, decimals from `step` (fallback 1)          | `12.5 ms`           |
| `sec` | Non-negative, decimals from `step` (fallback 3)          | `1.234 sec`         |
| `%`   | Values in `0..1` are scaled ×100; values >1 shown raw    | `50%`               |
| `st`  | Semitones; signed integer with explicit `+` prefix       | `+7 st`, `-3 st`    |
| `BPM` | Integer                                                  | `120 BPM`           |

Other unit strings are appended verbatim with a leading space (e.g. `unit:"cents"` → `"200 cents"`).

`display_format` (printf-style `.Nf` or `.N%`) overrides decimal selection but
still appends the unit suffix when present (e.g. `display_format:"%.2f"` with
`unit:"Hz"` → `"440.00 Hz"`).

For raw `set_param` writes the wire value never includes the unit suffix —
just the numeric string, with at least 3 decimals for floats.

#### `%` units and `max`

When using `unit:"%"`, **declare `max` explicitly** so the formatter knows
whether your raw values are normalized (`0..1`) or already in display range
(`0..100`). Without `max`, the default is `1` and the formatter scales by
×100 — a module that stores percentages as `0..100` and forgets `max:100`
will see `50` displayed as `5000%`.

#### Enum wire format

By default the formatter sends the option's numeric INDEX over the
`set_param` wire. If your DSP plugin only accepts the option's STRING label
(no `atoi` fallback in `set_param`), declare `options_as_string: true` on the
chain_params entry. The shadow UI's enum cycle path is independent of this
setting (it auto-detects from the plugin's `get_param` echo), so most modules
don't need to set it.

### `display: "big"` — a value that is read, not aimed

```json
{ "key": "cond", "name": "Condition", "type": "enum",
  "options": ["1:1", "1:2", "2:2", "3:4"], "display": "big" }
```

The cell draws the value in the big face instead of an arc or an enum square.
Small counted ints already get it without asking; this is for everything else
of the same shape — a trig condition, a swing percentage, a clip length.
Optional and inert when absent.

- It works on enums too, and draws the option (`short_options` first).
  Turning it raises no option panel: the cell already shows the answer.
- The text a host supplies through `formatValue` wins when it fits, so `54%`
  can carry its unit.
- **It must fit.** The face spells `0-9 + - : % / .` and the note names `A-G #`, and the widest thing the
  cell can ever show must fit in 30px. If it does not, the cell keeps the
  widget it would have had — an option list with a word in it stays an enum
  square — so a declaration can never smear into the next cell.

### `turn: "absolute"` — a two-option choice that has an order

A two-option enum drawn as a box TOGGLES on a turn, either way, because the box
shows a state and not a direction. If your two options are ordered — Chromatic
then In Key, Off then Latch — declare `"turn": "absolute"` and clockwise lands
on the second option and stays there, counter-clockwise on the first. It still
draws as the box; only the knob changes. Optional and inert when absent.

In a dAVEBOx session every two-option enum already turns by direction, so the
declaration lands exactly where it asks and an undeclared one does too.

### `peek: false` and `commit: "release"` — how an enum answers a turn

- **`"peek": false`** — turning this enum never raises the option panel over
  the page. For an enum whose cell already says everything (two short words
  that flip on the next detent).
- **`"commit": "release"`** — the cell, the header and the panel follow the
  knob, but the module is told only where the hand lets go (or after a second
  of stillness, if the knob's touch was never seen). For a key whose every
  value is a consequence rather than a position — a modulation target turned
  as an enum would otherwise re-route to every option it passes.

Both are optional and inert when absent. dAVEBOx's module editor honours all
four declarations above, as stock Schwung's knob grid does.

### Knob Acceleration

All chain / master-FX / slot / patch param knob edits share one acceleration
curve from `src/shared/knob_engine.mjs`. Modules don't opt in — every numeric
adjust path runs through the same engine.

| Time since last tick | Step divisor          |
|----------------------|-----------------------|
| First tick (cold)    | 1 (unscaled "click")  |
| < 50 ms              | 4 (fast sweep)        |
| 50 – 150 ms          | 8                     |
| > 150 ms             | 16 (fine control)     |
| > 2 seconds          | self-reset (staleness)|

`int` and `enum` params accumulate raw ticks until the divisor threshold,
then emit `floor(|accum| / divisor)` integer steps per call so a fast jog
sweep (batched delta) advances proportionally — a delta of 8 with divisor=4
emits 2 steps. `enum` types use a fixed `enum_divisor = 10` ticks per option
regardless of count — binary toggles and 47-option pickers feel equally
snappy.

The engine **self-resets** after a >2 second idle gap, so re-entering a
parameter editor after a long pause feels like a fresh edit rather than
continuing a stale acceleration curve. There's no JS-side lifecycle plumbing
to maintain — the engine handles it internally.

Default float step (when a chain_params entry doesn't declare `step`) is
`0.01`. Default int step is `1`. Modules that need a different feel should
declare `step` explicitly. (Note: this is half the previous default of
`0.02` for floats — most modules already declare step, so this is invisible
in practice.)

## Shared Utilities

Import path from modules: `../../shared/<file>.mjs`

| File | Contents |
|------|----------|
| `constants.mjs` | Hardware constants (pads, buttons, knobs), MIDI message types, colors |
| `input_filter.mjs` | Capacitive touch filtering, LED control, encoder delta decoding with acceleration |
| `menu_items.mjs` | Menu item types and factory functions |
| `menu_nav.mjs` | Menu input handling (jog wheel, arrows, back button) |
| `menu_stack.mjs` | Hierarchical menu navigation stack |
| `menu_render.mjs` | Menu rendering with scroll support |
| `menu_layout.mjs` | Title/list/footer menu layout helpers |
| `text_scroll.mjs` | Marquee scrolling for long text |
| `filepath_browser.mjs` | Reusable filesystem browser helpers for `chain_params` type `filepath` |
| `logger.mjs` | Unified logging utilities |
| `screen_reader.mjs` | Screen reader announce/announceMenuItem/announceView helpers |
| `sampler_overlay.mjs` | Quantized sampler UI overlay |
| `text_entry.mjs` | On-screen keyboard for text input |
| `store_utils.mjs` | Module Store catalog fetching and install/remove functions |
| `scrollable_text.mjs` | Scrollable text component |
| `sound_generator_ui.mjs` | Sound generator UI helpers |
| `knob_engine.mjs` | Knob turns to parameter values (`knobInit`, `knobStep`), for float, int and enum |
| `param_format.mjs` | Parameter values to display text and to `set_param` strings, using the `chain_params` metadata |
| `chain_ui_views.mjs` | Shadow UI view components |
| `parse_move_manual.mjs` | Move manual content parsing |

How this host honours them: every name Schwung exports from these files links here.
`menu_layout.mjs` draws this host's own look (a filled header bar, a text footer and scroll
arrows), so a Schwung-written screen keeps its layout but not upstream's pixels:
`drawMenuList({ ctx })` draws into the ctx it is given; `drawMenuFooter([...hints])` lays the
hints out from the left with a Back hint at the right edge; `drawMenuHeader`'s `inverted` changes
nothing (the header is already the filled band); `drawNamePreview` is the confirm dialog with
Edit / OK; `drawScrollbar` draws upstream's bar; `scrollable_text.visibleLinesFor` measures at
this file's 10px line pitch.
In a dAVEBOx session a module that draws its own grid with `param_pages` gets dAVEBOx's
automation lanes marked on it with no hook of its own (the circle dAVEBOx's editor draws: filled
= playing, empty = switched off); an `io.isAutomated` the module supplies itself keeps
Schwung's meaning and its 2x2 mark, and `drawAutomatedMark` is exported.

### Common Imports

```javascript
import {
    // Colors
    Black, White, LightGrey, BrightRed, BrightGreen,

    // MIDI message types
    MidiNoteOn, MidiNoteOff, MidiCC,

    // Hardware buttons (CC numbers)
    MoveShift, MoveMenu, MoveBack, MoveCapture,
    MoveUp, MoveDown, MoveLeft, MoveRight,
    MoveMainKnob, MoveMainButton,

    // Grouped arrays (preferred)
    MovePads,         // [68-99] all 32 pads
    MoveSteps,        // [16-31] all 16 step buttons
    MoveCCButtons,    // All CC button numbers
    MoveRGBLeds,      // All RGB LED addresses
    MoveWhiteLeds,    // All white LED addresses
} from '../../shared/constants.mjs';

// Usage:
if (MovePads.includes(note)) { /* handle pad */ }
const padIndex = note - MovePads[0];  // 0-31
```

### C Shared Utilities

For native code, shared headers are in `src/host/`:

| File | Contents |
|------|----------|
| `js_display.h/c` | Display primitives (set_pixel, draw_rect, print), font loading, QuickJS bindings |
| `shadow_constants.h` | Shadow mode shared memory names, buffer sizes, control structures |
| `plugin_api_v1.h` | DSP plugin interface |
| `audio_fx_api_v2.h` | Audio effects plugin interface |

## Help Content (help.json)

Modules can provide on-device help accessible from the Shadow UI's Help viewer (Shift+Vol+Menu → Help). Add a `help.json` file to your module's source directory.

### File Location

```
src/modules/your-module/
  module.json
  ui.js
  help.json          # Help content for the Help viewer
```

The host scans all installed module directories for `help.json` at runtime. Module help topics appear alphabetically in the "Modules" section of the Help viewer.

**In dAVEBOx** the same file is read for a module loaded in a slot: its sound editor's **Module**
page (the last page of the knob grid) offers a **Module Help** row, above Swap Module, only when the
module's `help.json` parses and has a non-empty top-level `children[]`. Click opens dAVEBOx's own
viewer: a topic list (jog picks, click opens), text pages the jog scrolls, Back climbs one level and
then returns to the Module page. Lines are drawn as written, never wrapped — keep each within
**124px** of the stock font (upstream's `tests/host/test_module_help_shape.sh` measures it; this
repo ships no module help since 2026-09-24). A file that names its topics anything but `children` shows no row at all.

### Format

Help content is a tree of sections and leaf topics:

```json
{
  "title": "Your Module",
  "children": [
    {
      "title": "Overview",
      "lines": [
        "Brief description",
        "of your module.",
        "",
        "Second paragraph",
        "with more detail."
      ]
    },
    {
      "title": "Controls",
      "children": [
        {
          "title": "Knob Mapping",
          "lines": [
            "Knob 1: Cutoff",
            "Knob 2: Resonance",
            "Knob 3: Attack",
            "Knob 4: Release"
          ]
        },
        {
          "title": "Other Settings",
          "lines": [
            "Detail about other",
            "settings here."
          ]
        }
      ]
    },
    {
      "title": "MIDI",
      "lines": [
        "MIDI behavior",
        "description."
      ]
    }
  ]
}
```

### Node Types

| Type | Fields | Description |
|------|--------|-------------|
| Branch | `title`, `children` | Navigable folder (shows as a list) |
| Leaf | `title`, `lines` | Scrollable text content |

- **Branch nodes** have a `children` array of other branch or leaf nodes. Nesting depth is unlimited.
- **Leaf nodes** have a `lines` array of strings displayed as scrollable text.

### Text Formatting Rules

The display is 128x64 pixels with a ~20 character line width. Pre-wrap your text accordingly:

- Keep lines to **20 characters or fewer**
- Use empty strings (`""`) for blank lines between paragraphs
- Indent continuation lines with a leading space for readability:
  ```json
  "lines": [
    "Knob 3: Contour",
    " (filter env depth)"
  ]
  ```

### Packaging

Include `help.json` in your build script so it ends up in the distributed tarball:

```bash
# In scripts/build.sh, after copying other files to dist/<id>/
[ -f src/help.json ] && cp src/help.json dist/<id>/help.json
```

The host discovers `help.json` automatically — no changes to `module.json` are needed.

### Recommended Sections

A typical module help file includes:

| Section | Content |
|---------|---------|
| Overview | What the module does, key features |
| Controls / Knob Mapping | Which knobs control which parameters |
| MIDI | MIDI behavior, supported CCs, channel info |
| Presets | List of factory presets (if applicable) |

## Example Modules

See these modules for reference:

- **chain**: Signal chain with synths, MIDI FX, and audio FX
- **dexed**: Dexed FM synthesizer with native DSP (loads .syx patches)
- **sf2**: SoundFont synthesizer with native DSP
- **m8**: MIDI translator (UI-only, no DSP)
- **controller**: MIDI controller with banks (UI-only)

## Signal Chain Module

The Signal Chain module allows combining MIDI sources, MIDI effects, sound generators, and audio effects into configurable patches.

### Chain Structure

```
[Input or MIDI Source] → [MIDI FX] → [Sound Generator] → [Audio FX] → [Output]
```

### Available Components

| Type | Components |
|------|------------|
| MIDI Sources | Sequencers or other modules referenced via `midi_source` |
| Sound Generators | Line In, SF2, Dexed, CLAP, plus any module marked `"chainable": true` with `"component_type": "sound_generator"` (for example `obxd`, `minijv`) |
| MIDI Effects | Chord (15 chord types with inversions, voicings, strum), Arpeggiator (off, up, down, up_down, random with BPM/division/sync), Velocity Scale (min/max velocity mapping), plus external MIDI FX via Module Store |
| Audio Effects | Freeverb (reverb), CLAP effects, plus external audio FX via Module Store (CloudSeed, PSXVerb, Tapescam, etc.) |

### CLAP Host Module

The CLAP module (separate repo: `move-anything-clap`) hosts arbitrary CLAP audio plugins:

- Place `.clap` plugin files in `/data/UserData/schwung/modules/clap/plugins/`
- Plugins are discovered at load time
- Use jog wheel to browse plugins, encoders to control parameters
- CLAP synths work as sound generators in Signal Chain
- CLAP effects can be used in the audio FX slot

### Patch Files

Patches are stored in `/data/UserData/schwung/patches/` on the device as JSON:

```json
{
    "name": "Arp Piano Verb",
    "version": 1,
    "chain": {
        "input": "pads",
        "midi_fx": {
            "arp": {
                "mode": "up",
                "bpm": 120,
                "division": "8th"
            }
        },
        "synth": {
            "module": "sf2",
            "config": {
                "preset": 0
            }
        },
        "midi_source": {
            "module": "sequencer"
        },
        "audio_fx": [
            {
                "type": "freeverb",
                "params": {
                    "room_size": 0.8,
                    "wet": 0.3
                }
            }
        ]
    }
}
```

JavaScript MIDI FX can be added per patch:

```json
"midi_fx_js": ["octave_up", "fifths"]
```

### Line In Sound Generator

The Line In sound generator passes external audio through the chain for processing:

```json
{
    "name": "Line In + Reverb",
    "chain": {
        "synth": {
            "module": "linein",
            "config": {}
        },
        "audio_fx": [
            {"type": "freeverb", "params": {"wet": 0.4}}
        ]
    }
}
```

Note: Audio input routing depends on the last selected input in the stock Move interface.

## Audio FX Plugin API

Audio effects use an in-place processing API. The v2 API supports multiple instances:

**Filename:** When loaded inside Signal Chain, the chain host expects the shared library at `modules/audio_fx/<id>/<id>.so` — it does not read `module.json`'s `dsp` field. Name your audio FX shared library `<module-id>.so` (e.g. `freeverb.so`, `cloudseed.so`), not `dsp.so`.

```c
typedef struct audio_fx_api_v2 {
    uint32_t api_version;
    void* (*create_instance)(const char *module_dir, const char *config_json);
    void (*destroy_instance)(void *instance);
    void (*process_block)(void *instance, int16_t *audio_inout, int frames);
    void (*set_param)(void *instance, const char *key, const char *val);
    int (*get_param)(void *instance, const char *key, char *buf, int buf_len);
    void (*on_midi)(void *instance, const uint8_t *msg, int len, int source);  // Optional
} audio_fx_api_v2_t;

// Entry point
audio_fx_api_v2_t* move_audio_fx_init_v2(const host_api_v1_t *host);
```

The `on_midi` callback is optional (can be NULL). Implement it to receive MIDI from capture rules or other sources.

## MIDI FX Plugin API

MIDI effects transform or generate MIDI messages. They use a separate API defined in `src/host/midi_fx_api_v1.h`:

```c
typedef struct midi_fx_api_v1 {
    uint32_t api_version;  /* Must be 1 (MIDI_FX_API_VERSION) */

    void* (*create_instance)(const char *module_dir, const char *config_json);
    void (*destroy_instance)(void *instance);

    /* Transform incoming MIDI. Returns number of output messages (0 = swallow, >1 = expand).
     * out_msgs: array of 3-byte MIDI messages
     * max_out: maximum output messages (MIDI_FX_MAX_OUT_MSGS = 16) */
    int (*process_midi)(void *instance,
                        const uint8_t *in_msg, int in_len,
                        uint8_t out_msgs[][3], int out_lens[],
                        int max_out);

    /* Time-based generation (e.g., arpeggiator). Called each audio block.
     * Returns number of output messages to inject. */
    int (*tick)(void *instance,
                int frames, int sample_rate,
                uint8_t out_msgs[][3], int out_lens[],
                int max_out);

    void (*set_param)(void *instance, const char *key, const char *val);
    int (*get_param)(void *instance, const char *key, char *buf, int buf_len);
} midi_fx_api_v1_t;

// Entry point
midi_fx_api_v1_t* move_midi_fx_init(const host_api_v1_t *host);
```

**Key differences from sound generators and audio FX:**

- `process_midi()` transforms incoming MIDI — can output 0 (swallow), 1 (pass/modify), or multiple messages (e.g., chord generates multiple notes)
- `tick()` handles time-based generation (e.g., arpeggiator note sequencing) — called every audio block
- No `render_block()` — MIDI FX don't process audio
- Maximum 2 native MIDI FX per chain (`MAX_MIDI_FX`)
- Maximum 16 output messages per `process_midi()` call (`MIDI_FX_MAX_OUT_MSGS`)

### Building MIDI FX

MIDI FX are built identically to other native plugins:

```bash
"${CROSS_PREFIX}gcc" -g -O3 -shared -fPIC \
    src/modules/midi_fx/your-fx/dsp/your_fx.c \
    -o build/modules/midi_fx/your-fx/dsp.so \
    -Isrc
```

### Built-in MIDI FX

| Module | ID | Description |
|--------|----|-------------|
| Chord | `chord` | Chord generator (15 types, inversions, voicings, strum) |
| Arpeggiator | `arp` | Arpeggiator (up, down, up_down, random with tempo sync) |
| Velocity Scale | `velocity_scale` | Velocity range mapping (min/max) |

### Where a MIDI FX's output goes

A MIDI FX's output goes to its own slot's synth.

| Chain key (bare, per slot) | Values | What it adds |
|---|---|---|
| `midi_fx_pre_mode` | `0` Post (default) / `1` Pre | Pre also injects the output into Move's own MIDI input on the slot's receive channel, so Move's native track plays (and can record) it. |

`midi_fx_pre_mode` is saved with the slot and kept when the MIDI FX is swapped.
`midi_fx:pre_capable` reads `1` when the loaded MIDI FX declares
`capabilities.pre_capable`.

In a dAVEBOx session the host can also hand a MIDI FX's output to the session's
sequencer. That is a host mechanism, not something a MIDI FX declares or needs to
know about: a MIDI FX written for Schwung is already compatible.

### MIDI FX module.json Example

```json
{
    "id": "velocity_scale",
    "name": "Velocity Scale",
    "abbrev": "VS",
    "version": "0.1.0",
    "builtin": true,
    "capabilities": {
        "chainable": true,
        "component_type": "midi_fx",
        "ui_hierarchy": {
            "levels": {
                "root": {
                    "name": "Velocity Scale",
                    "params": [
                        {"key": "min", "name": "Min", "type": "int", "min": 1, "max": 127},
                        {"key": "max", "name": "Max", "type": "int", "min": 1, "max": 127}
                    ],
                    "knobs": ["min", "max"]
                }
            }
        }
    }
}
```

## Host API (Passed to Plugins)

All plugin init functions receive a `host_api_v1_t` struct providing access to host services:

```c
typedef struct host_api_v1 {
    uint32_t api_version;

    /* Audio constants */
    int sample_rate;         /* 44100 */
    int frames_per_block;    /* 128 */

    /* Direct mailbox access (use with care) */
    uint8_t *mapped_memory;
    int audio_out_offset;    /* Offset to audio output in mailbox */
    int audio_in_offset;     /* Offset to audio input in mailbox */

    /* Logging */
    void (*log)(const char *msg);

    /* MIDI send functions
     * msg: 4-byte USB-MIDI packet [cable|CIN, status, data1, data2]
     * Returns: bytes queued, or 0 on failure */
    int (*midi_send_internal)(const uint8_t *msg, int len);
    int (*midi_send_external)(const uint8_t *msg, int len);

    /* Slot-addressed internal send: deliver to one chain slot (0-based),
     * bypassing receive-channel matching. Same message form as
     * midi_send_internal; system realtime broadcasts identically (transport
     * has no slot). Forward-channel remap and transpose still apply on
     * delivery. NULL if the host doesn't support slot-addressed dispatch.
     * (Declared at +168 in plugin_api_v1.h, after a NULL run at +120 that
     * keeps upstream's geometry — see that header before adding a field.) */
    int (*midi_send_internal_slot)(int slot, const uint8_t *msg, int len);

    /* Clock status for sync-aware plugins */
    int (*get_clock_status)(void);

    /* Transport beat position for phase-locked sync. Beats elapsed since the
     * active transport's start, derived from 24-PPQN MIDI clock and
     * interpolated per audio block, tracking whichever transport is playing —
     * Move's native sequencer (cable-0 clock) or an internal overtake
     * sequencer that emits clock (e.g. movy). Returns < 0 when no transport is
     * running (callers should fall back, e.g. free-run an LFO). Use this
     * instead of accumulating phase from get_bpm() to stay drift-free and
     * bar-aligned. May be NULL on older hosts — always guard. Appended 2026-07. */
    double (*get_beat_position)(void);
} host_api_v1_t;
```

**`get_bpm()` is steady.** On a steady tempo it returns the same value on every
call, so it is safe to derive a delay time from it every block. While a clock
runs (Move's transport, or an internal overtake sequencer's), that clock is
**measured over a 16-beat window in sample time and held**: the value moves
only when the window disagrees with it by more than the window can be wrong
(~0.1 % at 120 BPM). A step change lands within about a beat. It used to time
each beat of Move's clock on the wall clock, which can only see a tick in the
SPI frame it arrives in — a steady 120 BPM read 120.19, 119.49, 120.19 … — and
a tempo-synced delay bent its pitch on every change while Move played.

**Tempo while stopped:** `get_bpm()` retains the last-playing transport's tempo
after it stops (so a synced LFO that switches from phase-lock to free-run keeps
the same rate). It updates from emitted clock, so changing an internal
sequencer's tempo while it is *stopped* is not reflected until it plays again.

## Audio Specifications

- Sample rate: 44100 Hz
- Block size: 128 frames
- Latency: ~3ms
- Format: Stereo interleaved int16

## Shadow Mode Integration

Shadow Mode runs custom signal chains alongside stock Ableton Move. Your modules are **automatically available** in shadow mode without any additional work - no recompilation required.

### How It Works

Shadow mode loads the chain module and patches. When you install a module via Module Store (or manually copy it to the modules directory), it becomes available in Shadow Mode.

Modules and patches are read from:
- Modules: `/data/UserData/schwung/modules/`
- Patches: `/data/UserData/schwung/patches/`

### Making Your Module Shadow-Compatible

If your module is chainable (sound generator or audio FX), it works in shadow mode automatically. Ensure your `module.json` has:

```json
{
    "capabilities": {
        "chainable": true,
        "component_type": "sound_generator"
    }
}
```

Valid `component_type` values for chainable modules:
- `sound_generator` - Synths and samplers
- `audio_fx` - Audio effects

### Creating Shadow Chain Patches

Patches are JSON files in `/data/UserData/schwung/patches/`. To create a patch using your module:

```json
{
    "name": "My Synth + Reverb",
    "version": 1,
    "chain": {
        "input": "pads",
        "synth": {
            "module": "your-module-id",
            "config": {
                "preset": 0
            }
        },
        "audio_fx": [
            {
                "type": "freeverb",
                "params": {
                    "room_size": 0.7,
                    "wet": 0.25
                }
            }
        ]
    }
}
```

The `module` field must match the `id` in your module's `module.json`.

### Shadow Mode MIDI Routing

Each shadow slot listens on a configurable MIDI channel (default 1-4):

| Shadow Slot | Default Channel |
|-------------|-----------------|
| Slot A | Ch 1 |
| Slot B | Ch 2 |
| Slot C | Ch 3 |
| Slot D | Ch 4 |

**Forward Channel:** Some synths need MIDI on a specific channel regardless of slot. Configure via the slot's "Forward Ch" setting:
- **Auto**: Pass MIDI through on the receive channel (default)
- **1-16**: Remap all MIDI to that specific channel before sending to the synth

Each shadow slot can load a different chain patch. Slot settings and synth states persist across restarts.

### Making a module compatible with Module Presets

The shadow UI lets users save/recall **module presets** — per-component snapshots of a
single chain component's state (one synth's patch, one FX's setting), independent of the
whole-chain patch. The feature is **generic and needs no per-module code**: it captures and
restores the same opaque `state` blob the host already uses for per-slot autosave. A module
is preset-compatible as long as it honors that state contract:

- `get_param("state", buf, len)` returns the module's **full, self-contained** state
  (everything needed to reproduce the current sound — not a reference/index into a bank).
- `set_param("<prefix>:state", blob)` restores it. The host drives recall through the
  verified slot-load restore path; `<prefix>` is the component slot (`synth`, `fx1`..`fxN`,
  or `midi_fx1`) and is supplied by the host.

Modules that already support per-slot autosave get module presets for free. A module that
doesn't expose a self-contained `state` (or that returns a referential blob) won't produce a
usable preset, so make `state` round-trip-complete. (User-facing usage is covered in the
manual.)

### Testing Shadow Mode

Test your module on stock Schwung, following upstream's instructions. To check
it in a dAVEBOx session as well, install it through Schwung, launch dAVEBOx SA
from Schwung's Tools menu, and load it on a track from TRACK CONFIG.

### Capture Rules

Chain patches can capture specific Move controls exclusively. When a slot with capture rules is focused in the shadow UI, captured controls are blocked from reaching Move and routed to the slot's DSP.

**Patch-level capture:**

```json
{
    "name": "Performance Effect",
    "synth": { "module": "sf2" },
    "audio_fx": [{ "type": "freeverb" }],
    "capture": {
        "groups": ["steps"]
    }
}
```

**Capture format:**

```json
{
    "capture": {
        "groups": ["steps", "pads"],
        "notes": [60, 61, 62],
        "note_ranges": [[68, 75]],
        "ccs": [118, 119],
        "cc_ranges": [[100, 110]]
    }
}
```

All fields are optional and combine as a union.

**Control group aliases:**

| Alias | Type | Values | Description |
|-------|------|--------|-------------|
| `pads` | notes | 68-99 | 32 performance pads |
| `steps` | notes | 16-31 | 16 step sequencer buttons |
| `tracks` | CCs | 40-43 | 4 track buttons |
| `knobs` | CCs | 71-78 | 8 encoders (relative) |
| `knobs_abs` | CCs | 102-109 | 8 knobs (absolute 0-127, scaled to assigned param range) |
| `jog` | CC | 14 | Main encoder |

**Module-level capture (for Master FX):**

Audio FX modules can define capture rules in their `module.json`:

```json
{
    "id": "perfverb",
    "capabilities": {
        "component_type": "audio_fx",
        "capture": {
            "groups": ["steps"]
        }
    }
}
```

**Note:** Audio FX modules that want to receive captured MIDI must implement `on_midi` in their API. If `on_midi` is NULL, captured MIDI is blocked from Move but not routed to the FX.

### Shadow Mode Configuration

Shadow slot configuration is stored in `/data/UserData/schwung/shadow_chain_config.json`:

```json
{
    "patches": [
        { "name": "SF2 + Freeverb", "channel": 5 },
        { "name": "Dexed + Freeverb", "channel": 6 },
        { "name": "OB-Xd + Freeverb", "channel": 7 },
        { "name": "Mini-JV + Freeverb", "channel": 8 }
    ]
}
```

The shadow UI updates this file when you select patches for each slot.

## Overtake Modules

Overtake modules take complete control of Move's UI while running in shadow mode. Unlike regular shadow mode (which displays a custom UI alongside Move), overtake modules fully replace Move's display and control all LEDs.

### Configuration

Set `component_type: "overtake"` in module.json:

```json
{
    "id": "controller",
    "name": "MIDI Controller",
    "version": "1.0.0",
    "component_type": "overtake",
    "ui": "ui.js",
    "api_version": 2
}
```

Overtake modules appear in a dedicated section of the shadow UI menu.

### Lifecycle

When an overtake module is loaded:

1. **LED Clearing**: The host progressively clears all LEDs (pads, steps, buttons, knob indicators)
2. **Loading Screen**: "Loading..." is displayed during LED clearing
3. **Deferred Init**: After ~500ms delay, the module's `init()` is called
4. **Module Takes Over**: Module controls display and all LEDs

The progressive LED clearing prevents MIDI buffer overflow (the buffer holds ~64 packets).

#### Optional lifecycle hooks

Beyond `init()`, `tick()`, and `onMidiMessageInternal()`/`onMidiMessageExternal()`, overtake modules may define two optional hooks:

- `globalThis.onUnload()` — called once when the module is being torn down. Use it to release resources or persist state.
- `globalThis.onResume()` — called once each time a suspended `suspend_keeps_js` overtake module is brought back to the foreground. It is **not** called on first load (`init()` handles that). While the module was backgrounded its hardware LEDs were cleared, so the typical use is to invalidate any on-change LED delta-cache and force a full repaint on the next `tick()`. Both hooks are opt-in: modules that do not define them are unaffected.

### Host-Level Escape

The host provides a built-in escape mechanism that always works, regardless of module implementation:

**Shift + Volume Touch + Jog Click** exits any overtake module

The host tracks shift and volume touch state locally (not relying on the shim's tracking, which doesn't work in overtake mode) to ensure the escape always functions.

### Progressive LED Handling

The MIDI output buffer is limited (~64 packets). Sending all LED commands at once causes buffer overflow. Use progressive LED handling:

**In the host (LED clearing):**
```javascript
const LEDS_PER_BATCH = 20;
let ledClearIndex = 0;

function clearLedBatch() {
    // Clear 20 LEDs per frame until done
    // Covers: pads (68-99), steps (16-31), buttons, knob indicators
}
```

**In your module (initialization):**

Use the shared `setLED()` and `setButtonLED()` from `input_filter.mjs` — they provide caching (skip duplicate sends) and correct MIDI packet formatting:

```javascript
import {
    MoveBack, MoveCapture, MoveUndo, MoveLoop, MoveCopy, MoveMute, MoveDelete,
    MovePads, White, DarkGrey,
    WhiteLedDim, WhiteLedMedium, WhiteLedBright
} from '/data/UserData/schwung/shared/constants.mjs';

import { setLED, setButtonLED } from '/data/UserData/schwung/shared/input_filter.mjs';

let ledInitPending = false;
let ledInitIndex = 0;
const LEDS_PER_FRAME = 8;

globalThis.init = function() {
    ledInitPending = true;
    ledInitIndex = 0;
};

function setupLedBatch() {
    const leds = [];
    // Button LEDs (CC-based) — use setButtonLED
    leds.push({ type: 'cc', id: MoveBack, color: WhiteLedDim });
    leds.push({ type: 'cc', id: MoveCapture, color: WhiteLedDim });
    // Pad LEDs (note-based) — use setLED
    for (const pad of MovePads) {
        leds.push({ type: 'note', id: pad, color: DarkGrey });
    }

    const end = Math.min(ledInitIndex + LEDS_PER_FRAME, leds.length);
    for (let i = ledInitIndex; i < end; i++) {
        if (leds[i].type === 'cc') setButtonLED(leds[i].id, leds[i].color);
        else setLED(leds[i].id, leds[i].color);
    }
    ledInitIndex = end;
    if (ledInitIndex >= leds.length) ledInitPending = false;
}

globalThis.tick = function() {
    if (ledInitPending) {
        setupLedBatch();
    }
    drawUI();
};
```

**Important:** Always use the shared `setLED()` and `setButtonLED()` from `input_filter.mjs` rather than calling `move_midi_internal_send()` directly. The shared helpers handle LED caching and correct USB-MIDI cable byte formatting. Use absolute import paths (`/data/UserData/schwung/shared/...`) for module location independence.

### LED Addresses

When clearing or setting LEDs, address both note-based and CC-based LEDs:

| Type | Addressing | Values |
|------|-----------|--------|
| Pads | Notes | 68-99 |
| Steps | Notes | 16-31 |
| Knob touch | Notes | 0-7 |
| Step icons | CCs | 16-31 |
| Track buttons | CCs | 40-43 |
| Shift | CC | 49 |
| Menu/Back/Capture | CCs | 50-52 |
| Up/Down | CCs | 54-55 |
| Undo/Loop/Copy | CCs | 56, 58, 60 |
| Left/Right | CCs | 62-63 |
| Knob indicators | CCs | 71-78 |
| Play/Rec | CCs | 85-86 |
| Mute | CC | 88 |
| Record/Delete | CCs | 118-119 |

### MIDI Routing

In overtake mode:
- All internal MIDI is passed to the module's `onMidiMessageInternal`
- External MIDI is passed to `onMidiMessageExternal`
- The host intercepts Shift+Vol+Jog before the module sees it (for escape)
- Modules can send MIDI out via `move_midi_external_send` and `move_midi_internal_send`

### Example: MIDI Controller

The built-in MIDI Controller module (`src/modules/controller/`) demonstrates overtake patterns:

- 16 banks of pad/knob mappings
- Step buttons switch banks
- Jog wheel and Up/Down buttons for octave shift
- Progressive LED initialization
- Dynamic C note highlighting based on octave

## Publishing to Module Store

Modules are published to Schwung's Module Store, following upstream's guide:
<https://github.com/charlesvestal/schwung/blob/main/BUILDING.md#module-store-and-releasejson>
(release tarball, catalog entry, `release.json`). A
dAVEBOx session plays whatever Schwung has installed, so there is no separate
listing or release step for this host.
