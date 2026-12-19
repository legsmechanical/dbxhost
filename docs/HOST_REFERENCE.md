# dbxhost — host reference

dbxhost is a fork of the Schwung host that runs dAVEBOx SA sessions. It is
launched from, and depends on, a stock Schwung install: it plays the modules,
presets and samples installed there. Modules are Schwung modules — see the
header of `docs/MODULES.md`.

Extracted from `CLAUDE.md` on 2026-09-09 to keep that file the RULES a session must follow, not the reference it occasionally needs. Nothing here changed in the move.

⚠ Deeper treatments live beside this file: `ARCHITECTURE.md`, `SPI_PROTOCOL.md`, `REALTIME_SAFETY.md`, `MODULE_BUSES.md`, `PARAM_PAGES.md`, `CORUN.md`, `API.md`.

## Architecture

```
Host (schwung):
  - Owns /dev/ablspi0.0 for hardware I/O
  - Embeds QuickJS for JS execution
  - Manages module discovery and lifecycle
  - Routes MIDI to JS UI and DSP plugin

Modules (src/modules/<id>/):
  module.json       # Required - metadata and capabilities
  ui.js             # JavaScript UI
  ui_chain.js       # Optional Signal Chain UI shim
  dsp.so            # Optional native DSP plugin
```

Key sources: `src/schwung_host.c` (host runtime), `src/schwung_shim.c` (LD_PRELOAD shim), `src/host/module_manager.c`, `src/host/menu_ui.js`, `src/host/plugin_api_v1.h`.

Built-in modules: `chain`, `file-browser`, `song-mode`, `wav-player`.
Source-only (not built or shipped; kept as documented examples): `controller` (superseded by catalog `control`), `tools/{seq,config}-test`.

### JS Module Lifecycle

Every UI module exports four globals:

```javascript
globalThis.init = function() { }                        // Once on load
globalThis.tick = function() { }                        // ~44x/sec (128 frames @ 44.1kHz)
globalThis.onMidiMessageInternal = function(data) { }   // Move hardware MIDI
globalThis.onMidiMessageExternal = function(data) { }   // External USB MIDI (overtake only)
```

`data` is a Uint8Array `[status, cc/note, value]`. Filter noise with `shouldFilterMessage()` from `input_filter.mjs`.

Loading styles:
- `host_load_module(id)` — full load (DSP + UI), auto-calls `init()`
- `host_load_ui_module(path)` — UI-only; caller captures globals and calls `init()` (used by Chain)
- `shadow_load_ui_module(path)` — Overtake modules; deferred `init()` after LED clearing

See `docs/API.md` for full display, LED, MIDI API.

### Module Categorization

`component_type` in module.json determines menu placement: `featured`, `sound_generator`, `audio_fx`, `midi_fx`, `utility`, `overtake`, `tool`, `system`.

### Plugin API

**v2 (recommended, multi-instance, required for Signal Chain)** — see `src/host/plugin_api_v1.h`:

```c
typedef struct plugin_api_v2 {
    uint32_t api_version;              // Must be 2
    void* (*create_instance)(const char *module_dir, const char *json_defaults);
    void (*destroy_instance)(void *instance);
    void (*on_midi)(void *instance, const uint8_t *msg, int len, int source);
    void (*set_param)(void *instance, const char *key, const char *val);
    int (*get_param)(void *instance, const char *key, char *buf, int buf_len);
    void (*render_block)(void *instance, int16_t *out_lr, int frames);
} plugin_api_v2_t;
extern "C" plugin_api_v2_t* move_plugin_init_v2(const host_api_v1_t *host);
```

**v1 (deprecated, singleton)** — kept for legacy modules. Audio: 44100 Hz, 128 frames/block, stereo interleaved int16.

### JS Host Functions

Module management: `host_list_modules`, `host_load_module`, `host_load_ui_module`, `host_unload_module`, `host_return_to_menu`, `host_module_set_param/get_param/send_midi`, `host_is_module_loaded`, `host_get_current_module`, `host_rescan_modules`, `host_get_module_metadata(id)`.

Volume / settings: `host_get_volume`, `host_set_volume`, `host_get_setting/set_setting/save_settings/reload_settings` (keys: `velocity_curve`, `aftertouch_enabled`, `aftertouch_deadzone`).

Jack state (for feedback gate): `host_speaker_active()` (true = speakers, false = headphones), `host_line_in_connected()`.

Display: `host_flush_display`, `host_set_refresh_rate(hz)`, `host_get_refresh_rate`.

Filesystem: `host_file_exists`, `host_read_file`, `host_write_file`, `host_http_download`, `host_extract_tar(_strip)`, `host_ensure_dir`, `host_remove_dir`.

Tool lifecycle: `host_exit_module()`. MIDI injection: `move_midi_inject_to_move([type, status, d1, d2])`. Sampler: `host_sampler_start(path)`, `host_sampler_stop()`, `host_sampler_is_recording()`.

CC 79 is the host volume knob by default. Modules can claim it via `capabilities.claims_master_knob: true`.

### Shared JS Utilities (`src/shared/`)

`constants.mjs` (MIDI/LED), `input_filter.mjs` (touch filtering, delta decoding, LED helpers), `menu_layout/render/nav/items/stack.mjs`, `screen_reader.mjs`, `store_utils.mjs`, `filepath_browser.mjs`, `text_entry.mjs`, `sampler_overlay.mjs`, `feedback_gate.mjs`.


## Move Hardware MIDI

Pads notes 68–99. Steps notes 16–31. Tracks CCs 40–43 (**reversed**: CC43=Track1, CC40=Track4). Key CCs: 3 (jog click), 14 (jog turn), 49 (shift), 50 (menu), 51 (back), 71–78 (knobs). Notes 0–9: capacitive knob touch (filter if unused).


## Bluetooth LE MIDI (`seq-midi-bridge`)

Only where the unit has a Bluetooth controller and BlueZ (a stock Move has neither). `bluetoothd`
exposes each connected BLE-MIDI device as an ALSA sequencer client; `seq-midi-bridge`
(`src/host/seq_midi_bridge.c`, started by `standalone/scripts/launch.sh`) owns one duplex sequencer
port, `Move:External MIDI`, and keeps it subscribed to every client `bluetoothd` owns.

- **Out:** it follows the shim's MIDI_OUT stream (`test-stream-midi-out`, the ring the test daemon
  reads) with its own cursor and forwards the **cable-2** packets — whatever is leaving on USB-A
  also leaves over Bluetooth. Readers never write the ring, so the bridge and the test daemon can
  follow it at once; the bridge re-asserts the ring's `enabled` flag because the daemon clears it.
- **In:** channel voice messages are pushed as cable-2 packets into the external MIDI input ring
  (`ext-midi-in`, `src/host/ext_midi_in.h`). The shim replays each onto the two routes a hardware
  cable-2 event takes: to the module on screen (the same publish as the hardware scan, so a module
  receives it as external MIDI), and to Move through the inject ring — the mailbox MIDI_IN itself
  cannot be written. Both legs apply the cable-2 channel remap, because a hardware event is
  remapped in place before either reader sees it: a module that filters on the remapped channel
  would otherwise accept a note from USB and drop the same note from Bluetooth. Not replayed to chain slots outside
  overtake.
- Channel voice both ways, plus clock/start/continue/stop outbound. **SysEx is not bridged.**
- The bridge follows both segments by name and re-attaches when the launcher recreates them; a
  fresh input ring is left alone for a second so the shim can initialize it.
- Pairing is done with `bluetoothctl` on the unit (`scan le`, `pair`, `trust`, `connect`); a trusted
  device reconnects on its own. `--any-client` bridges every user-space sequencer client, for
  testing with `aseqdump`/`aplaymidi`.

BLE-MIDI timing follows the connection interval (several milliseconds of jitter): fine for notes
and controllers, poor as a clock source.

## Surface input from the browser (`remote-surface`)

The remote editor's HUD sends the HARDWARE gesture a click stands for — knob detents
with the knob's touch held, a pad's note, Shift + a jog turn — over the `/ws/remote-ui` socket as
`{"type":"surface","pkts":[[status,d1,d2],…]}`. The manager (`schwung-manager/shmsurface.go`) pushes
them as cable-0 packets on the `remote-surface` ring, and the shim replays them in the overtake scan
by the same function as the test bus's `test-inject-ui` ring (`replay_surface_ring`): published to
the shadow UI, note events handed to the overtake DSP, an injected Shift mirrored into
`shift_held`. So the module runs its own input handlers and nothing is re-implemented in the page.

- **Overtake only**, and **never Move's inject ring**: that one carries dAVEBOx's own note output.
  Outside overtake the ring is emptied, not kept (`remote_surface_drop`): a press made while Move's
  own UI is up goes nowhere, as a hand's would go to Move, instead of firing later in a burst.
- **Paced in the manager.** A press or a release is kept 30 ms from the packets either side of it
  (a run of encoder or jog detents goes together); a module reads a press and release inside one of
  its frames as nothing. The page paces too, but the network can bunch what it sent.
- **The manager's own pages only.** A connection whose `Origin` is not the address it reached the
  manager by, on a local name or address, may not send surface packets (`surfaceOriginOK`) — any
  website open on the same WiFi could otherwise press the Move. No `Origin` (a script) is allowed.
- **Validated twice** (`src/host/remote_surface.h`, mirrored in Go), because the producer faces the
  network: cable 0, channel 1, note on/off for the touch sensors (0–9), steps (16–31) and pads
  (68–99), CCs for the encoders, the jog and the buttons — never the master knob (79) or plug detect.
- **Nothing is left held.** The manager records what each page holds down and releases it when the
  page's socket closes, and while a page holds anything it pings it — one that stops answering (a
  phone off the WiFi sends no close) is closed within ~12 s and released. The page releases on
  pointer up / cancel and when it loses focus.


## SPI Protocol

`/dev/ablspi0.0`, 768-byte transfers at 20 MHz, mmap'd to 4096.

```
TX (offset 0):                       RX (offset 2048):
  0     MIDI OUT: 20 × 4 bytes        2048  MIDI IN: 31 × 8 bytes
  80    Display status + data         2296  Display status
  256   Audio OUT: 128 stereo int16   2304  Audio IN: 128 stereo int16
```

**Critical:** MIDI_IN events are **8 bytes** (4-byte USB-MIDI + 4-byte timestamp), MIDI_OUT events are 4 bytes. Injecting 4-byte events into MIDI_IN → misalignment → SIGABRT.

Cable numbers: 0 = internal hw, 2 = external USB, 14 = system, 15 = SPI protocol. See `docs/SPI_PROTOCOL.md`.

### A zeroed MIDI_IN slot is a TERMINATOR, not a hole

MIDI_IN is **31 x 8 = 248 bytes** — not `MIDI_BUFFER_SIZE` (256), which runs one
slot into the RX display-status word at +248. Bound every 8-stride walk with
`SHADOW_MIDI_IN_BYTES` (`src/host/shadow_midi_filter.h`).

Move's firmware reads MIDI_IN **until the first empty slot** (cable, CIN and all
three payload bytes zero — `schwung_usb_midi_msg_is_empty`). So suppressing an
event by zeroing its slot in place does not punch a hole, it plants an
end-of-list marker and **everything behind it is invisible to Move for that
frame**.

That is a real stuck-note bug, not a theoretical one. Knob CCs 71-78, knob-touch
notes 0-9, jog, Back and Menu are filtered on every event while the shadow UI is
up; spin a knob with pads held and the pad note-off lands behind a terminator.
Move keeps the pad lit and its instrument sounding — **and so does the slot
synth, because chain slots are fed from Move's MIDI_OUT echo, not from MIDI_IN.**
One drop, two stuck consumers, with the note-off sitting present and correctly
ordered in the raw hardware mailbox the whole time. That last part is what makes
this look like it must be somewhere else; it isn't.

`shadow_midi_in_compact()` (`src/host/shadow_midi_filter.c`) closes the gaps and
runs **last** in `shim_post_transfer` — the blocking sites above it pair `sh[j]`
with `hw[j]` by index, so nothing may move while they run. Zero a slot after it
and the bug is back; `tests/host/test_midi_in_compact_call_site.sh` fails on
exactly that.

Compaction is safe because events already shift between slots across frames —
which is why the dedup rings key on content + timestamp rather than position.
The old "never compact MIDI_IN (SIGABRT)" note came from the RTP-MIDI WIP, which
walked MIDI_IN at a **4-byte stride**, i.e. shifted events by half an event, and
never stabilised for reasons it recorded as unknown.

**Nothing may walk MIDI_IN at a 4-byte stride.** Two places still do
(`shadow_forward_external_cc_to_out` and `shadow_forward_midi`, both in
`shadow_midi.c`); they read timestamps as packets and are unfixed.


## Deployment Layout

```
/data/UserData/schwung/
  schwung                # Host binary
  schwung-shim.so        # Shim (also /usr/lib/)
  host/menu_ui.js
  shared/
  stt/                   # speech-to-text helper + runtime + model (dictation)
  dictation/             # dictation scratch: <id>.wav/.go/.cancel/.json, helper.log
  modules/
    chain/                          # Built-in
    sound_generators/<id>/          # External (by component_type)
    audio_fx/<id>/, midi_fx/<id>/, tools/<id>/
```

Device: `ssh ableton@move.local`. Stock firmware preserved at `/opt/move/MoveOriginal`.


## Gain Staging (MFX ME-Only Bus)

Master FX processes only Schwung's internal audio (slot synths, slot FX, overtake DSP) — never Move's. Shim builds:
- `mailbox` (DAC out) = Move audio at `mv` + `me_bus × mv`
- `unity_view` (captures) = Move reconstructed at unity + `me_bus` post-MFX

Skipback, quantized sampler, and the native resample bridge read `unity_view` → captures independent of master volume. Clean-idle leaves Move's mailbox untouched (no round-trip).

Master volume is estimated from Move's on-screen volume bar (`shadow_master_volume` in `schwung_shim.c`). ±2 dB calibration error at extremes; capture degrades below ~15% (amplification clamps at `mv < 0.02`).

Under Link Audio rebuild mode (`rebuild_from_la`), mailbox is composited from per-track routed audio at unity via `shadow_chain_process_fx`, MFX runs on the mailbox, then master volume is applied for DAC out.

### The channel strip

Every mixer strip — each chain slot and each Move FX bus — runs a channel strip
after its insert FX and before its fader and pan: a one-knob compressor, then a
3-band EQ (80 Hz and 12 kHz shelves, a mid peak swept 125 Hz – 8 kHz, ±15 dB)
— `src/host/mix_strip.h`, at all five mix sites (`tests/host/test_mix_strip.sh`
pins them). The sends, the Link Audio publish and an as-set capture read its
output; the **FX-at-unity** capture tap stays before it, so a bounce that plays
on through the same strip is not processed twice. A flat strip with the comp at
0 returns its input untouched (no cost). Keys: `slot:eq_low` / `eq_mid` /
`eq_mid_freq` (0..1 position) / `eq_high` / `comp` (0..1), `comp_gr` (read-only
gain reduction, dB), `strip` (all five in one write, space-separated), the same
under `move_fx:N:`, and `strip_gr:s<slot>` / `strip_gr:m<bus>` for a bulk read of
every strip's gain reduction at slot 0. Saved with the slot settings and in
`move_fx_meta.json`; an offline Dry take runs it before the fader.


## Link Audio

Move's firmware publishes per-track + master audio over Ableton Link Audio (UDP/IPv6, `chnnlsv` framing). Schwung consumes this so shadow FX can process Move's tracks.

```
Move firmware → link-subscriber sidecar (C++, libs/link)
              → SHM /schwung-link-in (5-slot SPSC ring: 1-MIDI..4-MIDI, Main)
              → schwung_shim.c link_audio_read_channel_shm → shadow mixer
```

Sidecar: `src/host/link_subscriber.cpp`. SHM layout: `link_audio_in_shm_t` in `src/host/link_audio.h`. Sidecar also writes shadow-slot output back as `ME-N` Link Audio channels via `/schwung-pub-audio` → `LinkAudioSink`s.

**The sidecar has two independent jobs, and each has its own switch:**

| `link_audio_routing` (the rebuild) | `link_audio_publish` (Schwung->Link) | sidecar | Move track subscriptions | shim publish copies |
|---|---|---|---|---|
| off | off | killed | none | none |
| on | off | running | yes | none |
| off | on | running | **none** | yes |
| on | on | running | yes | yes |

- The monitor in `shadow_process.c` keeps the sidecar alive while **either** switch is on. With
  routing as the only gate, Schwung->Link published nothing in a set with no track routed to Move
  (dbxhost#9).
- The shim writes `link_audio_pub_shm_t.move_in_wanted` from `link_audio_routing` every block. The
  sidecar re-runs its subscription pass when it changes and takes Move's `1-…4-` tracks only while
  it is 1. A subscription makes Move encode and send that track every frame, so publish-only must
  not hold one.
- Every write into `/schwung-pub-audio` (per-slot, Move-bus and master) is gated on
  `link_audio_publish`, so Schwung->Link off costs the audio thread nothing.
- With routing off, `Schwung-Master` is active whenever publishing is on. With routing on it waits
  for Move's tracks to arrive, as before.

**Move's Link peer is named after its HOSTNAME, not "Move".** `move` announces as `Move`, `move3`
as `Move3`. The sidecar picks the peer matching `gethostname()` (lowercase alphanumerics on both
sides, re-read on every channels event because a rename is live) in `src/host/link_move_peer.h`;
with no match it takes the one peer publishing `N-` track channels, and refuses when there are two.
A name filter instead misses a renamed Move, which leaves Move's tracks out of the session's buses
in silence, and takes a second Move on the network for this one. The discovery log line names the
peer and host it chose.

The old `sendto()`-hook reception path was deleted when the public `abl_link` audio API landed (2026-03-30). Sidecar is now the only reception path; `src/host/shadow_link_audio.c` is just the SHM reader + capture buffer. See `docs/plans/2026-04-17-link-audio-official-api-migration.md`.

### Latency Comp

Move's per-track audio round-trips with ~5–14 ms unpredictable drift. Slot synths render locally at ~0 ms → fire ahead of Move audio on the same beat. **Latency Comp** (Global Settings → Audio, default OFF) only runs when `rebuild_from_la = 1`:

1. **Link Audio nudge** (`link_audio_read_channel_shm`): drops/dups one stereo frame every 16 reads outside a ±256-sample dead band around `LATENCY_COMP_TARGET_SAMPLES` = 1400 stereo samples (~15.9 ms). Burst mode (8 frames/period) when error > 512. Effective rate change <0.3%. The target sits at Move's *organic* ring-fill floor under load — an earlier 800-sample (~9 ms) target was below what Move actually delivers, so the nudge drained the ring continuously and underran → dropouts (and the dead band was mistakenly 32, not 256, so it nudged almost every cycle).
2. **Schwung-side delay buffer** (`shadow_latency_delay_apply`): per-slot 2048-sample ring delays `shadow_slot_deferred[s]` by `LATENCY_COMP_TARGET_SAMPLES` (1400) before combining with `move_track`. Bypassed when `rebuild_from_la = 0`. (Target must stay ≤ ring size − one block = 1792.)

Toggle mid-playback → ~16 ms artifact (audio hole on OFF→ON, dup on ON→OFF) as ring resets.

Telemetry: `touch /data/UserData/schwung/link_audio_avail_log_on` for 5 s slot avail logs; `touch /data/UserData/schwung/align_dump_trigger` for ~2.9 s of raw s16le PCM dumps in `/data/UserData/schwung/`.


## Signal Chain Module

```
[Input or MIDI Source] → [MIDI FX] → [Sound Generator] → [Audio FX] → [Output]
```

Modules declare chainability in module.json: `capabilities.chainable: true` + `component_type: sound_generator|audio_fx|midi_fx`.

### Shadow UI Parameter Hierarchy

Modules expose `ui_hierarchy` (menu structure + knob mappings) via get_param:

```json
{
  "modes": null,
  "levels": {
    "root": {
      "label": "SF2", "list_param": "preset", "count_param": "preset_count", "name_param": "preset_name",
      "knobs": ["octave_transpose", "gain"],
      "params": [
        {"key": "octave_transpose", "label": "Octave"},
        {"key": "gain", "label": "Gain"},
        {"level": "soundfont", "label": "Choose Soundfont"}
      ]
    },
    "soundfont": {"label": "Soundfont", "items_param": "soundfont_list", "select_param": "soundfont_index"}
  }
}
```

- `knobs`: array of param-key **strings** mapped to physical knobs 1–8
- `params` items: string (param key), `{key, label}` (editable), or `{level, label}` (navigation)
- Preset levels use `list_param`/`count_param`/`name_param`; selection levels use `items_param`/`select_param`
- **Use `key`, not `param`**, for editable entries. Metadata comes from `chain_params`.

### Chain Parameters

`chain_params` (get_param JSON array) is **required** for Shadow UI to know step sizes, ranges, enum options:

```c
"[{\"key\":\"cutoff\",\"name\":\"Cutoff\",\"type\":\"float\",\"min\":0,\"max\":1,\"step\":0.01},"
 "{\"key\":\"mode\",\"name\":\"Mode\",\"type\":\"enum\",\"options\":[\"LP\",\"HP\",\"BP\"]}]"
```

Types: `float` (min/max/step), `int` (min/max), `enum` (options). Optional: `default`, `unit`, `display_format`.

### Chain Architecture

Chain host (`modules/chain/dsp/chain_host.c` — lifecycle/set+get_param/render; helpers split into `chain_{json,params,mod,midi,patch}.c`, shared decls in `chain_internal.h`) dlopens sub-plugins, forwards MIDI to sound generator, routes audio through FX. Patches in `/data/UserData/schwung/patches/*.json`. Built-in MIDI FX: chord, arp (up/down/up_down/random). Built-in audio FX: freeverb. MIDI sources can provide `ui_chain.js` for fullscreen chain UI.

### Reordering audio FX (`fx:move`)

`set_param("fx:move", "<from>><to>")` (1-based) moves one audio-FX position to another, rotating
the positions between — a **permutation**, not a reload, so every module keeps running (a reverb
keeps its tail) and the chain's own knob maps, LFO and modulation targets are re-aimed at the
moved module (`chain_reorder.c`, over `src/host/chain_permute.h`). The buses take the same verb on
their own prefix: `master_fx:fx:move`, `send_fx:<a|b>:fx:move`, `move_fx:<N>:fx:move`
(`src/host/bus_fx_move.h`).

The shim **refuses** a move — the set answers failure and nothing changes — when either end or
anything between is an empty position (the slot save compacts, so a hole would not survive a
reload), or while the render pool still has a lane inside that slot's chain
(`chain_move_check.h`). Anything outside the chain that names a position by string (a caller's
automation, macros, presets) is the caller's to follow. A snapshot recall that finds the saved
modules in another order moves them back before restoring state, and lists the moves in its
result (`moved: [{ scope, from, to }]`, `scope` = `"<slot>:"` or the bus prefix).

### Recording / capture

Audio capture is shim-side: the Quantized Sampler (Shift+Vol+Sample) and Skipback
(Shift+Capture) — see Shadow Mode below. (The old chain-host CC 118 recording
was deleted in the 2026-06 cleanup; it was only reachable through the
unreachable v1 plugin path.)


## Shadow Mode

Shim intercepts hardware I/O to mix shadow audio with Move's output.

### Shortcuts

**The jump-gesture families were DELETED 2026-08-09** (Josh's ruling: no gesture may open a
menu that already exists — or is spec'd to exist — in the primary module's own UI). The old
`shadow_ui_trigger` mode setting, its Global Settings "Shortcuts" page, and the Shift+Vol /
long-press entries for slot settings, Master FX, and Global Settings are gone: a track's settings
and the FX buses live in the module's own screens; Global Settings is opened from the module's
menu (`Host Settings...` → the `global_settings` overlay service).
⭑ In davebox that screen is **Track Settings** (2026-08-13), and it now holds EVERYTHING about a
track — destination, chain, mixer position, config — reached by **Shift+Note / Shift+Session** on
every route including external. Its global menu is global settings only. What remains hardware-side:

- **Shift+Step13** — Tools menu (the one host menu with no module home). **Held past 500 ms**
  it resumes the most-recently-suspended tool directly (restored per Josh after the first
  hands-on). The Shift+Vol variant stays gone. Step 13's icon lights while Shift is held
  (outside overtake). Inside a live standalone session, standalone LAUNCHER entries are hidden
  from the Tools menu — the session they launch is the current one.
- **Shift+Vol+Sample** — Quantized Sampler (arms during an overtake session too — the old
  `!shadow_display_mode` gate that killed it under SA is fixed). ⚠ Volume touch REQUIRED
  since 2026-09-01: bare Shift+Sample belongs to the primary module (davebox's Live Merge)
  — the same shape as Skipback's chord. Once the sampler is ENGAGED, bare Shift+Sample
  still resumes/cancels/force-stops it.
- **Shift+Vol+Capture** — Skipback. ⚠ Volume touch REQUIRED: bare Shift+Capture belongs to
  the primary module (davebox uses it for discard-captured-input, Move parity).
- **Shift+Vol+Jog Click** — exit overtake · **Shift+Vol+Back** — suspend overtake.
- **Shift+Menu** — double press toggles the screen reader (single press is a no-op; the
  screen-reader settings screen lives in Host Settings → Screen Reader).
- Tap Track / Menu while shadow UI shown → dismiss

Long-press is suppressed once the volume knob is touched during a track press (so Track-hold + knob adjusts track volume without opening shadow UI). See `track_vol_touched_during_press[]` in `schwung_shim.c`.

**While shadow UI shown** (any mode):
- **Mute + Jog Click** on focused chain/MFX module — toggle bypass. Audio passes through; MIDI FX become passthrough; synth render silenced while MIDI flows (state advances, tails ring out, clean unbypass). 4-row 'B' glyph above the module box.
- **Mute + Track 1–4** — slot mute. **Shift + Mute + Track 1–4** — slot solo.
  Solo is **one exclusive group across chain slots AND Move FX buses** (a bus is
  a mixer position like a slot, so a solo that left the other family sounding
  would not be a solo); mute stays per-family, because a bus and the chain slot
  at the same index are alternative occupants of one position, not one signal
  path. `shadow_chain_set_solo()` / `shadow_move_fx_set_solo()` are the only
  writers — both clear the other family, and every "solo off" path recomputes
  `shadow_solo_count` rather than zeroing it.

Mute (CC 88) is passed through to Move firmware (even while shadow UI is shown) so Move-native **Mute + Pad** (per-drum mute) works. `shadow_mute_held` is tracked from the hardware buffer independently, so the shadow combos above still work. Consequences: a plain Mute tap also toggles Move's selected-track mute, and Mute + Track double-mutes (shadow slot + Move track) — these stay in sync, which is intended. **Mute + Pad must NOT mute the shadow slot:** Move announces "<sample> muted" over D-Bus for a pad, and the slot-mute auto-correct (`shadow_dbus.c`) is gated to skip while a drum pad (note 68–99) is held so a pad mute doesn't silence the whole slot. Bypass persists via per-slot autosave (`slot_N.json`, `master_fx_N.json`); patch-library reloads start with bypass=0.

### Quantized Sampler

Shift+Vol+Sample (volume-knob touch required; bare Shift+Sample is the primary module's). Source: resample (incl. Schwung synths) or Move Input. Duration in bars (or until stopped); uses MIDI clock, falls back to project tempo. Starts on note event or play. Saved to `Samples/Schwung/Resampler/YYYY-MM-DD/`.

A module can record through the same sampler with `move_host_ext_v1_t.capture_start/stop` — a **module take** (`sampler_request_start_module`): a fixed number of frames ending inside a block (`sampler_take.h`), always `unity_view`, ignoring MIDI Stop, and silent (no dot, overlay or announcement; the Sample-button intercept stands aside). One take at a time, shared with this sampler. `capture_start_src` takes one source instead: a chain slot's own output (a dry stem: post-FX, at its fader and pan, no sends or Master FX; or before its FX; or after them at unity), kept by that slot's mix loop, or a Move track's, kept by its Move FX bus block (after the bus inserts at its fader, before them, or after them at unity) (`sampler_take_tap.h`). `MOVE_CAPTURE_FEED` records nothing of the session: the take is exactly the frames the module hands over with `capture_feed` from its render (`take_feed.h`, up to `MOVE_CAPTURE_FEED_MAX` per render), written at the mix tail — a render that hands over nothing adds nothing, and a partial block is a partial write, so the module starts and ends its take on the frame it chooses (dAVEBOx records the Move's input into an Audio clip this way, lined up and mixed with what it plays). The mix never reaches a FEED take, on either sampler source. A take that drops a block is voided and its file removed. A **stem take** (`stems_start/limit/stop/state`, `src/host/stem_take.c`) is separate from the sampler: up to 8 slots' instruments before their FX, each to its own WAV, read at the same point as the one-slot PRE take; each stem has its own ring, made once at init, and one writer thread drains them; the worker opens and closes the files. A dropped block or a file that will not open voids every file of it. An **offline take** (`offline_take_begin/state/cancel`, `src/host/offline_take.c`) records one slot's instrument faster than real time: a job thread runs private copies (`module_clone.h`: a byte copy under `cache/offline-clone/`, its own globals) of the overtake DSP and of the slot's instrument and FX (`chain_slot_clone_source`, `slot_clone.h`) in the shim's per-block order, and writes the take where the DSP copy calls `capture_start_src`. What the DSP copy feeds the slot (`slot_audio_feed`) is mixed into the slot's next block, as live; a slot with no instrument (or a bypassed one) is copied as silence plus that feed.

### Dictation (push-to-talk on the shared keyboard)

`src/shared/text_entry.mjs` + `src/shared/dictation.mjs`: hold Rec on any keyboard to talk.
The audio is a **custom sampler take** (`host_sampler_set_source(1)` Move Input,
`host_sampler_set_silent(1)`, `host_sampler_start(<install>/dictation/<id>.wav)`); dictation
refuses while `samplerState` is not idle. **Everything borrowed goes back once the sampler has
STOPPED, on every exit** — source, voice prompts, the jack report, monitoring. A stop is a
request the sampler's worker carries out up to ~200 ms later, and it announces "Sample saved"
unless `sampler_silent` is still set then. A cancelled take waits in `draining`;
`dictationService()` finishes it, and also enforces the 30 s cap and retries a jack message the
inject ring refused. The keyboard's owner must call `dictationService()` every tick, keyboard
on screen or not (dAVEBOx: first thing in `_tickImpl`); it makes no host call when nothing is
owed. A press while our own take is still stopping waits for it rather than refusing.
A custom take still draws the sampler's dot at (123,1) — the keyboard's title row stops short
of it under the dictation card — and the Sample button can stop it (treated as an early
release). The card's level meter reads the overlay's `samplerVuPeak`, which
`sampler_update_vu()` keeps while the sampler records, a custom take included.

**The same for every keyboard.** A take runs up to 30 s (`MAX_TALK_MS`), a name or a sung
line alike: you talk until you let go. The helper is told the length and sizes its own waits from
it (`stt_limits`: the go within the take + 5 s, a hard limit of the take + 60 s); the UI waits
20 s plus the take's recorded length for the words. The transcript is cut to what the keyboard
can type, with commas left out and the trailing `. ? !` dropped (the comma KEY is for typing).

**The take is the Move input as the hardware delivers it** — the built-in mic, or the
line-in jack whenever a cable is in. The host cannot choose: measured 2026-11-18, injecting
CC 114 = 0 (the Move's "jack empty" report) changed nothing in the AUDIO_IN buffer the
sampler reads, and the Move sends its audio chip no SysEx at a jack change (XMOS logger
armed across two unplug/replug cycles; the jack CCs are claim-denied, so Move did see
them). The switch is made below the firmware. So dictation never mentions the jack.

**The keyboard's owner decides the rest** through `setDictationHooks({ refuse, begin, end })`:
`refuse()` returns a notice when dictation may not run (polled while listening too);
`begin()`/`end()` bracket the take exactly once on every exit, for silencing anything that
would play the mic out loud. dAVEBOx registers them in `init()` (`ui_audio_input.mjs`):
the sequencer neither running nor waiting to (no count-in, record or merge; no audio take
armed or running) — else `STOP TO TALK` — and input monitoring Off for the take.

The words come from **`<install>/stt/bin/schwung-stt`** (`src/stt/`), one process per take,
spawned at Rec-down through `stt-run.sh <work> <id> <take-seconds>` (`host_system_cmd`,
backgrounded) so the model
loads while the user speaks: started under `taskset 0x7 nice -n 19` (so even its libraries
load off core 3), SCHED_OTHER asserted again inside, ONE recognizer thread (on the CM5, 1/2/3
threads timed the same), a hard limit of the take + 60 s. With Parakeet on the CM5: a ~2 s load
that overlaps the talking, then decoding at ~0.07x the voiced length (the slowest of 22 real
takes, 0.5 s). **One at a time:**
the launcher ends any earlier helper first (`<id>.pid`, checked against the process name
before the kill). It waits for `<id>.go` (written once `host_sampler_is_recording()` goes
false, i.e. the WAV is closed), refuses the cheap cases first (`stt_gate`, on the level BEFORE
normalising: under 300 ms → `too_short`, peak under -40 dBFS → `no_speech`), then runs a
Silero voice detector over the take at 16 kHz: no voice → `no_speech`, otherwise only the
voiced stretch plus 0.3 s each side is decoded (`stt_span`). A recognizer fed a room invents
words, and an ordinary room hums at about -50 dBFS with peaks above any level gate that
still passes quiet speech — measured on a Move, it turned hum into "I've got a few". It decodes, and renames `<id>.json` into place (`ok`, `text`,
`err`, `load_ms`, `decode_ms`, `audio_ms`); `<id>.cancel` makes it exit silently. Recognizer:
NVIDIA Parakeet TDT 110M (int8, a NeMo transducer), picked over Moonshine Tiny on real takes with
`tools/stt-ab/`.

**The runtime and model are an ADD-ON, not in the release** (~113 MB download, ~160 MB
installed): sherpa-onnx C API + ONNX Runtime + Parakeet + Silero VAD, from the inputs pinned in
`scripts/stt-deps.lock`, packed reproducibly by `scripts/build-stt-addon.sh` and pinned by hash
in `src/stt/addon.json` (version, url, sha256, sizes). The release carries `build/stt/` = the
helper, `stt-run.sh`, `addon.sh` and that pin. `stt/addon.sh install <install-dir>` (run in the
background from dAVEBOx's Project Settings → Dictation row, via `dictationAddonInstall()` in
`src/shared/dictation.mjs`) checks the room, downloads with resume, refuses a hash mismatch,
unpacks beside and renames into `<install>/addons/dictation/`; it reports through
`addons/dictation.status` (`state`, `pct`, `err`, and `t`, rewritten every second so a dead run
reads as stopped). `remove` stops a run and deletes it. Layout-install merges, so the add-on
outlives updates; a release whose pin names a newer version shows **Update**. A press with no
ready add-on shows the owner's `missing(state)` notice instead of starting the sampler. Bump
`version` in `addon.json` whenever the add-on's inputs change — the helper and the add-on are
matched by it — then `build-stt-addon.sh --pin` and publish the file at the pinned url.
A folder named `<work>/keep/` makes the launcher copy each take and its answer there before
the take is removed — a test set for comparing recognizers (`tools/stt-ab/`); nothing is kept
unless that folder exists.

### Feedback Protection

Loading a chain module / tool that consumes line-in shows "Speaker Feedback Risk" warning if speakers active AND no line-in cable. Jog-click proceeds, Back aborts.

Gate fires when: module's `capabilities.audio_in == true` AND `component_type` is NOT `audio_fx`/`midi_fx` AND `shadow_speaker_active` AND NOT `shadow_line_in_connected`.

XMOS reports the jacks only when one CHANGES, so a host that starts with a cable already in hears nothing. The last CC 115 value is saved to `<install>/jack_state` (`shim_worker.c`); at boot the worker takes the newer of that file and stock's (`SCHWUNG_STOCK_DIR/jack_state`, `jack_state.h` — a fork's file goes stale while stock's host is the one running), re-sends it to Move ~5 s in, and sets the host's own speaker flag from it until XMOS reports. Line-in (CC 114) is saved the same way to `<install>/line_in_state` (ours only — stock keeps none) and re-asserted to Move at the same moment, the host's `line_in_connected` taking it until XMOS reports; a cable changed while another host ran is not seen until it changes again.

Impl: `src/shared/feedback_gate.mjs` (predicate + modal), `src/shadow/shadow_ui.js` (call sites), `src/schwung_shim.c` (XMOS CC 114 line-in, CC 115 line-out). Out of scope: Move firmware's autosample / line-in monitoring; Quantized Sampler "Move Input" toggle (fullscreen menu makes JS modal inert). See `docs/plans/2026-04-30-feedback-protection-design.md`.

### Skipback

Shift+Capture saves last 30 s. Same source as sampler. Output: `Samples/Schwung/Skipback/YYYY-MM-DD/`.

### Shadow Architecture

`src/schwung_shim.c` (LD_PRELOAD, intercepts ioctl, mixes audio), `src/shadow/shadow_ui.js` (slot/patch UI), `src/host/shadow_constants.h` (SHM structs).

SHM segments: `/schwung-audio` (mixed shadow output), `/schwung-control` (`shadow_control_t`), `/schwung-param` (param requests, `shadow_param_t`), `/schwung-ui` (`shadow_ui_state_t`).

`shadow_control_t.ui_flags`: `JUMP_TO_SLOT (0x01)`, `JUMP_TO_MASTER_FX (0x02)`, `JUMP_TO_OVERTAKE (0x04)`.

### Parameter transport: the mailbox, the pending queue, and the lane

Every parameter GET/SET reaches the host by one of three paths. Which one a given write takes is
decided by the caller (JS side), not arbitrated between paths on the C side.

| class | path | size | rate | needs reply? |
|---|---|---|---|---|
| knob detents, `pa_*` automation writes, SnapMorph/`transient` pushes, `pendingDefaultSetParams` | fire-and-forget SET: lane if eligible, else `spq`, else mailbox | small–≤2 KB | per detent/tick | no |
| lifecycle/special: `overtake_dsp:load`/`unload`/`state_load`/`state_path`/`save`, `jack:`, `suspend_overtake`, `passthrough`, `master_fx:resample_bridge`/`link_audio_routing`/`link_audio_publish`/`latency_comp_enabled`/`system_link_enabled`/`render_lanes` | **mailbox only** | small | rare | side effects on the shim |
| reads (tick prefetch, `pa_list`, digests, bulk GET), state blobs (`<prefix>:state`, chunked load/save, snapshots) | mailbox | up to 128 KB | 1+/tick, or per load/save | yes |
| live notes (`liveSendNote`) | MIDI inject ring (its own, unrelated transport) | 4 B | per note | no |
| manager / web UI | web ring, applied through the same one-dispatcher call as the mailbox | ≤255 B | remote edits | no |

**Mailbox** (`shadow_param_t`, `src/host/shadow_constants.h:642`) is a single in-flight
request/response slot, serviced once per SPI frame (~2.9 ms) by
`shadow_inprocess_handle_param_request` (`src/host/shadow_chain_mgmt.c`). It carries every read,
every bulk request, every state blob, and the lifecycle/special keys above — nothing on that list
is eligible for the lane.

⚠ **The mailbox is only correct with ONE producer.** "Wait until `request_type == 0`, then write"
does not exclude another process, request ids are per-process (they collide), and the shim clears
`request_type` when it publishes — before the requester has copied `value`. Two producers lose
requests (a timeout) and read each other's answers. `schwung-testd` therefore has its **own**
mailbox (`SHM_TESTD_PARAM`), served by the same handler in the same frame. The daemon creates it
and names itself in `shadow_control->testd_param_pid`; the shim worker maps it only while that pid
is a live process and unmaps it otherwise. Move locks all its memory, so anything the shim maps is
resident — without the daemon nothing is mapped and the SPI thread's cost is one NULL check.
The manager has its own too (`SHM_WEB_PARAM`): it creates the file on its first read or write and
removes it after ~30 s unused (`schwung-manager/shmparams.go`); the shim worker maps it while the
file exists, keyed on its inode. With no remote page open the manager reads nothing, so it does not
exist. Both processes count how their reads end (`param mailbox reads` in `debug.log` and
`manager.log`: busy / timeout / lost / raced / clobbered).

**Pending queue** (`shadow_param_queue.h`, `spq`, `g_param_pending` in `shadow_ui.c`) is the
overflow fallback behind the mailbox: 64 entries, last-writer-wins per (slot, key), drained one per
idle main-loop pass and by every blocking caller before it takes the mailbox. It exists because a
fire-and-forget SET that missed an idle mailbox used to be silently stomped by the next one
targeting a different key (found on device 2026-08-23, fixed 2026-09-05) — see the lesson below.
The **queue-non-empty rule**: once anything is queued, every later fire-and-forget SET queues too,
even if the mailbox happens to be idle — order is preserved by never letting a later write jump the
line (`spq_offer` in `shadow_param_queue.h`).

**The lane** (`shadow_param_lane.h`) is a single-producer/single-consumer variable-length byte ring
in its own SHM segment, carrying only fire-and-forget SETs (single or bulk) that the producer-side
classifier accepts (`shadow_param_lane_policy.h`, `spl_key_eligible`). The shim
(`shadow_drain_param_lane` in `schwung_shim.c`) drains the lane at the top of every frame, **before** it services the mailbox, so many writes
land in one frame instead of one per frame; a write pushed to the lane before a read reaches the
mailbox is applied before that read is served. Excluded from the lane, always: `overtake_dsp:load`
/`unload`, `jack:`, `suspend_overtake`, `passthrough`, any `*:state`/blob key, and the LOADERS —
any `<comp>:module`, `load_file`, `load_patch`, `patch` — which dlopen or read a capture inside the
dispatcher and keep the mailbox's one-per-frame pacing (the lane would run several per SPI
callback). Also excluded (S6, 2026-09-14): dAVEBOx's own DSP loader/save keys
`overtake_dsp:state_load`/`state_path`/`save` (project file I/O, tens of ms — see
`davebox/dsp/CLAUDE.md`'s Deferred save section), and the `master_fx:` shim specials delegated to
`host.apply_set_special` (`resample_bridge`, `link_audio_routing`, `link_audio_publish`,
`latency_comp_enabled`, `system_link_enabled`, `render_lanes` — exact matches only, kept in step with the
dispatcher's own list by `tests/host/test_lane_master_fx_specials_match.sh`; an `fxN:`-scoped key
of the same name is an ordinary per-slot MFX parameter and IS eligible). Eligible AND `spq` empty AND **the mailbox idle** AND the lane has room → lane; otherwise
the existing `spq_offer` path, unchanged. The mailbox-idle condition is not optional: the queue can
be empty while a request still sits unserviced in the mailbox (`SPQ_COMMIT_NOW`), and the lane is
drained first, so without it a lane write overtakes that request. Bulk SETs take the lane only when
**transient** (automation playback, a SnapMorph turn); a non-transient bulk is an edit or a recall
whose callers were written against a write that had landed on return, and it keeps the blocking wire.

**What a bulk `chain:` GET resolves** (`shadow_direct_get_param`): slot and chain keys, a Move bus's
strip, a Send's `return_level`, and an effect's OWN parameter on any bus (`master_fx:fxN:`,
`send_fx:<a|b>:fxN:`, `move_fx:<1-4>:fxN:`, parsed by `src/host/fx_bus_key.h`). The keys the host
answers for a bus effect (`module`, `name`, `bypassed`, `chain_params`, `ui_hierarchy`, `load_error`)
come back unresolved, and the reader asks for those singly. A non-transient bulk SET marks every
bus it writes to for autosave, as a single SET does.

**Ordering guarantees:**
- FIFO within the lane (a byte ring popped in push order).
- The lane is drained before the mailbox every frame, so a GET issued after a lane SET observes it.
- The queue-non-empty rule above holds order between `spq` and direct mailbox commits; the
  mailbox-idle rule holds it between the lane and a request already committed to the mailbox.
- No ordering promise between the web ring and shadow_ui's own writes — none exists today and none
  is added.

**One dispatcher, always** — `shadow_param_apply_set(slot, key, value)` (declared in
`shadow_chain_mgmt.h`, extracted from the old mailbox SET arm) is the single place every prefix
family, module load, and side effect (LFO base re-snapshot, slot activation, patch capture) is
handled. The mailbox arm, the web-ring drain and the lane drain all call it; a new write path
must call it too. The one exception is a bulk `chain:` SET, whose per-pair cursor
(`shim_bulk_chain_open` / `shim_bulk_chain_step`) is deliberately narrower (`shadow_direct_set_param`: no
slot-activation or patch-capture side effects from an automation push) — the mailbox and the lane
share that ONE cursor, pinned by `tests/host/test_param_lane_wiring.sh`. `tests/host/test_param_apply_set_dispatch.sh` is a structural pin
that reads code with comments stripped and fails if a second dispatcher reappears — it does not
merely check that this one exists.

**The 09-05 lesson**, worth restating for anyone adding a fourth path: the web-ring drain once
carried its own copy of the SET routing, narrower than the mailbox's, and shipped without an
`overtake_dsp:load` case — a module's DSP never loaded on that path and a fresh project came up
dead. Two dispatchers for one wire means the second is always missing a case; that is why every
path funnels through the one function above instead of re-implementing routing.

**Instrumentation:** RT-safe counters written only by the SPI thread and reported on the
`spi_timing` line as
`param lane: drained=… max/frame=… bytes_max=… pending=… errors=… resyncs=… budget_frames=… | mailbox set=… get=… bulk=…`.
Drain budget: 256 records or 300 µs per frame, the clock read after every record AND between the
pairs of a `chain:` bulk, leftovers next frame in order. (Until 2026-12-13 a bulk could not be
stopped: a reverb that takes 0.6 ms per parameter held one frame for 4.5 ms.) A producer that
streams values reads `shadow_param_lane_used()` and waits while the shim is behind. A record with an empty key (what a re-zeroed ring presents) is dropped with a resync,
never applied. A debug-file-gated trace of every lane push/drain for the
first 3 s of a session (`param_lane_trace_on`, see `docs/tracing.md`) doubles as the fresh-project
regression probe: the init burst of routes/defaults/picker writes must all reach the DSP, not just
the last one before the tail.

**Deliberately NOT on the lane:** reads of any kind (they need a synchronous reply and no longer
wait behind writes anyway, so there is nothing to gain by moving them); state blobs and chunked
load/save/snapshot traffic (too large, and correctness-sensitive); lifecycle/special keys (they run
side effects on the shim and must not race a classifier); live notes (`liveSendNote`), which already
have their own transport, the MIDI inject ring (`shadow_midi_inject_writer.h`).

**SHM lifecycle:** the shim creates the segment zeroed and stamps `version` once; `shadow_ui`
attaches and never stamps. A shim restart under a surviving `shadow_ui` re-zeroes in place (the web
ring's behaviour): both cursors return to 0 and `version` to 0, so the producer's pushes are refused
until the new shim stamps, and its first drain seeds from `tail_published`, never `head`.

⚠ Bulk `overtake_dsp:` SETs are always blocking and stay on the mailbox; only `chain:` bulk rides
the lane (flag `SPL_FLAG_BULK`).

### The render pool: the per-slot chain render across lanes

`src/host/render_pool.h`. The post-transfer slot render (`shadow_inprocess_render_to_buffer`) used
to be a serial `for` over the chain slots on the SPI thread. It is now a **fork-join round** on up
to three lanes: lane 0 is the SPI thread itself, the other two are helper threads that park between
frames. The caller dispatches, renders its own lane, and returns only when every helper is done.

**Why that shape is safe.** Every other thing that touches a chain instance — `set_param`,
`on_midi`, load, unload, the param mailbox, the write lane — runs on the very thread that is blocked
in the join, so a render never overlaps a `set_param` and one module's construction never overlaps
another's render. What remains shared between two *rendering* slots is: the chain host's MIDI clock
(atomic, `chain_clock_state.h`), the fallback path's mix into `shadow_deferred_dsp_buffer` (moved
after the join, in slot order), and the probe-burst counter (per lane, summed after). The per-slot
task body (`shadow_render_slot_task`) owns per-slot state only; `tests/host/test_render_pool_
wiring.sh` pins that with eight mutation controls.

**Lanes and pins.** Tasks are placed longest-first (an EWMA of measured cost) onto the least-loaded
lane. A slot whose module is **pinned** (`slot:parallel` = 0) always renders on lane 0 — the audio
thread, exactly where it always did, serially with every other pinned slot. That is the per-module
"Parallel" switch: dAVEBOx keeps a device-wide default per module (`davebox/ui/ui_parallel.mjs`,
`/data/UserData/daveboxSA/parallel-modules.txt`; every module defaults On — the built-in Off list ships empty, as movy's does) and pushes the pin
to every slot holding that module. A round with nothing for a helper (one task, or all pinned) runs
inline with no wake and no join. `master_fx:render_lanes` (1..3; 1 = serial = the old loop, in the
old order) is the lane count and the control for any A/B.

**Scheduling.** Helpers are created from the SPI thread on the first pooled round (they inherit its
policy and priority and drop one level, so Move's own audio threads can preempt them and they can
never preempt the callback), pinned to cores 0-2 (never 3, the SPI IRQ's), each with flush-to-zero
set on its own FPCR (per-thread on aarch64 — without it a helper is slower than serial on decaying
tails and pooled output is not bit-identical to serial). Affinity/priority failures degrade, never
fail (`DEGRADED` on the timing line). The join spins ~30 µs then blocks on a condvar rather than
spinning a FIFO thread on a core a helper needs.

**The bail.** A join past 50 ms (`RENDER_POOL_BAIL_US`) poisons the pool: that round returns without
the late lane, every later round runs inline, the task the stuck helper still holds is *skipped* by
the inline path until the helper finishes it (one torn frame, never a double render into one
buffer, never a hang of the SPI thread), and the tasks that helper had not started are handed back.
Only a `master_fx:render_lanes` write clears the poison, and only once nothing is in flight.

**Instrumentation.** The `spi_timing` snapshot carries a `render pool:` line: `pooled`/`inline`
rounds, `wall` (a pooled round, dispatch to join) vs `serial` (the same round's slot costs summed —
what the serial loop would have taken), `join_wait_max`, per-lane max, `bails`. **The A/B is one
build**: same set, `render_lanes` 1 then 3; report wall vs serial with the set named. ⚠ A number
measured on the CM5 dev unit says nothing about a CM4: the budget is tighter and cores 0-2 busier
there, so the ratio has to be measured on each board before the pool is on by default for it.

Model: movy's `render_pool.rs` (spawn once, park, LPT lanes, FTZ per worker, a bail that poisons).
Deliberate differences: a 50 ms bail (the waiting thread is the one Move's SPI transfer depends on),
and a pinned slot renders on the audio thread rather than on one helper lane of its own.

### Shadow Slot Features

Each of the 4 slots has:
- **Receive channel**: 1–4 (default) or All (−1)
- **Forward channel**: 1–16 or −1 (auto: remap to receive ch, or passthrough if receive=All) or −2 (THRU: preserve original ch). Modules can declare `default_forward_channel` in capabilities.
- **Volume** (`slot:volume`) — the slot's **output bus** fader, applied *after* the slot's FX.
  It scales everything on the channel, including a Move track routed into this slot's synth.
- **Pan** (`slot:pan`) — balance-style stereo pan, applied post-fader in all four shim audio
  mix paths. 0.0 = full left, 0.5 = center (both channels at unity), 1.0 = full right.
  Off-center attenuates the opposite channel: `gain_l = min(1, 2*(1-pan))`,
  `gain_r = min(1, 2*pan)`. Sends are post-fader **pre-pan** (standard DAW — pan affects the
  final stereo mix, not the send taps). Captures (Link Audio publisher) are unaffected.
  Move FX buses carry the same field (`move_fx_strip_t.pan`, addressed as `move_fx:N:pan`).
  Pan gain helpers: `shadow_pan_gain_l()`/`shadow_pan_gain_r()` in `shadow_chain_mgmt.h`.
- **Module level** (`slot:synth_volume`) — the sound generator's own level, applied to the
  synth *before* anything is summed into the slot. This is the only point where the synth and a
  routed Move track can be balanced against each other: post-FX they are one signal (a reverb
  tail doesn't remember its source). Unity by default; persisted as `slot_synth_volumes`, and
  absence of that key means unity so older configs load unchanged.
  Surfaced as a **Module Level** row at the root of a *sound generator's* menu (never an FX
  block — the gain scales the synth alone), beside `[Swap module...]`. It is injected as an
  ordinary editable float carrying its metadata inline, with a `slot:`-prefixed key that
  `buildHierarchyParamKey` passes through unprefixed; that is why it needs no special-casing
  in the render / announce / edit paths.
  ⚠ **The slot's own Volume is NOT "in slot settings" any more.** That screen was dissolved on
  2026-08-13: a slot's five level rows (Volume, Send A/B, Mute, Solo) sit inline on the track's
  own screen, built from the same row kind a Move FX bus uses, because a chain slot and a bus are
  alternative occupants of one mixer position. What was left of the old screen is `Sound Control`
  (the knob and LFO editors). ⭑ davebox also stopped writing `slot:synth_volume` entirely — its
  level controls drive `slot:volume`; the Module Level row described above is the only remaining
  editor for it, and it sits at unity unless deliberately changed.
- **State persistence** (synth + FX + MIDI FX).

**MPE controllers** (LinnStrument, Roli, Sensel): set Receive=All, Forward=THRU, enable MPE in the synth. Otherwise channel remap destroys per-note bend/pressure/slide.

### Module Presets

**Shift+Click any loaded chain component (synth / audio FX / MIDI FX) → the module
picker → `[User Presets]`** (an indented row tucked directly beneath the
loaded module; the cursor defaults to it on entry) opens
a *per-component, per-module* preset browser (`src/shadow/shadow_ui_presets.mjs`).
It rides the picker's existing synthetic-row pattern (`__user_presets__`, mirroring
`__get_more__`) and is only shown for a loaded module. Distinct from chain
**patches** (`[Save]/[Save As]/[Delete]`, whole-chain, global `patches/`): a module
preset captures only that one component's `<prefix>:state` blob (`synth`,
`fx1`..`fx4`, `midi_fx1` — the same opaque state the host reads for slot autosave),
so it is generic across every component/module with no per-module code.

- Stored at `/data/UserData/schwung/presets/<module-id>/<name>.json`
  (`{name, module, version, state}`). The per-module folder makes the browser
  filtered to the component's current module for free.
- Recall sets `<prefix>:state` (the verified slot-load restore path), which marks
  the slot dirty so the next autosave persists it.
- Live audition: scrolling the list applies the highlighted preset (debounced via
  `tickPresetPreview`, driven from the global tick) so it's heard before committing.
  The slot's original `:state` is captured on entry; **Back reverts** to it, the
  detail screen's **Load commits**. Disabled if the original can't be captured.
- Save never overwrites — a name collision auto-appends a number (`Fat Brass 2`).
  Delete (`os.remove`) lives in the per-preset detail screen with a confirm.
- Naming uses the shared on-screen keyboard (`text_entry.mjs`).

### MIDI Cable Filtering

MIDI_IN (offset 2048): cable 0 = Move hw controls, cable 2 = external USB MIDI.
MIDI_OUT (offset 0): cable 0 = Move internal out, cable 2 = external USB out.

Normal shadow: only cable 0 processed. Overtake: all cables forwarded; cable 2 → `onMidiMessageExternal`. If Move tracks listen+output on same channel as external device, MIDI echoes back — use different channels.

### Cable-2 Channel Remap (Overtake)

Overtake modules can rewrite cable-2 MIDI_IN channel before Move firmware sees it (solves live-external ↔ Move-native routing without the JS-reinject cascade in `docs/MIDI_INJECTION.md`).

JS API: `host_ext_midi_remap_set(in_ch, out_ch)` (0–15; out_ch >= 16 or < 0 = passthrough), `host_ext_midi_remap_clear()`, `host_ext_midi_remap_enable(on)`.

Shim reads the table every SPI frame (post-transfer), rewrites channel byte in-place in both hw mailbox and shadow buffer. System messages (`0xF*`) skipped. **Bypassed globally** if any chain slot is forward=THRU (MPE preservation). **Force-reset** to all-passthrough + disabled on overtake exit. Gated by `ext_midi_remap_enabled` in `features.json` (default `true`).

SHM: `/schwung-ext-midi-remap`, 64 bytes, `schwung_ext_midi_remap_t` in `src/host/shadow_constants.h`. v1.

### Master FX Chain

4-slot Master FX processes mixed shadow output. Access: Shift+Vol+Menu.

### Overtake Modules

Take full UI control in shadow mode. Listed in Tools menu below "Overtake" divider. Set `component_type: "overtake"` to keep the overtake lifecycle (LED clear, ~500 ms init delay, Shift+Vol+Jog-Click exit).

Requirements: handle all MIDI via `onMidiMessageInternal/External`; use progressive LED init (the shadow-UI MIDI-out buffer holds **128 packets per flush**, and a write past that is refused rather than silently wrapped):

```javascript
let ledInitPending = true;
let ledInitIndex = 0;
globalThis.tick = function() {
    if (ledInitPending) setupLedBatch();  // 8 LEDs/frame
    drawUI();
};
```

Lifecycle: host clears LEDs ("Loading...") → ~500 ms → `init()` → run → Shift+Vol+Jog Click → host clears LEDs ("Exiting...") → return to Move.

**The LED queue (overtake).** `activateLedQueue` (`src/shadow/shadow_ui.js`) replaces
`move_midi_internal_send` for note-on / CC packets while a module owns the surface: writes are
held per note / CC (last writer wins) and `flushLedQueue` sends `LED_QUEUE_MAX_PER_TICK` (16) a
tick. Its contract, each clause paid for by a bug:
- **Queueing is acceptance** — the wrapper returns `true`, because `input_filter.mjs` records a
  falsy return as a refused write and re-sends every LED every frame
  (`tests/host/test_led_queue_reports_acceptance.sh`).
- **The status byte is carried unchanged** — its low nibble is the LED controller's animation
  channel (Push 2's table; `davebox/docs/reference/LED_STATES.md` §1.1 is the one home for it).
- **An animated write behind a pending plain write for the same key does not replace it** — it
  waits in a follow slot and goes out on a later flush, so a pulse's start colour reaches the
  hardware before the animated target even when both were written in one tick
  (`tests/shadow/test_led_queue_two_step.sh`).
- **The flush is round-robin from a cursor and alternates CCs-first / notes-first**, so a
  surface repainting low notes or icons every frame cannot starve the high keys. Both failure
  modes read as "the painter is flaky" and were device-measured through a wire probe before
  either was believed.

**The old figure here was "~64 packets, >60/frame overflows", and it was a
symptom, not a limit.** `shadow_midi_out_t.write_idx` is a byte offset into a
512-byte buffer and was declared `uint8_t`, so it saturated at 255: only the
first 63 packets were addressable, `write_idx = write_offset + 4` wrapped
252 -> 0 and silently rewound the buffer mid-flush, and the
`write_offset + 4 <= SHADOW_MIDI_OUT_BUFFER_SIZE` bounds check could never fire
because a `uint8_t` cannot reach 512 — it read as a working overflow guard and
was dead code.

Widening it to `uint16_t` costs nothing (it takes a reserved byte, `sizeof` is
unchanged, and both mappers use `sizeof`). A `_Static_assert` beside the field
now requires it to be able to address its own buffer.

Two consequences worth holding on to. **A dropped LED was permanent, not a
flicker**: `input_filter`'s `setLED` recorded the colour it believed it had
sent and suppressed the next identical repaint, so a lost packet was never
retried. It now caches only on a successful send. And **`move_midi_internal_send`
returned true either way** — the write discarded and reported success, which is
the same defect class as the tri-state read rule above. It now returns false and
the drop is counted and logged (rate-limited, from `shadow_ui`, which is
SCHED_OTHER and may log). Pinned by `tests/host/test_shadow_midi_out_capacity.c`.

The sibling `shadow_midi_dsp_t` segment (`js_shadow_send_midi_to_dsp`, MIDI to chain
DSP slots) carried the identical `uint8_t write_idx` defect — found 2026-09-15 via a
held note on load. It is now a single-producer single-consumer ring like the MIDI-out
one (`ui_midi_dsp_ring.h`): the old drain reset `write_idx` and cleared the buffer
while `shadow_ui` could be appending, erasing a note the module had been told was
delivered. A full ring refuses, counts `shadow_midi_dsp_drops` and returns `JS_FALSE`;
a count no producer can leave is released unread and shows as `dsp_discarded` on the
shim's `UI-MIDI out:` timing line. Pinned by `tests/host/test_ui_midi_dsp_ring.c`,
`test_ui_midi_dsp_ring_threads.c` and `test_ui_midi_dsp_wiring.sh`.

Reference: `src/modules/controller/ui.js`.

**External device handshakes** (e.g. M8 Launchpad Pro): be proactive — send your init in `init()` immediately; device may have sent its request during the ~500 ms delay. Optionally retry in `tick()` until any valid response confirms connection.


## The web mirror: `/mirror` (screen + device)

`move.local:7700/mirror` (the manager's "Mirror" nav link) shows the OLED large
and, under it, the whole control surface: every LED as the hardware was last
told to light it and every control as it is held. **Save PNG** / **Record**
capture screen, device or both. Opening the page (or `/stream-auto`) turns
Mirror Display on for the session — this fork's `mirrorOn` wrapper in
`schwung-manager/main.go`; upstream sets it only from the settings page.

- **Two tap points, each the only place its half is true.** LEDs are read from
  the FINAL MIDI_OUT as the last statement of `shim_pre_transfer` — Move's
  writes, the LED queue and dAVEBOx's merged, i.e. what the XMOS receives.
  `move_note_led_state[]` is NOT that: it holds Move's writes only and stops
  during overtake. Presses are read from the RAW hardware MIDI_IN at the top of
  `shim_post_transfer`, before any blocking site, so a press withheld from Move
  still shows. `src/host/surface_live_shm.h`; always tracked (a few byte
  compares a frame, no store unless something changed). Placement and RT safety
  are pinned by `tests/host/test_surface_live_call_sites.sh`.
- **Sound rides the same stream and is ALWAYS recorded; Mute only decides
  whether the browser plays it** (muted by default). The shim appends each block
  of the CAPTURE mix — `unity_view`, what Skipback records: the full mix at
  unity, before master volume and the speaker EQ — to the `audio-live` ring
  (`src/host/audio_live_shm.h`, 371 ms), only while Mirror Display is on: a
  512-byte copy per block, no syscalls. display-server sends what is new each
  pass as `event: pcm` (base64 int16, `pos` = device frame index) to clients
  that asked with `&audio=1`, which the page does once a click has let it start
  an AudioContext. The Move encodes nothing: the browser's MediaRecorder makes
  the .mp4/.webm. Hook placement is pinned by
  `tests/host/test_audio_live_call_sites.sh`.
- **The computer's microphone needs https, so the mirror has an https door.** A
  browser gives a page a microphone only in a secure context, and the manager
  is plain http. `schwung-manager` therefore also serves `/mirror` and
  `/stream-auto` — those routes and nothing else — over TLS on
  `-mirror-tls-port` (7701; 0 = off), with a certificate it makes for itself
  (`mirror_tls.go`) and keeps in the install dir (`mirror-tls.crt`/`.key`) so
  the browser's one-time acceptance sticks. Its dates are fixed, not read off
  the device's clock. It buys the browser's permission, not confidentiality;
  no HSTS is ever sent (it would be remembered for the whole host, every
  port). On the http page the Mic list's computer entry navigates to the https
  one (`SECURE_PORT` in the page, held to the flag default by
  `mirror_tls_test.go`); there the list names the browser's inputs
  (`enumerateDevices`, after the first grant). The live voice is delayed by
  the jitter buffer plus transit (`SYS_LAG_S`) so it sits with the device's
  sound, and goes through a level and a meter to the RECORDING only, never
  the speakers. ⚠ The device's own microphone was tried first (a second ring
  off the hardware input) and removed: it works, and it hears every pad press
  through the case.
- **Picture/sound sync is a DELAY, not a timestamp match.** Both arrive on one
  stream; only the sound then waits in a 150 ms jitter buffer, so every visual
  update (screen, LEDs, fingers) is applied as late as the sound that arrived
  with it will play (`later()` in the page).
- ⚠ **No secure-context APIs on the page.** `/mirror` is plain http, so an
  AudioWorklet does not exist there; sound is scheduled AudioBuffers.
  `tests/host/test_mirror_page_layout.sh` fails on any such API. Test the page
  from a LAN address, not localhost (localhost counts as secure).
- ⚠ **An INJECTED press does not show as held.** `schwung-testd`'s
  `press_pad` enters after the raw MIDI_IN tap, so on-device tests see its
  effect (the LEDs dAVEBOx repaints), never the press itself.
- **The byte after `3B` in Move's RGB LED SysEx is a CHANNEL**, not a
  subcommand: `00` addresses a NOTE (pads, steps), `10` a CC (tracks, knob
  rings, transport). Latest write wins between a palette write and an RGB write
  to the same LED. Palette, layout and this reading follow Cycling '74's MIT
  `move_midi_emulator.html` — see `THIRD_PARTY_LICENSES.md`.
- **One connection per page**: `/stream-auto?v=2` carries frames, `surface`,
  `e16` (always inactive here — no E16 surface) and an `hb` heartbeat every
  2 s; the page rebuilds its connection after 6 s of silence. A bare
  `/stream-auto` is unchanged. Output goes through a per-client queue of whole
  events; a new stream evicts the oldest of 16. The page decodes the struct by
  byte offset — `test_mirror_page_layout.sh` pins that against the compiler,
  and `test_mirror_real_path.sh` drives a gesture through decoder, server and
  page offsets end to end.
- The manager lifts its 60 s `WriteTimeout` for `/stream-auto` only; without
  that the feed was cut once a minute.
- Animation (status channel 6-10 pulse, 11-15 blink) is drawn at an assumed
  120 BPM: no tempo reaches the page.

## Who the manager answers

The manager has **no sign-in** (upstream's Move Manager sign-in, #747, is not
taken: Move draws the code on its own screen, which a session would have to
leave). Two checks stand in for what sign-in also stopped:

- **Host** (`middleware/host.go`, `OwnHostOnly`, on the main server and the
  mirror's https door): from the network a request is answered only when its
  Host is `localhost`, a loopback address, one of the device's own interface
  addresses, or a single-label `.local` name; anything else gets 421. That is
  what stops a DNS-rebinding page, which would otherwise pass both the CSRF
  token and the remote UI socket's origin check. Any `.local` name is accepted
  (upstream takes `move.local` and `<hostname>.local`): it resolves over
  multicast DNS on the local network only, and a renamed Move (`move-2.local`)
  stays reachable. A connection from the device itself is never refused.
- **Origin** (`middleware/security.go`, `fromThisOrigin`): a POST, PUT or
  DELETE must carry `Origin` equal to `http://<Host>`, or without it a
  `Referer` on that origin; with neither (a script) the token check alone
  applies. Pages on other ports of the Move are same-site and could read the
  `csrf_token` cookie. `Referrer-Policy` is `same-origin`, never
  `no-referrer`, under which browsers send `Origin: null` on the manager's own
  form posts.

What is left is the local network itself: anyone on it can open the editor.

## Module Install / Update

**schwung-manager (web UI at `http://move.local:7700`) is the single
install/update path** for the host and all modules. The shadow UI has **no
on-device store surfaces left** — P3 of the re-architecture (2026-08-08)
deleted update detection (Settings → Updates), the [Get more...] /
[Module Store] pointer rows, and the `src/modules/store` source. The
STORE_PICKER_RESULT view survives only as the generic informational screen
(shim-repair prompt). `shared/store_utils.mjs` remains for `getHostVersion`
and the manager-side catalog conventions documented below.

Catalog: `https://raw.githubusercontent.com/charlesvestal/schwung/main/module-catalog.json`.

### Catalog Format (v2)

```json
{
  "catalog_version": 2,
  "host": {"name": "Schwung", "github_repo": "charlesvestal/schwung",
           "asset_name": "schwung.tar.gz", "latest_version": "0.3.11",
           "download_url": "https://.../schwung.tar.gz", "min_host_version": "0.1.0"},
  "modules": [{
    "id": "mymodule", "name": "My Module", "description": "...", "author": "...",
    "component_type": "sound_generator",
    "github_repo": "username/move-anything-mymodule", "default_branch": "main",
    "asset_name": "mymodule-module.tar.gz", "min_host_version": "0.1.0",
    "requires": "Optional: external assets (ROM, .sf2, etc.)"
  }]
}
```

### Flow

1. Fetch `module-catalog.json` → `modules[]`
2. For each module, fetch `release.json` from its repo on `default_branch`
3. Compare version to installed
4. Download tarball from `release.json.download_url`
5. Extract to category subdir (`modules/<component_type>s/<id>/`)

### release.json (on module's main branch)

```json
{"version": "0.2.0",
 "download_url": "https://github.com/user/move-anything-mymodule/releases/download/v0.2.0/mymodule-module.tar.gz"}
```

Repositories that publish multiple catalog modules may key each release by
catalog ID. Schwung Manager and the shared store utilities select the matching
entry before downloading:

```json
{"modules": {
  "module-a": {"version": "0.2.0", "download_url": "https://.../module-a-module.tar.gz"},
  "module-b": {"version": "0.2.0", "download_url": "https://.../module-b-module.tar.gz"}
}}
```

Optional: `install_path`, `name`, `description`, `requires`, `post_install`, `repo_url`. Release workflow should auto-update this file on each tagged release.

### Catalog Entry

Required: `id`, `name`, `description`, `author`, `component_type`, `github_repo`, `default_branch`, `asset_name`, `min_host_version`. Optional: `requires` (user-facing note about external assets like ROMs).


## External Module Development

Modules are developed for Schwung, following upstream's `docs/MODULES.md` and
`BUILDING.md`. This host loads whatever stock Schwung has installed
(`daveboxSA/modules` is a link to stock's modules folder) and has no module
release path of its own. The catalog notes above describe Schwung's catalog,
which is also how dAVEBOx SA itself is published.

