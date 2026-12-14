# dAVEBOx API Reference

DSP parameter keys, C structs, recording architecture, and algorithm details.
Read this when writing DSP calls or modifying DSP/pfx code.

## Parameter Bank Reference

Banks via **Shift + top-row pad** (92–99). Same bank again → TRACK (0).

| Bank | Pad | K1 | K2 | K3 | K4 | K5 | K6 | K7 | K8 |
|------|-----|----|----|----|----|----|----|----|----|
| 0 TRACK | 92 | Ch (stub) | Rte | Mode | — | — | — | — | Lpr |
| 1 CLIP (melodic) | 93 | Stch (sens=16, lock) | Shft (sens=8) | Ndg (sens=8) | Res (sens=16) | Len (sens=4) | — | — | SqFl |
| 1 DRUM SEQ (drum) | 93 | Stch (sens=16, lock) | Shft (sens=8) | Ndg (sens=8) | Res (sens=16) | Len (sens=4) | Qnt (0–100) | LnN | SqFl |
| 2 NOTE FX | 94 | Oct (sens=6) | Ofs (sens=4) | Gate (sens=2) | Vel | Qnt (0–100) | — | — | — |
| 3 HARMZ | 95 | Unis (sens=4) | Oct (sens=4) | Hrm1 (sens=4) | Hrm2 (sens=4) | — | — | — | — |
| 4 MIDI DLY | 96 | Dly | Lvl | Rep (max=16) | Vfb | Pfb | Gfb | Clk | Rnd |
| 5 SEQ ARP | 97 | Styl (0=Off..9=RnO) | Rate | Oct (-4..+4 skip 0) | Gate | Stps | Rtrg | — | — |
| 6 TRACK ARP | 98 | On (0/1) | Styl (1..9) | Rate (0..9) | Oct (-4..+4 skip 0) | Gate (1..200%) | Stps (0..2) | — | Ltch (0/1) |

## DSP Parameter Keys

All `tN_` keys: N = 0..7. All writes save state unless noted.

| Key | Dir | Format | Notes |
|-----|-----|--------|-------|
| `tN_beat_stretch` | set | `"1"` or `"-1"` | Expand/compress the active clip's loop window; refused when `2*length > 256`, and (both ways) while `loop_start != 0` — see *Loop at step 1*. |
| `tN_beat_stretch_factor` | get | `"1x"`, `"x2"`, `"/2"`, … | |
| `tN_beat_stretch_blocked` | get | `"0"` or `"1"` | 1 if last compress blocked. |
| `tN_clock_shift` | set | `"1"` or `"-1"` | Rotate the steps of the loop window right/left; steps outside it are untouched. Refused while `loop_start != 0`. |
| `tN_nudge` | set | `"1"`, `"-1"`, `"0"` | ±1 tick on every note in the loop window (refused while `loop_start != 0`); `"0"` resets the `nudge_pos` counter (always runs). |
| `tN_lgto_apply` | set | any | Legato on the active clip; undoable. Refused while `loop_start != 0`. |
| `tN_clip_resolution_zoom` | set | `"0"`–`"5"` | Resolution keeping every note's time (the length rescales). Refused while `loop_start != 0`. |
| `tN_crop` | set | any | **Crop**: the active clip's loop window becomes the whole clip — its steps move to step 0, everything outside `[loop_start, loop_start+length)` is removed (steps, notes, trig conditions), `loop_start` = 0, the length stays. Linked automation that follows the clip moves with the notes (points outside the window are removed); lanes on their own Loop/Rate and unlinked lanes are untouched. One undo unit. Nothing to crop (loop at 0, nothing past the end) = no-op, no undo snapshot. |
| `tN_lanes_off_grid` | get | integer string | Drum track: how many lanes of the active clip have `loop_start != 0` (ALL LANES transforms are refused while > 0). `"0"` on a melodic track. |
| `tN_clock_shift_pos` | get | integer string | |
| `tN_clip_length` | set/get | `"1"`..`"256"` | Active clip length. |
| `tN_clip_resolution` | set | `"0"`–`"5"` | tps index into TPS_VALUES. Proportional rescale. No-op while recording. |
| `tN_cC_tps` | get | integer string | ticks_per_step for clip C. |
| `tN_stop_at_end` | set | any | Arm page-stop. |
| `tN_deactivate` | set | any | Clear clip_playing, will_relaunch, queued_clip, pending_page_stop, record_armed. |
| `tN_cC_step_S_notes` | get | space-sep MIDI notes or `""` | |
| `tN_cC_step_S_toggle` | set | `"note [vel]"` | Toggle note; sets step_vel on first note. |
| `tN_cC_step_S_clear` | set | any | Atomic zero + deactivate; resets vel/gate/nudge. |
| `tN_cC_step_S_add` | set | `"pitch [offset [vel]]"` | Add-only overdub. Defers save while recording. |
| `tN_cC_step_S_vel` | set/get | `"0"`–`"127"` | No-op if step empty. |
| `tN_cC_step_S_gate` | set/get | `"1"`–`"6144"` | No-op if step empty. |
| `tN_cC_step_S_nudge` | set/get | `"-23"`–`"23"` | Moves all notes as unit. No-op if step empty. |
| `tN_cC_step_S_reassign` | set | dest step index | Move/merge. Empty=move; occupied=merge (dst pitch wins; active src activates inactive dst). Clears src. |
| `tN_cC_step_S_copy_to` | set | dest step index | Copy notes/vel/gate/offsets to dest; overwrites. |
| `tN_cC_step_S_pitch` | set | signed delta | Shift all notes N semitones. No-op if step empty. |
| `tN_cC_step_S_set_notes` | set | space-sep MIDI notes | Replace all notes. No-op if step empty. |
| `tN_cC_clear` | set | any | Atomic wipe all steps + deactivate. |
| `tN_cC_clear_keep` | set | any | Wipe all steps; preserves clip_playing/will_relaunch. Silences in-flight notes. |
| `tN_cC_hard_reset` | set | any | `clip_init` (length=16, tps=24, all cleared). Undo snapshot, silence, pfx_sync. |
| `tN_cC_import` | set | `"<flags> <res_idx> <len>\|a tick pitch vel gate;…"` | Import MIDI: one undo unit. Sets clip C's tps (`TPS_VALUES[res_idx]`), length (1–256) and loop start 0; flags bit0 = replace (wipe notes first). Clears a melodic clip's aftertouch automation (the UI sends `tN_pa_clear C` straight after for parameter automation; both inside the undo unit). Notes via `clip_note_apply_op` (512 cap, ticks clamped). Drum track: each note lands on the lane of clip C whose note (the track's `drum_lane_note`) matches, any clip (not only the active one); unmatched dropped. Refused while recording. Clears the capture buffer. |
| `tN_lL_import` | set | `"<flags> <res_idx> <len>\|a tick vel gate;…"` | One drum lane of the active clip (no UI caller since the MIDI browser loads several lanes at once; kept), one undo unit (whole drum clip). Sets that lane's tps/length only; hits take the lane's note (the track's); flags bit0 = replace. Ends any preview on the track first (undo holds the original). In phase with the master clock while playing. Refused while recording. |
| `tN_lanes_import` | set | `"<flags> <res_idx> <len>\|L7;a tick vel gate;…;L9;a …"` | The MIDI browser's drum load: several drum lanes of the active clip as ONE undo unit; only the named lanes change (each gets the grid/length given); flags bit0 = replace each named lane. Otherwise as `tN_lL_import`. Drum tracks only. |
| `tN_audclip` | set | `"<res_idx> <len> <lane>\|…"` or `"off"` | The MIDI browser's in-time preview, swapped in on the next beat (at once while stopped). lane `-1`: the track's current clip, `a tick pitch vel gate;…`; lane `L`: one drum lane, `a tick vel gate;…`; lane `-2`: several drum lanes (≤ 8), `L7;a …;L9;a …`. A re-staging's dropped lanes are restored on the same beat; `off` restores all. Never saved (a save writes the originals), never undone, refused while recording; a project load drops it. |
| `tN_cC_lane_notes` | get | 32 space-sep ints | Drum: the pitch each lane plays. A lane's note is the TRACK's (`seq8_track_t.drum_lane_note[]`), so every C answers the same; kept per clip for its callers. |
| `tN_audition` | set | `"[clip C] on p v … off p … alloff"` | Import MIDI's preview: sounds through the track's play effects and route like a pad, but never reaches Retrospective Capture or the TRACK ARP, is silent while armed/recording, and `alloff` releases only pitches this key started. Drum: the lane for the pitch in clip C (default the active clip), else nothing; a release goes to the lane its start used. |
| `tN_recording` | set/get | `"0"` or `"1"` | 1=overdub (defers save); 0=disarm+flush. |
| `tN_pfx_reset` | set | any | Atomically reset NOTE FX + HARMZ + MIDI DLY. |
| `tN_pfx_snapshot` | get | 31 space-sep ints | [0-16]=NOTE FX K0-K4 / HARMZ K0-K3 / MIDI DLY K0-K7; [17-22]=SEQ ARP style/rate/oct/gate/steps/retrigger; [23-30]=step_vel[0..7]. |
| `tN_seq_arp_style` | set | 0–9 | Off/Up/Down/UpDown/DownUp/Converge/Diverge/PlayOrder/Random/RandOther. Off silences + clears held. |
| `tN_seq_arp_rate` | set | 0–9 | 1/32..1-bar. |
| `tN_seq_arp_octaves` | set | -4..-1, +1..+4 | 0 skipped; positive=ascend, negative=descend. |
| `tN_seq_arp_gate` | set | 1..200% | |
| `tN_seq_arp_steps_mode` | set | 0/1/2 | Off/Mute/Skip. |
| `tN_seq_arp_retrigger` | set | 0/1 | Default 1. |
| `tN_tarp_on` | set/get | 0/1 | Enable/disable TRACK ARP for track N. Turning off calls tarp_silence. |
| `tN_tarp_style` | set/get | 1–9 | Pattern: Up/Dn/U-D/D-U/Cnv/Div/Ord/Rnd/RnO. Never 0 (On/Off handled by tarp_on). |
| `tN_tarp_rate` | set/get | 0–9 | 1/32..1-bar (same table as SEQ ARP). |
| `tN_tarp_octaves` | set/get | -4..-1, +1..+4 (Audio: -15..+15) | 0 skipped. On an Audio track it is Step: each repeat moves one slice (`oct_step` 1), not an octave. |
| `tN_tarp_gate` | set/get | 1–200 | Gate percent. |
| `tN_tarp_steps_mode` | set/get | 0/1/2 | Off/Mute/Skip. |
| `tN_tarp_latch` | set/get | 0/1 | Latch. Turning off calls tarp_silence. |
| `tN_tarp_step_vel` | set | `"S L"` | Set step S (0..7) to level L (0..4). |
| `tN_tarp_sv` | get | 8 space-sep ints | step_vel[0..7] for batch read. |

**Offline clip takes** (`seq8_resample.c` `rs_offline_try`; the host's `offline_take_*`): `resample_clip` with src 1 (Dry), 2 (Pre) or 3 (FX) on a Schwung instrument or an Audio track, and the Ableton export's `export_take` (Dry: `MOVE_CAPTURE_SLOT`, the slot after its effects at its fader and pan), go to the host first (`rs_offline_try_ex`) — this engine's state (`seq8_do_serialize`, in memory), `offline_samples <project>/samples` first when the project has one, a `pa_resolve` line per resolved chain target, the same command, and `absent` (below) — and reads `RECORDING` with the host's frames until DONE; no transport starts. The automation decides by what the take HEARS (`rs_offline_lanes`): a lane it cannot hear is ignored (another slot's, `bus:`, another track's `mac:`, a send or mute, the fader and pan unless Dry, an effect's under Pre); one it hears must be resolved (the copy gets the same `set_slot_param`: `synth:`, `fxN:`, `slot:volume` / `slot:pan` / `slot:synth_volume`) — or, for an instrument's or effect's lane the engine cannot write, the host is told that module must not play (`absent`: bit 0 the instrument, bit n fxN; one that plays refuses the take, which writes nothing live either). Real time instead for Wet, a Move instrument, the track's own macro lane, a MIDI effect's lane, any other lane it hears and cannot write, and every refusal of the host's; a take the host FAILS is launched again in real time. Why, as `resample_rt_why` (get) and `state_snapshot` [68]: `RS_RT_*` — 0 offline (or no take), 1 modulation, 2 line input, 3 voices on buses, 4 MIDI FX output to the sequencer, 5 an audio FX that hears MIDI, 6 the track's macro lane, 7 an automation lane, 8 MIDI FX automation, 9 the offline take failed, 10 the whole mix, 11 a Move instrument, 12 too big to copy, 13 the host could not take it. `export_take_live` = the same take, never offline (the device check that the two come out the same). `transport stop` cancels it with the transport stopped. The copy: `create_instance` with `{"offline":1}` (`inst->offline`: no save, destroy's included, no log) and `offline_load <path>` (state_load from a path, no identity; refused by a live engine) · `offline_samples <dir>` (the copy's Audio clips load from there, asked for at once; refused by a live engine) · `resample_state` (get, RS_*). The copy starts no loader, streamer or stretcher thread: `au_offline_pump` runs them by hand before each block (every load request answered, one streamer pass, each Warp ring filled), a streamed chunk not in is read when reached (`au_stream_fetch`, through `au_at`), and a waveform summary is never written.

**Recording the input into an Audio clip** (`seq8_audio_rec.c`; the host's FEED take, `capture_start_src(..., MOVE_CAPTURE_FEED, 0)` + `capture_feed`): `tN_au_rec_arm "C lat |path"` (set; what is done with the input is the track's INPUT bank below; an Audio track with a chain slot, clip C not loading, no resample / merge / print running; `lat` ≥ 0 sets the round trip in frames, -1 keeps it) · the take starts on a tick before any track plays it (`ar_tick`): a clip with a sample (a LAYER, `ar_fixed`) at its loop's top, an empty clip at the next bar; stopped, the UI sends `record_count_in` after the arm, whose fire starts the clip and arms no note recording, and takes no undo step · frame n of the file = input(P0 + lat + n) + the track's sequenced sound fed at P0 + n (after the lead, before mute; zero on an empty clip), P0 = the start tick's frame in the render stream (+ LEAD_FRAMES with the lead on) · the input is fed to the track's slot (heard through its FX) from the arm to the end · `tN_au_rec_stop` (Rec again: an empty clip ends on the next bar, at most 64 bars; a layer's input fades out and the take runs to its loop's end; an armed take is cancelled) · `tN_au_rec_cancel` · a transport stop, a project load, `record_count_in_cancel`, another clip on the track, or the track leaving Audio cancels it · `tN_au_rec_land "C"` (the UI saw the host write the file: one undo step; a layer's baked settings (Start, End, Bars, Pitch, Detune, Gain, Reverse, Nudge, Offset, Speed, REMIX On) go back to 0 — Shot and Free stay — and its length stays; a layer on a Shot clip ends where the clip does (on the grid at its length, Free when its pass is over), and is cancelled if the clip is stopped any other way; an empty clip's length becomes the take's bars and its Shift where the take began on the master clock; the file loads with the project's Tempo and keeps the clip's length (`au_req_t.keep` / `.bpm10`)) · `tN_au_rec` (get, any N: "state track clip done total peak err ticks"; state 0 idle, 1 armed, 2 recording, 3 ending, 4 done, 5 cancelled, 6 failed; err 1 track, 2 busy, 3 loading, 4 sampler busy / feed refused, 5 path, 6 silent — a take whose input never passed 4 is dropped, 7 stopped at 64 bars). The UI names the file `<project> <clip> rec <bpm>bpm.wav` in `tN_au_dir` and removes it when the take does not land.

**The input into a song region** (`song_ar_ask` / `song_ar_pos` / `song_ar_land`, `seq8_song_take.c`): `tN_au_rec_ask_C` (get; "err kind ticks": may Rec record into track N's clip C now. kind 0 a Session clip as above, 1 a unique region's own copy (C a hidden row), 2 a linked region's Session clip; ticks the take's length, 0 unknown (a Free Shot's one pass); err as `tN_au_rec`'s, or 8 the region is linked and its editor is not open on this track, 9 a merged region still in parts, 10 no clip can be as long as the region, 11 the region does not hold one pass of the linked clip, 12 the region or the clip is gone). `tN_au_rec_arm` asks the same and is refused with the same err · the region is the one the clip editor is open on, else the one the song plays on that track · the take runs on the region's place in the song, not the clip's loop: from the region's top (a linked layer from the clip's first top in it) the next time the song is there; a jump, a stop or the track leaving the song cancels it, as does closing the editor while it waits (`song_edit`; while it records, that punches out) · kind 1 is always `ar_fixed`: exactly one pass of the region, empty or not, its Length ignored; `tN_au_rec_land` then loads it as `song_au_bake` does and `song_comps` answers (its seq moves at the ask, then again when the file is in or failed); one clip undo step · kind 2 empty: grows by the bar to the region's end, its length the take's ticks. `record_count_in` on a unique region's Audio copy needs the take armed first.

**The input** (`seq8_audio_rec.c`). Device-wide, set by the UI's Project Settings rows and every Audio track's INPUT bank alike (the UI keeps them in `input.txt` and sends what differs from the defaults at start; not saved with the project): `ain_mon` 0 Rec (through the take's track while it runs; default) / 1 Off / 2 On (no take: straight to the module's output, before Master FX, as the metronome — `ar_dir`, added in `render_block_audio`; a take running: through its track) · `ain_mode` 0 Stereo / 1 Mono L / 2 Mono R · `ain_gain` −24..+24 dB (`AR_GAIN_Q12`) — mode then gain, for the take and the monitor alike; the monitor through a track rides its mute and solo. Per Audio track (the INPUT bank's other knobs, `au_track_t`): `tN_au_in_len` an empty clip's take 0 Free / 1 / 2 / 4 / 8 bars (`AR_LEN_BARS`; it ends itself on that bar) · `tN_au_in_ovr` a clip with a sample 0 Layer / 1 Replace (the clip's sound left out of the take while the input is in, back as a punch-out fades it); saved as `t%d_ain` "len= ovr=" when not 0. Get `tN_au_in` "mon mode gain len ovr" (the device's three, track N's two); `tN_au_in_meter` (any N) the input's largest sample per channel since the last read, "l r", then cleared.

**Live merge's Audio tracks** (`seq8_merge_audio.c`; the host's stem take, `move_host_ext_v1_t.stems_*`): `merge_stem "T |path"` (set, before `merge_arm`; the file Audio track T records to — a path is for that one merge, cleared at the arm for a track outside it and once the take starts) · at `merge_arm` each Audio track in the merge's scope with a path and a chain slot records its slot before its FX (`stems_start`, LEAD_BLOCKS renders after the merge's first tick, as a resample's take); an Audio track's notes are never captured (`merge_capture`) · a merge with such a track stops on the bar line (`merge_stop` takes the STOPPING path, Track View too), the take is limited to the merge's length in whole bars (rounded up when a transport stop ended it mid-bar), and the transport plays on until the files have their last frame, then the engine stops it · `merge_place_row` reports the tracks whose take has sound · `merge_cancel` / a project load end the take now · `merge_audio` (get; "phase stem_mask audio_mask row": phase 0 none, 1 armed, 2 starting, 3 recording, 4 ending, 5 done, 6 failed; the tracks recording; after placement the tracks with sound and the clip). The UI names the files (`<project> T<n> merge <bpm>bpm.wav` in `tN_au_dir`), loads each placed one with `tN_au_undo` + `_hard_reset "j"` + `tN_au_pick_join`, and removes the rest.

**A unique region's own copy** (a hidden row, `seq8_bake_region.c`, `seq8_song_take.c`): `bake "t c m …"` and `print_offline` take its clip index and bake the region as it plays (the loop count and wrap are not read; `bake_ready` adds `-3`, too many notes, and answers `-2` when no region plays the row). `resample_clip` takes it as a `song_take` of the region (bars not read). `resample_span_tT_cC` (get) is the region's song steps `"a b"`, `"0 0"` when there is nothing to take.

**Scene resample** (`seq8_resample.c`; the host's module take, `move_host_ext_v1_t.capture_start`): `resample_scene "C bars warmup tail |path"` (set; from a STOPPED transport only — launches row C, starts the transport with no count-in, arms the take one render after the first tick plays, records `bars` (+ `tail`) bars to the absolute `path`; with `warmup` 1 the take starts one pass in, and the take's Audio clips that are Shot or Free start again on its first tick (`rs_relaunch_once`); every clip stops at the end of the pass; the metronome is silent while pending/recording; a transport stop cancels) · `resample_clip "T C bars warmup tail src |path"` (set; track T's clip C ALONE — no other track plays; `src` 0 Wet = the mix, or via `capture_start_src` one point on the resolved destination — 1 Dry = after its FX at its fader, 2 Pre = before its FX, 3 FX = after its FX at unity — on its chain slot (`MOVE_CAPTURE_SLOT` / `_SLOT_PRE` / `_SLOT_FX`) or, for a Move instrument, its Move FX bus, the channel's (`MOVE_CAPTURE_MOVE` / `_MOVE_PRE` / `_MOVE_FX`); refused for a track with no instrument / external MIDI, a muted or soloed-out track) · `resample_bars_tT_cC` (get; that clip's length in whole bars, lined up with the bar; a drum clip's lanes' LCM; 0 = no notes) · after any take, the next transport stop puts back each track's clip and armed state from before it; a project load cancels a take · `resample_clear` (set; terminal state → idle) · `resample_err` (get; 1 playing, 2 following Move's clock, 3 no host take, 4 another merge/print/count-in/take, 5 bad args, 6 the sampler refused, 7 no instrument / Dry off a chain, 8 muted) · `resample_bars_C` (get; row C's natural length in bars — where every non-empty clip lines up, past 32 bars the longest clip rounded up, 0 = empty). State, frames captured and take frames are `state_snapshot` fields 65–67 (state: 0 idle, 1 armed, 2 starting, 3 recording, 4 done, 5 cancelled, 6 failed).

**Audio and Slicer** (`seq8_audio.c`, `setparam/sp_track_audio.c`; the host's `slot_audio_feed`). Two pad modes: **Audio** `pad_mode` 3 (`PAD_MODE_AUDIO`) — each clip holds its own sample and plays it locked to the clip (the engine's Loop path) — and **Slicer** `pad_mode` 4 (`PAD_MODE_SLICER`) — ONE sample and its slices for the track, in the extra storage column `au_store[t][AU_SLC]` (AU_SLC = 16); its clips are melodic clips whose notes are slices. `pad_mode_sampled()` = either. Storage is reached only through `au_cl(inst,t,c)` (what clip c plays: a Slicer's slot for any c) and `au_slot(inst,t,c)` (the storage itself). Reached by `tN_convert_to_audio` / `tN_convert_to_slicer` (clears every clip's notes, pfx, automation, TARP; one sampled kind leaves its samples first) and left by `tN_convert_to_melodic` / `_to_drum` / `_to_conduct` / the other kind; a "u" value makes the change one undo step (`sampled_leave_begin` + `flat_begin`; Undo brings the track back whole — clips, sample side or slot, Layout). A Slicer's notes: pitch `AU_NOTE_BASE` (0) + chop, up to `AU_MAX_SLICES` 128 (the UI maps external note 36 to chop 0); they leave at `pfx_emit` for the sample engine, never as MIDI, and no pitch transform reaches them (`pad_mode_pitched()`). Velocity is ignored; DELAY echoes are dropped. Monophonic: a chop starts on its tick's frame (`au_tick_off`) and cuts the one sounding, unless it carries that voice on (`AU_JOIN`: the next piece of the same sample, reached where the voice has got to). A carried-on slice keeps its own end. A step's own sound: `tN_cC_step_S_xsemi` (±48), `_xstart` / `_xlen` (% of the slice), `_xrev` = the step's **Dir** 0 Slice (the slice's own Revrs) / 1 Fwd / 2 Rev — an override; REMIX's Revrs rides apart (`au_track_t.nm_rev` bit `AU_NM_RMX`) and turns the result; saved `t%dc%d_sxr` (0–2). Sync on a Slicer: 0 Off (own speed) / 1 Pitch (×project tempo ÷ the sample's Tempo, `au_slc_speed`) / 3 Warp — the whole sample stretched to the project's tempo at its own pitch by the loader thread (`AU_REQ_WSTRETCH`, `au_wstretch_render`: Bungee offline into a copy `speed` times shorter, `wowned`, in no pool) and the slices played from that copy at speed 1, a frame f of the file at f ÷ speed (`au_range_on`; the voice's `wk` maps its position back for `pos` and Lazy, `au_vpos`). `au_slc_warp_tick` (every block, every track) asks for a copy at once when there is none and again once the tempo has held `AU_SLC_WARP_SETTLE` blocks (~1 s) off by more than 0.05 %; the last copy plays on meanwhile and is freed once no voice reads it (`wold`); with no copy yet the slices play varispeed, as Pitch. An offline engine copy makes its copy synchronously before its first hit. Offered up to `AU_SLC_WARP_MAX_SEC` 60 s: `set_sync 3` on a longer sample sets Pitch, and a longer sample landing on Warp turns it to Pitch. 2 is kept for Snap (parked) and reads as Off. A Slicer's RANGE is `rstart` / `rend` (frames; rend 0 = the file's end): a hard edge — `au_slice_range` clips every slice to it, a slice wholly outside plays nothing; `au_slice_raw` gives where a slice lies. `whole` = not chopped yet: the one slice IS the range and follows it. An Audio clip's Warp (the `sync` key; the UI's **Sync** is Free's Grid · Free): 0 Warp (default) / 1 Vintage (`au_sync_block`) / 2 Pitch. Set (C = clip; on a Slicer any C — or 16 — names the slot): `tN_au_pick "C|<abs path>"` (copied into `<state dir>/samples/` by the loader thread — same name, size and bytes reused, else `~2` — then loaded; an Audio pick sets the clip to the sample's length in whole bars at its Tempo, up to 256; a Slicer pick lands as one slice over the whole file (`whole`, not chopped), the steps kept, and a file over 4 minutes is refused `AU_ERR_LONG` keeping the old sample; one undo step — a Slicer's takes the slot and every clip, `undo_begin_slicer`) · `tN_au_pick_join` (the same, joining the step already taken) · `tN_au_undo "C C ..."` (one undo step over those clips) · `tN_au_undo_slc` (a Slicer's chop editor opened: one undo step for the visit — the slot and every clip's steps) · `tN_au_clear "C"` (no sample; one undo step; a Slicer's steps stay) · `tN_au_edit "C op ow [a b]"` (Trim 0 / Normalize 1 into a 16-bit WAV by the loader; ow 1 overwrites the project's file — everything on it reloads shifted by the cut, any undo/redo step holding it dropped — ow 0 writes `… trim` / `… norm`, one undo step. An Audio clip's Trim cuts to what the clip plays; a Slicer's cuts to its range and KEEPS the slices — those wholly outside go, their steps joining the nearest kept (`au_slc_trim_slices`, `au_renumber_keep`); a b are ignored) · `tN_au_set_<field> "C v"` (Audio: start frames, pitch ±24, detune ±50 cents, gain −40..+12, bpm (Tempo ×10, 1–9999), orig (Tempo = the project's), dir (Dir: 0 Fwd / 1 Bwd / 2 PPf / 3 PPb — a ping-pong's passes alternate, counted from the clip's start (`au_track_t.pass`); its engines run a cycle of two passes, the second reversed; a Shot plays a ping-pong as its first way, `au_dir`), nudge ±500 ms, rot (Offset: where in the audio the clip starts, ticks), sync, end (End frames; 0 = none), bars (Start..End's length in ticks; 0 = the Tempo rules), shot (Mode: 0 Loop / 1 Shot), free (0 Grid / 1 Free: off the clip's timing, with Loop or Shot), speed (Free's Speed per mille, 10–4000). Slicer: start / end (the range, frames; end 0 or the file's end = none), pitch, detune, gain, bpm, orig, sync (0 / 1 / 3), sens 0–100, and two tools that WRITE the slices: even N (2–128 equal slices of the range, the hand set replaced, sound settings kept by number) and trans 1 (chop 1 at the start and one per hit kept at sens, the first 128). Keys of the other kind are ignored) · `tN_au_slice_<field> "C L v"` (a Slicer's chop L: start / end frames — end 0 = HOME, the next chop's start; pitch, detune, gain, rev, play 0 One / 1 Gate / 2 Thru (on to the range's End), atk, dec ms) · `tN_au_all_<field> "C v"` (one sound field on every chop) · `tN_au_mark_add "C F"` (splits the slice at frame F — inside the range only; the first split of an unchopped Slicer starts from Start..End; later chops move up one — and so do their steps in EVERY clip of the track, `au_renumber_steps`) · `tN_au_mark_del "C L"` (L ≥ 1 merges into L−1; every clip's steps follow) · `tN_au_manual "C"` (Clear all: one slice, the range — `whole` again) · `tN_au_chop "C [grow]"` (C a sequencer clip of a Slicer: one step per chop, each on the step its start rounds to at the sample's Tempo; grow 1 sets the clip to the part's length in whole bars first; one undo) · `tN_au_wipe "C"` · `tN_au_layout "0|1"` (a Slicer's PAD MODE Layout) · `tN_au_kit "R seq|<abs path>"` (Convert to kit: the loader bakes the Slicer's sample as it sounds sample-wide into a 16-bit WAV at `path` — the range only, Warp's stretch to the tempo, varispeed by Pitch / Detune and Sync Pitch's ratio, the Gain held to a 0 dBFS peak; R 1 also writes it reversed, `<name> rev.<ext>`; temp + fsync + rename; `au_kit_bake`) · `tN_au_lazy "C 1|0"`, `tN_au_lazy_tap`, `tN_au_lazy_keep "1|0"` (Lazy chop on a Slicer). Paste: `clip_copy` Audio→Audio carries the sample; Audio→Slicer with no sample makes the clip's sample the slot's — the part the clip plays in 16 even chops (the last pinned at the clip's end), laid on the destination clip's steps in order, Pitch/Detune/Gain/Tempo carried, the clip's part the Slicer's range, Sync Pitch → Pitch, Warp → Warp (up to a minute of sample), Vintage → Off — refused onto a Slicer that has a sample (`au_paste_to_slicer`, one undo step); Slicer→Audio gives the clip the slot's sample, its steps gone, its length the sample's bars (`au_paste_to_audio`); Slicer→Slicer copies steps and lanes only; nothing crosses with a MIDI or drum track; `clip_cut` stays within its kind. `_clear` on a Slicer clip resets it as a melodic clip's; `_hard_reset` drops an Audio clip's sample (never a Slicer's slot). Get: `tN_au_on` (Audio or Slicer), `tN_au_info_C` ("state err mode even hand jump rstart rend pitch gain frames rate ch dir nudge jmpq n detune sync reach bpm10 hits sens trans slen rot shot end bars free speed whole|name"; mode 0 for an Audio clip, 1 for a Slicer's slot; jump, jmpq, even, trans and slen are kept in the reply's shape and read as 0 on a Slicer), `tN_au_progress_C`, `tN_digest` (an Audio track's carries `tN_au_info_0..15`, a Slicer's `tN_au_info_16` and `tN_au_layout`), `tN_au_sl_C_L` ("a b pinned pitch gain rev play atk dec detune heard": a b where the slice lies, heard 0 when the range hides it), `tN_au_all_C`, `tN_au_marks_C` (where each slice lies, the range not applied), `tN_au_peaks_C`, `tN_au_wave_C_A_B`, `tN_au_pos` ("sounding frame slice backwards-now"), `tN_au_lazy`, `tN_au_layout`, `tN_au_kit` ("state err rem seq": state 0 none / 1 baking / 2 done / 3 failed, err `AU_ERR_*`, rem the dB of the Gain the bake could not take — the pads' — seq the request's), `tN_au_dir`, `au_used` (every sample name a clip, a Slicer, or an undo / redo step holds — Purge keeps them), `tN_au_stream`. **Saved (format 37)**, each a string of key=value tokens, unknown keys skipped, the file name last after `|` (JSON-escaped): `t%dc%d_aud` an Audio clip "rs p dt g dr nu sh sy bpm [of os en sp fr spd]|name" (written when it has a sample or a setting; sy unknown → Warp; bpm 0: guessed when it loads; sh is the old Shift, written 0 and read into of; of Offset ticks, os Shot, en End frames, sp Bars ticks, fr Free, spd Speed per mille, each only when set); `t%d_ain` an Audio track's INPUT "len ovr"; `t%d_slc` a Slicer "p dt g bpm sy sens lay n rs en wh|name" (sy 0 / 1 / 3, unknown → Off; rs en the range; wh 1 not chopped yet; a `cond=0` from before a Slicer answered to the Conductor's RESPONDER bank turns its RESPONDER off in every Conductor clip on load, once — `cond_resp_off_track`, which also runs when a track becomes a Slicer or a Conductor is made); `t%ds%d_slc` slice k "st en p dt g rv pl at dc" (pl 0 One / 1 Gate / 2 Thru, unknown → One). A `t%d_pm` past 4 refuses the whole file as a newer build's (`state_version_mismatch` 2). Lines from before format 37 (`_au3`, `_au2`, `_au`, `t%d_aul`) are not read. WAV and AIFF/AIFC, 8/16/24/32-bit and float; a Slicer ≤ 4 min, an Audio clip ≤ 30 min. **Streaming**: a file over 60 s (`au_stream_sec`) keeps its waveform summary (also written to `<project>/dAVEBOx/.peaks/<name>.mip`) and pinned chunks only (`AU_CHUNK` 8192 frames; an Audio clip pins 2 chunks either side of each of the 33 points k/32 of its range plus ½ s at each end; a Slicer pins 2 chunks from each chop's start and 2 to its end for the first 32 chops, 1 each past them); a streamer thread (`au_stream_service`) reads 1.5 s ahead of each voice from `au_watch` and pins from `au_clipw` (one per clip and one for the slot), both published by `au_render` every block; a chunk is let go after 250 unwanted passes and freed two blocks later. A missing chunk plays silence (fades over 64 frames) while the voice keeps time. **Automation**: `seq:<t>:au_pitch` (±24) · `au_detune` (±50) · `au_gain` (−40..+12) · `au_dir` (0–3) · `au_bpm` (1–9999) apply on either kind; ALL SLICES' `au_s_atk` (0–2000) · `au_s_dec` (5–5001, 5001 = Full) · `au_s_rev` · `au_s_play` (0–2) on a Slicer only (`pa_seq_on_mode`) — no every-slice Pitch / Detune / Gain: the sample's lanes move every slice and keep each one's difference (2026-11-15). Applied at the tick by `pa_au_apply`: playback holds what plays at the value live (`ov` / `ovs`, never saved), the stored setting untouched; rest on an Audio clip writes the setting (dirty only if it moved) and drops the live value; rest on a Slicer only lets go — the slot is every clip's, so one clip's lane never rewrites it; ALL SLICES' rest only lets go on either. An Audio clip that stops being the playing one loses its live values (`au_render`); a Slicer's slot keeps them until its lane rests.

**REMIX** (per clip, `clip_pfx_params_t`; Audio and Slicer): `tN_remix_on` 0/1 · `tN_remix_type` (the Chop, 0..RMX_TYPES−1) · `tN_remix_var` (a preset 0–79: the arrangement and its own dials) · `tN_remix_ord` (the arrangement only, the dials kept) · `tN_remix_shuf` / `_rev` / `_roll` / `_brk` / `_bdep` 0–100 · `tN_remix_pit` ±24 · `tN_remix_rate` 0–2 · `tN_remix_rvel` 0/1 — the active clip's; `tN_cC_pfx_set "remix_* v"` a clip by address. Taken at the next bar line. Get `tN_remix_orders`, `tN_remix_map`; the clip snapshot carries them. Saved `t%dc%d_rx*` (sparse).

**Export's notes** (`seq8_bake.c`, "The export render"): set `export_render "seq cond tmask cmask"` asks for every non-empty clip in the masks (cond 1 = Apply Conductor). The feeder thread copies each clip (`bk_clip_snap` / `bk_lane_snap`), renders it through the play-effects chain on the heap (`g_bake_off`) and writes `EXPORT_RENDER_DIR/tTcC.txt` (`tick:pitch:vel:gate;`); the SPI thread then checks one clip a block against its live hash (`ex_hash_live`), and a clip that changed is rendered again — busy after `BK_TRIES` rounds. A new ask while the feeder works waits for it (`ex_pend`). Get `export_ready` → `"seq state"` (0 working, 1 done, −1 no room, −2 busy; seq = the ask it answers) · `tN_cC_export_hdr` → `"span count span"` (span in ticks: a melodic clip's length, a drum clip's lanes' LCM capped at `EXPORT_DRUM_MAX_TICKS`; count −1 = not rendered). Nothing renders on the SPI thread; the UI removes the folder when the export ends.

**Export's take of an Audio clip** (`seq8_resample.c`): get `export_take_ticks_tT_cC_kK` (the take's length in ticks: the clip's span, or with K 1 where it and the Conductor's clip in the row line up; 0 nothing sounds, −1 past 256 bars, RS_EXPORT_CAP_BARS) · set `export_take "T C ticks cond |path"` (the track's slot, Dry, after one warm-up pass, muted or not; Shot and Free clips start again for the take; the armed clips come back after).

**Perf Mode**: `perf_mods` (set, uint32 bitmask 24 bits; JS ORs toggled+held+recalled, sends on every change; see `PERF_MOD_*` in seq8.c and `PERF_MOD_PAD_MAP` in ui.js). `looper_retrigger "ticks"` (atomic stop+arm at new rate).

**Other keys**: `undo_checkpoint_clips "<t> <c> [<t> <c> ...]"` (one undo unit over any tracks' clips, booked before an edit that writes several; an impossible pair is skipped, a repeated one held once) · `clip_copy "srcT srcC dstT dstC"` · `clip_cut "srcT srcC dstT dstC"` (copy+hard-reset src, `undo_begin_clip_pair`) · `row_copy "srcRow dstRow"` · `row_cut "srcRow dstRow"` (`undo_begin_row_pair`) · `tN_active_clip` · `tN_current_step` · `tN_current_clip_tick` (get: `current_step*TPS+tick_in_step`) · `tN_queued_clip` · `tN_cC_steps` (get: 256-char '0'/'1'/'2') · `tN_cC_length` · `tN_cC_step_S` (set '0'/'1'=deactivate/activate) · `tN_launch_clip` · `launch_scene` · `transport` ("play"/"stop"/"panic"/"deactivate_all") · `playing` · `state_snapshot` · `tN_route` · `tN_pad_mode` · `tN_pad_octave` · `key` · `scale` · `scale_aware` · `bpm` · `launch_quant` · `input_vel` · `inp_quant` · `midi_in_channel` (0=All, 1–16).

**The groove** (one for the project; `groove_t` in `seq8.c`): `groove_kind` (0 Off, 1 Swing 1/16, 2 Swing 1/8, 3 the loaded table — accepted only once a table is loaded) · `groove_amt` 0–100 · `groove_timing` / `groove_quantize` / `groove_random` / `groove_velocity` 0–100 (a table's own amounts; Quantize is stored and not applied) · get-only `groove_name`, `groove_table` (`"base n o0 v0 o1 v1 …"`: slot length in ticks, slot count, then per slot an offset in 1/16 ticks, + late / − early, and a velocity, 0 = none). A table is sent in pieces, each under its own key: `groove_begin "base n timing quantize random velocity name"` → `groove_slots_<i> "o v o v …"` (from slot i; eight a piece keeps a write far under 256 bytes) → `groove_commit "1"` (the choice) or `"a"` (a TRIAL: the groove before it is kept) → `groove_keep` (the trial is the choice) / `groove_revert` (the groove before the trial comes back). `swing_amt` / `swing_res` remain as a second view of kinds 1 and 2. Per track: `tN_groove_amt` / `tN_groove_timing` / `tN_groove_velocity` / `tN_groove_random` — the track's own value for that amount, −1 = follow the global one (default), 0–100 = its own (amount 0 plays straight); get `tN_groove_ovr` returns all four as `"a t v r"`. `tN_groove_on` remains as a switch over the amount (0 → amount 0, 1 → follow). In the engine each track plays through `tgroove[t]`, the global groove with its amounts written in, and `grt[t]` holds what follows from it.

## `tN_digest` — the whole track's readback in one request

**Read this before adding a get_param to a project-load path.**

A param request is a single-slot mailbox served once per SPI frame, so **every
`get_param` costs a full audio frame (~2.9 ms measured)** no matter how trivial it is. The cost of
a readback is the NUMBER of requests, not the work behind them. Re-reading a project after a load
once took ~1,468 of them: a **4.3 s tick** with the UI frozen and input dead.

`tN_digest` returns a whole track's readback as one value — one line per field:

```
t3_active_clip=1
t3_pad_octave=3
t3_c0_steps=0100100000...
t3_c0_length=16
...
```

The key in each line is the **full key**, so a caller looks up exactly the string it would
otherwise have asked for. The JS side resolves through `dspGet()` in `ui/ui_dsp_get.mjs`, which
reads from a prefetched map and **falls back to a live `host_module_get_param` for anything the
digest does not carry**.

Three properties worth preserving if you touch it:

- **It calls the existing getters** (`get_param` recursively), it does not re-derive values. A
  digest with its own copy of the logic is a second source of truth, and the drift shows up as a
  project that loads *subtly wrong* — the worst failure available to a batching optimisation,
  because nothing looks broken.
- **The fallback is what makes the key list safe to maintain separately.** If this list and the
  UI's readers drift, the missing key costs one frame, never a wrong value. Adding a reader without
  adding its key is a slowdown, not a bug.
- **The prefetched map is scoped to the sync** (`try/finally` in `syncClipsFromDsp`). Left
  standing, it would answer for a project that is no longer loaded.

RT note: the digest is serialised **inside the SPI callback**, so it uses stack buffers only,
bounds-checks every append, and truncates at a line boundary. Adding many keys adds work to that
frame — check `param.serve` against the 900 µs budget (`touch otlp_trace_on`) if you grow it much.

Pinned by `tests/test_track_digest.c` (every line byte-identical to the individual read) and
`tests/js/test_track_digest_sync.mjs` (the round trips actually collapse, the mirrors land, the map
is released).

## Per-parameter automation keys (`tN_pa_*`)

Front 3's automation store — `dsp/seq8_param_auto.{h,c}`, handler
`dsp/setparam/sp_track_paramauto.c`. An entry is a **(track, clip, target)** triple; there are no
lanes and no fixed knob count.

**The target** is an opaque string owned by JS: `"<slot>:<comp>:<key>"` for a chain parameter,
`"bus:<n>:<field>"` for a bus level, `"cc:<n>"` / `"at"` for the MIDI Out device. The DSP
interprets only the `cc:`/`at` forms — the ones it can emit itself.
⚠ **Charset is enforced**: `A-Z a-z 0-9 : _ . -` only, and under `PA_TARGET_LEN` (40). A target
carrying `"` or `}` would truncate its JSON object in the state file and take the parse of *every*
entry with it, so it is refused at the door rather than escaped later. A **space ends the target**
(the key format is space-separated), it does not invalidate it.

**Values are 14-bit normalized** (0..16383). JS owns the mapping to and from a parameter's real
wire units — only JS has the `chain_params` metadata that defines them.

**The envelope model (pav:2).** A lane is one envelope of points that glide linearly into each
other; a hard edge is a **jump pair** — two points on one tick, the first the value just before it,
the second the value from it on (at most two per tick). A *stepped* target (a choice, or a whole
number with two values) never glides. Every lane gets a **start point** at its window start with its
first point, carrying the parameter's **resting value** (`pa_knob`, per target: where the parameter
sits on Stop and in clips without a lane). Wrap: Carry glides from the last point into the start
across the loop end; Reset holds the last value, then jumps. Editing is per whole step: a step owns
the single point or the second of a pair on its first tick, everything inside it, and the first of
a pair on the tick after it.

| set key | value | meaning |
|---|---|---|
| `tN_pa_set` | `"<clip> <target> <tick> <val>"` | write one point (step record, pad aftertouch); a lane's first point brings its start point |
| `tN_pa_hold_write` | `"<clip> <target> <fromStep> <toStep> <tps> <val\|-1> <type> <rebase>"` | every write a held step makes. `type` 1 PUNCH: `<val>` flat across the steps, a jump pair in from the envelope and one back out to it; 0 POINT: one point (a second on the span's last tick over several steps). `<toStep>` below `<fromStep>` wraps round the lane's window. `-1` = the value the held step plays. Computed from the hold's BASE (the lane before its first write; `rebase` 0 takes it, 1 builds on it), so turns, type flips and stretch presses are one op. Refused whole when it would not fit |
| `tN_pa_rest` | `"<clip> <target> <val>"` | seeds the parameter's resting value (the knob before a gesture first automated it); ignored once one exists |
| `tN_pa_rest_move` | `"<clip> <target> <val>"` | the knob turned by hand: moves the resting value, unless the track's playing clip automates the parameter. `tN_pa_live` does the same while playing and not recording |
| `tN_pa_clear_key` | `"<clip> <target>"` | Delete + knob: all of one parameter's automation in the clip |
| `tN_pa_add` | `"<clip> <target>"` | The AUTOMATION list's + Add lane: an EMPTY lane (`PA_FLAG_KEEP`, on), listed and saved before anything is written. A lane already there is left as it is; a target another track owns is refused (`pa_owner_conflict`); a drum lane takes the active pad's cycle |
| `tN_pa_clear_step` | `"<clip> <from> <to>"` | Delete + step: every parameter's points that step owns; a lone edge left on the envelope's line is swept away |
| `tN_pa_clear` | `"<clip>"` | the whole clip's automation |
| `tN_pa_active` | `"<clip> <target> <0\|1>"` | Mute + knob: deactivate **without** deleting |
| `tN_pa_wrap` | `"<clip> <target> <0\|1>"` | Wrap: 0 Carry, 1 Reset (a new lane's default) |
| `tN_pa_loop` | `"<clip> <target> <len> <off> <res>"` | per-parameter loop window + resolution. **Inert in v1** — nothing writes it; it exists so restoring polymetric automation later is UI work, not a storage change |
| `tN_pa_live` | `"<target> <val>"` | a knob under a hand moved to `<val>` (the track's ACTIVE clip). **The DSP decides what that means** from its own flags: Record on (this track, or any track while this one's clip plays: a Session mixer strip, a global macro) + transport running = written along the playhead one cell (half a step) at a time, overwriting, until release (the envelope glides between the cells); otherwise an **override** — playback leaves the target alone. Either way playback never pushes a live target (touch wins) |
| `tN_pa_hold` | `"<target>"` | a hand is dialling a LOCK on this target: playback leaves it alone until `pa_live_end`, and nothing is recorded whatever Record says |
| `tN_pa_live_end` | `"<target>"` | the hand is off: the target returns to playback, which **re-asserts** its value (override-resume) |

**Ownership.** One target, one track: the first track to automate a target owns it until its
automation is gone from every clip. `pa_set`/`pa_hold_write`/`pa_live` from another track are
**refused** and reported through `pa_owner_conflict`. (The UI cannot ask first — a knob edit
runs in the MIDI handler, where `get_param` is banned — so the refusal IS the check, and the
popup follows on the next poll.)

| get key | returns |
|---|---|
| `pa_list` | one line per entry: `"<track> <clip> <flags> <count> <target>"` — the whole project in ONE read, because a per-entry read costs an SPI frame each |
| `pa_dirty` | automation changed since the last save |
| `pa_store_full` | a write (or a load) was refused for want of room; **reading clears it** |
| `pa_owner <target>` | the track that owns `<target>` (has automation on it in any clip), or `-1` |
| `pa_owner_conflict` | a write was refused because another track owns the target: that track + 1, or 0; **reading clears it** |

Flags: `1` active, `4` Link: Off, `8` Wrap: Reset, `32` cleared and kept. `2` and `16` (Smooth, Mode: Punch) are pav:1 only — reserved, read by the conversion.

⚠⚠ **The handler consumes every `pa_` sub-op, known or not.** `sp_track_misc` is dispatched after
it and ends in an unconditional `pfx_set` + remote-UI rev bump, so falling through would not ignore
an unknown key.

**Persistence** is the `"pa"` section of the project's one state file (`"pav"` its version, now 2),
sparse — absent when a project has no automation, which is why this needed no state version bump —
and beside it `"pk":[{"k":target,"v":val},…]`, the resting values. A **pav:1** section (Smooth / Punch
flags, a resting value per lane in `"r"`) is converted on load to sound the same (`pa_migrate_v1`)
and saves as pav:2; the active clip's lane's `"r"` becomes the parameter's resting value. ⚠ A build
from before pav:2 skips the section, so such a project opens there without automation.
Automation travels with its clip through `clip_copy`/`clip_cut`/`row_copy`/`row_cut` and is covered
by undo. ⚠ A clip with more than `PA_UNDO_ENTRIES` (16) automated parameters cannot be captured in
an undo slot; automation is then restored for **no** clip in that operation rather than some.

**Limits** (all reported through `pa_store_full`, never silent): `PA_MAX_ENTRIES` 640 automated
(track, clip, target) triples · `PA_ENTRY_POINTS` 512 points per entry · `PA_MAX_TARGETS` 64
distinct parameters project-wide.

## Drum Lane Keys

All operate on active clip's lane L of track N.

`tN_lL_lane_note` (get/set the lane's note — the TRACK's, `drum_lane_note[L]`, the same for every clip, Session and song; the set writes no lane. Saved sparse as `t%dl%dmn` when not 36+L; the per-clip `t%dc%dl%d_mn` and `_g`'s note field are still written, with the track's value, for builds that read only those, and a file without `t%dl%dmn` takes the note from the active clip's (`t%d_ac`) `_mn`, else its `_g`, else 36+L) · `tN_lL_clip_length` (set) · `tN_lL_crop` (Crop this lane — see `tN_crop`; touches no automation; one drum-clip undo unit) · `tN_lL_steps` (get: 256-char '0'/'1'/'2'; **active-clip-implicit** — defer JS read 2 ticks after clip switch; step-centric, reads `steps[s]`/`step_note_count[s]` directly) · `tN_lL_note_count` · `tN_lL_length` · `tN_lL_current_step` · `tN_lL_step_S_toggle "vel"` · `tN_lL_step_S_clear` · `tN_lL_step_S_vel` · `tN_lL_step_S_gate` · `tN_lL_step_S_nudge` · `tN_lL_step_S_reassign` (move/merge to dest step) · `tN_lL_copy_to "dstLane"` (copy all step data; the lane notes are the track's, untouched; undo snapshots full drum clip) · `tN_lL_cut_to "dstLane"` (copy_to + `clip_init` src + silence src; the lane notes are the track's, untouched; undo snapshots full clip) · `tN_lL_mute "0|1"` · `tN_lL_solo "0|1"` · `tN_drum_mute_all_clear` · `tN_drum_lane_mute` (get: uint32 bitmask) · `tN_drum_lane_solo` (get: uint32 bitmask) · `tN_cC_drum_has_content` (get: '1' if any lane has notes) · `tN_drum_active_lanes` (get: bitmask, bit L set if lane has hit at current step) · `tN_drum_lanes_qnt "0–100"` (set quantize on all 32 lanes atomically).

**ALL LANES** (`tN_all_lanes_*`): `tN_all_lanes_crop` crops every lane in its own window (one undo unit; automation lanes without their own cycle move with the drum window — the longest lane's — read before the crop; cycled lanes are untouched). `tN_all_lanes_clock_shift`, `tN_all_lanes_nudge` (±1) and `tN_all_lanes_beat_stretch` are refused on EVERY lane while any lane's `loop_start != 0` (`all_lanes_stretch_result` is left alone); `tN_all_lanes_nudge "0"` still resets the counters.

**Loop at step 1**: every clip transform — Clock Shift, Nudge (±1), Beat Stretch (both ways), Legato and Resolution Zoom, melodic (`tN_*`), per lane (`tN_lL_*`) and ALL LANES — needs `loop_start == 0`. Otherwise the DSP ignores the key silently; the device UI sends nothing and shows *LOOP STARTS AFTER STEP 1 / CROP FIRST*. Plain Resolution (`clip_resolution`, which keeps steps) is not affected.

**Global drum clip**: `drum_clip_copy "srcT srcC dstT dstC"` (all 32 lanes; they play on dstT's lane notes; undo snapshots dst only) · `drum_clip_cut "srcT srcC dstT dstC"` (copy + silence + `clip_init` each src lane; lane notes are per track, untouched).

**Drum nudge reassign**: fire `_reassign` when `|stepEditNudge| > tps/2` (strictly; `>= tpsMid+1` for negative to avoid offset=+tps/2 which `note_step()` maps wrong).

**Clip-addressed forms.** The browser editor edits any clip it shows, so the active-clip keys above
also take the clip: `tN_cC_lL_<op>` (a drum lane), `tN_cC_all_lanes_<op>`, and for a melodic track
`tN_cC_` + `clock_shift` / `nudge` / `beat_stretch` / `loop_double_fill` / `crop` / `lgto_apply`. C is
a Session slot or a hidden song row. Only the active clip's playheads and sounding notes are touched.
A key of the wrong kind for the track is ignored.

## Requests from the browser editor (`ui_*`, `rui_*`)

Song edits and a track's instrument, type and effects belong to the device UI, with its refusals and
its Undo. The browser asks for them through the engine (`dsp/seq8_remote.c`); the device UI runs its
own function and answers (`ui/ui_remote_ask.mjs`).

| Key | Dir | Format | Notes |
|-----|-----|--------|-------|
| `ui_ask` | set | `"<seq> <verb> <args>"` | One request, at most 255 bytes. `seq` is any token the page has not used. |
| `ui_ask_<i>` | get | the same | Read by the device UI when the count in `state_snapshot` moves. |
| `ui_ans` / `rui_ans` | set / snapshot | `"<seq> <code> <line\|line>~…"` | The last three answers. Code 0 done, 1 not done (the text says why), 2 asks first (send it again with `yes` at the end), 3 asks first with a choice (`yes` or `resample`). |
| `ui_busy` / `rui_busy` | set / snapshot | text | The card of a song job that holds the input. |
| `ui_cat` / `rui_cat` | set / snapshot | `"synth;id=Name;…~fx;…~midi;…"` | The installed modules, filled by `cat`. |

Song verbs (`ui/ui_song_remote.mjs`; `id` a region id, positions in master steps): `play pos` ·
`back` · `loop a b` · `loopon 0\|1` · `loopclr` · `new pos len` · `link pos t slot` ·
`linkrow pos row` · `ins pos n` · `flat` · `clear` · `len id n` · `color id c` · `split id pos` ·
`uniq id` · `merge id id` · `del id [1 closes the gap]` · `move` / `copy id pos 0\|1` (1 pushes later
regions back) · `out id t` · `blank id t` · `aud id [1 from its start]` / `aud 0` · `undo` · `redo` ·
`bakecancel`.

Sound verbs (`ui/ui_remote_sound.mjs`): `cat` · `inst t v [module] [yes\|resample]` (v an `INSTR_*`) ·
`mod t component module\|-` · `fxmove t component 1-4` · `mode t 0\|1`.

| Snapshot field | Format |
|-----|--------|
| `rui_song` | `"length:loop set:loop on:a:b"` |
| `rui_song_pos` | `"run:pos:tracks off:device ms:tempo x 100"`, all 0 while the song is not running |
| `rui_song_sr` | `"id:start:len:flags:tracks:color;…"` |
| `rui_song_rg` | `"start:len:off:slot:id:row;…/…"` by track; slot −1: a copy on that hidden row |
| `rui_song_cs` | as `song_cs` |
| `rui_song_pic` | `"track:clip:length:picture;…"`, 32 characters over the clip's length, for each clip the song plays |

## Song Mode (`song_*`)

The song lives in `dsp/seq8_song*.c` (`song_t`, `dsp/seq8_song.h`). Positions and lengths are
**master steps**, 16 to a bar, from the song's start; the song ends at 999 bars
(`SONG_MAX_STEPS`). A song is two tables: the song-wide **regions** (`sr[]`: id 1..255, start,
len, flags, color; at most `SONG_SR_MAX` = 128) and, per track, the **entries** that play there
(`rg[t][]`: a **link** to a Session slot, or a **copy** on a hidden clip row of the track's own).
Region flags: 1 unique (its entries are copies), 2 baked (play effects written in), 4 kept empty
(made by `song_new`, stays with no track in it).

### Write keys

Every key is a row of `song_verbs[]` in `dsp/seq8_song_verbs.c`; an unknown `song_` key is a
no-op. An **edit** (marked *undo* below) is one Undo step and is **answered**: the answer is a
`SONG_JOB_*` code (`dsp/seq8_song.h`) read back through `song_digest` (`jerr`, with `jseq` moving
on each answer). Make unique and Merge build copies on the audio thread and answer when they are
in; both, and an Undo or Redo of a step either made, are refused (`SONG_JOB_PLAYING`) while the
transport runs. While a Record-to-song is on (`song_sq`), edits, Undo and Redo answer
`SONG_JOB_BUSY`.

| Key | Value | What it does |
|-----|-------|--------------|
| `song_link` | `"pos t slot [1]"` | *undo* — Track t's Session slot linked at step pos: into the region there, else a new region as long as the clip (up to the next region). A trailing `1` lets an empty slot into an existing region. Successive links of one held step are one Undo step. |
| `song_link_row` | `"pos row"` | *undo* — `song_link` for every track with content in that Session row. |
| `song_link_done` | — | The held step was let go: the region it was making stops growing. |
| `song_out` | `"pos t"` | *undo* — Track t out of the region over pos; a copy's row is freed; a region left with no track goes (a kept one stays). |
| `song_new` | `"start len"` | *undo* — An empty unique region (flag 4), never past the next region or the song's end. |
| `song_blank` | `"start t"` | *undo* — Track t gets an empty clip of its own in the unique region over start, as long as the region (not an Audio or Slicer track). |
| `song_len` | `"start len"` | *undo* — The region covering start lasts len steps (at least one), stopping at the next region and the song's end. |
| `song_split` | `"pos"` | *undo* — The region over pos split there, on the beat; a linked region's second part stays linked. |
| `song_ins` / `song_rm` | `"-1 at n"` | *undo* — Insert / remove n steps at at, on every track (the first field must be `-1`). |
| `song_clr` | `"-1 a b"` | *undo* — Clear steps [a, b) on every track; a region across the range is cut, as a paste cuts. |
| `song_paste` | `"src at mode cut"` | *undo* — The region starting at src pasted at at; mode 0 Overwrite, 1 Extend (ripple); cut 1 moves it. |
| `song_unique` | `"pos"` | *undo* — Make unique: the linked region over pos, every track a copy of its own. Answered when the copies are in. |
| `song_combine` | `"a b"` | *undo* — Merge: the regions over a and b and everything between, one unique region (Flatten Song is this over the whole song). Answered when it is in. |
| `song_color` | `"pos color"` | *undo* — The region's step color, a pad palette index (0: its kind's default). |
| `song_undo` / `song_redo` | — | Undo / redo the last song edit. |
| `song_undo_drop` | — | The Undo button went to something else: the song's step goes. |
| `song_clear` | — | Clear Song: every region, the loop, the mute record and the song lanes. Leaves no Undo step. |
| `song_play` | `"from"` | Start the song at step from, at once. |
| `song_jump` | `"to"` | While the song plays: jump to step to at the Launch setting (at once at Now; otherwise as `song_play`). |
| `song_back` | — | Every track back on the song at the next step, while it plays with tracks off it. |
| `song_loop` | `"a b"` | The song loop [a, b) (b exclusive, at most the song's end); its on/off state is kept. |
| `song_loop_on` | `"0"` / `"1"` | Song loop off / on (on only when one is set). |
| `song_loop_clear` | — | No song loop. |
| `song_edit` | `"t id"` | The region clip editor is open on track t in region id (with nothing playing, the track moves onto that clip); `"t 0"` closes it. |
| `song_aud` | `"a b"` | The region clip editor's loop [a, b), in place of the song loop; anything else (or `-1`) ends it. |
| `song_rec` | `"0"` / `"1"` | Song record: a mute or solo set while the song plays is written into the song. |
| `song_ms_clear` | — | Clear the recorded mutes and solos. |
| `song_sq` | `"0"` / `"1"` | Record clips to the song, Layer / Overwrite: from the next step while the song plays, the next bar while clips play, else after a bar's count-in. Its outcome comes through `song_sq`. |
| `song_sq_end` | — | End it (or call it off before it starts). |
| `song_sq_apply` | — | Write the ended recording in (sent by the UI once nothing is building). One Undo step. |
| `song_pa_rec` | `"<target> <val>"` | A song-lane point where the song is now (while it plays). Targets are the `tN_pa_*` target strings for parameters no track owns (master and send FX, a global macro's bus legs); values 0..16383. |
| `song_pa_set` | `"<target> <tick> <val>"` | A song-lane point at tick, in half steps (`SONG_PA_TICK` = 12 master ticks). |
| `song_pa_rest` | `"<target> <val> [1]"` | Where the target rests when the song is not playing; without the `1` only a first value is kept. |
| `song_pa_del` | `"<target>"` | Delete that song lane. |
| `song_pa_clear` | — | Delete every song lane. |
| `song_take` | `"t a b \|path"`, or `"t a b warm tail src \|path"` | Render track t's audio over [a, b) to path, the track alone, offline where the host can: the first a merged Audio region's (before its effects), the second any track's (`resample_clip` on a unique region's hidden row sends it; warm, tail, src as there). |
| `song_au_bake` | `"t id span \|path"` | Track t's audio in region id, merged or one clip of its own, becomes one Loop clip from path, span steps long (one clip of its own: one clip Undo step). Stopped only. |

### Readback

| Key | Format |
|-----|--------|
| `song_digest` | `"rev length loopset loopon a b jobs jerr jseq udseq udowner\|"` — rev moves on every change; jobs = copies queued; jerr/jseq the last edit's answer and its counter. Cheap: walks no clip. |
| `song_sr` | `"n\|id:start:len:flags:tracks:s0.s1.s2.s3.s4.s5.s6.s7:color;…"` — the regions; tracks a bit per track in it, sT its linked Session slot (-1: none, or a copy), color 0 = its kind's default. |
| `song_rg_<t>` | `"n\|start:len:off:loop:row;…"` — track t's entries; off where it starts in its clip; loop always 1; row its hidden row (a link's is none). |
| `song_rgx_<t>` | `"n\|slot:id;…"`, entry for entry beside `song_rg_<t>`: the Session slot a link plays (-1: a copy), its region id (0: none). |
| `song_pos` | `"run pos off"` — `"0 0 0"` while the song is not running; else 1, the song step, and the mask of tracks off the song. |
| `song_sq` | `"st mode a seq err"` — Record to song: st 0 idle, 1 count-in, 2 waiting for the bar, 3 armed, 4 recording, 5 ended and waiting to be written in; mode 0 Layer, 1 Overwrite; seq moves on each outcome, err its `SONG_JOB_*`. |
| `song_comps` | `"bake_seq bake_ok\|t:id:start:len:off:span;…"` — Audio tracks' merged regions still made of several samples, and the last `song_au_bake`'s outcome. |
| `song_pa` | `"n\|target,count;…"` — the song lanes with points. |
| `song_ms` | `"events full record rev rseq rerr"` — the mute record: its events, whether it is full, `song_rec`, its revision, and a take's or Capture's refusal (`rerr`, counter `rseq`). |
| `song_cs` | `"n n …"` — every Session slot's content length in master steps, track by track (what a new region made from it lasts). |
| `song_src_<t>_<c>` | `"slot"` — the Session slot track t came from when the song put it on hidden row c (where it goes back when the song lets go); 0 for none. |

### Saved keys

Written only when the song holds something, so a project without a song saves as it did before.
`seq8_song_io.c` writes, and reads only `sgv` = 4 (the first shipped format; a file with another
song version is refused):

| Key | Format |
|-----|--------|
| `sgv` | `4` |
| `sgr` | `"t:start:len:off:row:lnk:id[:cin:cq:ca:cb:cout:ce:c0:cat];…"` — every track's entries; lnk = Session slot + 1 for a link, 0 for a copy; the eight trailing fields are a merged copy's edges, when it has any. |
| `sgw` | `"id:start:len:flags[:color];…"` — the regions (color only when chosen). |
| `sgp` | `"m0.m1.….m7"` — per track, a bit mask of the hidden rows a merged Audio region uses as parts. |
| `sgl` | `"on:a:b"` — the song loop. |
| `sgm` | `"mute.solo\|step:bits;…"` — the mute record: the state it started from, then events, bits = `t<<2 \| kind<<1 \| value` (kind 0 mute, 1 solo). |
| `sga` | `"<target>\|tick:val;…~<target>\|…"` — the song lanes (`seq8_song_lanes.c`). |

**State version**: a project is saved as **v38** (`SEQ8_STATE_V_SONG`) when it holds anything the
2.0.1 release (which reads v36 and v37) would cut short or drop — any song data, a clip or drum
lane past 256 steps, a written-in note's extra fields, a copy's own sounds, a long automation lane
and a few more — and as **v37** (`SEQ8_STATE_V`) otherwise, so ordinary projects still open in
2.0.1. `state_needs_v38` in `dsp/seq8_state.c` decides before the first byte is written.

## DSP Structs

```c
typedef struct {
    uint32_t tick;               /* absolute clip tick 0..clip_len*TPS-1 */
    uint16_t gate;
    uint8_t  pitch, vel, active;
    uint8_t  suppress_until_wrap; /* recording only; skip until clip wraps */
    uint8_t  step_muted;          /* inactive step; suppressed from MIDI out */
} note_t;

typedef struct {
    uint8_t  steps[SEQ_STEPS];               /* 0=off/1=on */
    uint8_t  step_notes[SEQ_STEPS][8];
    uint8_t  step_note_count[SEQ_STEPS];
    uint8_t  step_vel[SEQ_STEPS];
    uint16_t step_gate[SEQ_STEPS];
    int16_t  note_tick_offset[SEQ_STEPS][8]; /* per-note ±23 ticks */
    uint16_t length;
    uint8_t  active;
    uint16_t clock_shift_pos;
    int8_t   stretch_exp;        /* 0=1x, ±1=×2/÷2 */
    uint16_t ticks_per_step;     /* TPS_VALUES[0..5]={12,24,48,96,192,384}; default 24 */
    clip_pfx_params_t pfx_params;
    note_t   notes[512];
    uint16_t note_count;         /* active+tombstoned; never decremented */
    uint8_t  occ_cache[32];      /* 256-bit occupancy bitmap */
    uint8_t  occ_dirty;
} clip_t;

typedef struct {
    clip_t  clip;                /* (its note: the track's drum_lane_note[lane]) */
} drum_lane_t;

typedef struct { drum_lane_t lanes[DRUM_LANES]; } drum_clip_t;

typedef struct {
    clip_t    clips[NUM_CLIPS];
    uint8_t   active_clip;
    int8_t    queued_clip;
    uint16_t  current_step;
    uint32_t  tick_in_step;
    play_fx_t pfx;
    uint8_t   recording, clip_playing, will_relaunch, pending_page_stop, record_armed, stretch_blocked;
    struct { uint8_t pitch; uint32_t tick_at_on; } rec_pending[10];
    struct { uint8_t pitch; uint16_t ticks_remaining; } play_pending[32];
    uint32_t  current_clip_tick; /* current_step*ticks_per_step + tick_in_step */
    uint8_t   pad_mode;          /* 0=MELODIC_SCALE, 1=DRUM */
    drum_clip_t drum_clips[NUM_CLIPS];
    uint8_t     drum_lane_note[DRUM_LANES];   /* each lane's note, for every clip (DRUM_BASE_NOTE + lane by default) */
    uint16_t  drum_current_step[DRUM_LANES];
    uint32_t  drum_tick_in_step[DRUM_LANES];
} seq8_track_t;

typedef struct {
    seq8_track_t tracks[NUM_TRACKS];
    uint8_t  playing;
    uint32_t global_tick;           /* bar boundary = % 16 == 0 */
    uint32_t master_tick_in_step;   /* 24-tick master clock; drives global_tick + launch-quant */
    uint8_t  scale_aware, input_vel, inp_quant, midi_in_channel, pad_key, pad_scale, launch_quant;
    uint8_t  mute[NUM_TRACKS], solo[NUM_TRACKS];
    uint8_t  metro_on;              /* 0=Off,1=Count,2=On,3=Rec+Ply; default 1 */
    uint8_t  metro_vol;             /* 0–100; default 80 */
    uint32_t metro_beat_count;      /* JS polls for change → playMetronomeClick() */
    uint32_t perf_mods_active;
    uint32_t looper_cycle;          /* increments each LOOPING wrap */
    uint8_t  looper_sync;           /* 1=wait for clock boundary (default) */
    uint8_t  looper_pending_silence;
    uint8_t  perf_emitted_pitch[NUM_TRACKS][128]; /* raw→emitted pitch, 0xFF=not sounding */
    struct { uint8_t raw_pitch, emitted_pitch, track; uint16_t fire_at; } perf_staccato_notes[16];
    uint8_t  perf_staccato_count;
    uint8_t  drum_undo_valid, drum_undo_track, drum_undo_clip;
    uint8_t  drum_redo_valid, drum_redo_track, drum_redo_clip;
    uint32_t snap_drum_eff_mute[16][NUM_TRACKS];
    drum_rec_snap_lane_t drum_undo_lanes[DRUM_LANES]; /* step-data-only; ~237 KB/slot */
    drum_rec_snap_lane_t drum_redo_lanes[DRUM_LANES];
    /* + snapshots[16], instance_nonce, state_path, ext_queue */
} seq8_instance_t;
```

**Hybrid model**: Step arrays = edit surface; notes[] = playback surface. All set_param handlers write step arrays then call `clip_migrate_to_notes` (one-way rebuild; never modify notes[] directly). `clip_build_steps_from_notes` runs only at state load. `active`=tombstone flag; `step_muted`=MIDI suppression for inactive steps; `suppress_until_wrap`=recording only.

**Render logic** (per tick):
1. `tick_in_step==0`: bar-boundary launch (`queued_clip>=0 && !pending_page_stop && global_tick % QUANT_STEPS[launch_quant]==0`). Page-stop (`pending_page_stop && global_tick%16==0`).
2. Gate countdown: decrement `play_pending[].ticks_remaining`; `pfx_note_off` at 0.
3. Note-on: `clip_playing && !effective_mute` → scan `notes[]` for `effective_note_tick(n)==current_clip_tick`. Skip `step_muted` and `suppress_until_wrap`.

**state_snapshot** (52 values): `playing cs0..7 ac0..7 qc0..7 count_in cp0..7 wr0..7 ps0..7 flash_eighth flash_sixteenth`.

## Recording Architecture

JS sends pitch+vel on pad press; DSP timestamps at arrival (`tick_in_step+current_step`). Note-off: `tN_record_note_off "pitch"`; DSP computes gate with loop-wrap. 10-slot `rec_pending[]`. Input Quantize snaps to step boundary. Disarm: `finalize_pending_notes`. Accuracy ≤2.9ms.

**Gate capture**: `record_note_off` and `finalize_pending_notes` scan notes[] by `pitch+tick+active` only — do **not** require `suppress_until_wrap`. `clip_migrate_to_notes` rebuilds all notes with `suppress_until_wrap=0`; requiring that flag would lose the gate when any step op runs mid-hold.

**Drum live undo**: at arm time, `undo_begin_drum_clip()` snapshots all 32 lanes into `drum_undo_lanes[]`. `drum_undo_valid` and `undo_valid` are mutually exclusive. JS undo dispatches `undo_restore`/`redo_restore` regardless; DSP checks `drum_undo_valid` first.

### Notes generated by the instrument's MIDI effect (`slot_fx_note`)

Not a parameter key: an exported entry the host calls,
`move_plugin_slot_midi_v1(instance, slot, msg, len)` (`dsp/seq8.c`), once per
message, on the audio thread, **after** `render_block`. It carries the notes a
slot's MIDI effect generated (clock-driven or tick output) for every slot whose
chain key `midi_fx_to_host` is 1 — the "Notes to Seq" row on the effect's Module
page (`ui/ui_sound.mjs`). Host side: `../docs/MODULES.md` → "Where a MIDI FX's
output goes".

| situation | what happens |
|---|---|
| owner track recording, or in the last eighth of its count-in | written into the clip (melodic: `clip_insert_note` + step mirror; drum: the lane whose note (the track's) matches, **empty steps only**) |
| owner track not recording, and it is the active track | `capture_note_only` (Capture keeps it) |
| owner track not recording, not active | dropped — one capture ring serves the whole engine |
| no track owns the slot (`route != schwung`) | dropped |

- Owner = the track whose `pfx.route` is Schwung and whose `pfx.slot` is that slot.
- **Never emitted** — no `live_note_on` / `pfx_note_on`: the note already sounded.
- Melodic dedupe: a pitch already on the step (`note_step`) is not inserted again,
  so a generator looping over several laps of a take records each note once.
- Length: the note-off closes the note through its own table, `fx_pending[16]`
  (never `rec_pending`, which a pad release closes by pitch). Open at disarm →
  the default `GATE_TICKS`.
- Per-track Input Quantize applies; VelIn, LIVE ARP and the pad mute do not.
- Stamped with the clip position at the hand-off: at most one audio block
  (2.9 ms) after the note sounded.
- Tests: `tests/test_slot_fx_notes.c`.


## SEQ ARP Details

Intercepts note-on/off in `pfx_send` when `arp.style!=0 && !arp_emitting` → `arp_add_note`/`arp_remove_note`. Emits via `pfx_send` with `arp_emitting=1` (bypasses further processing). `arp_tick` runs per 96-PPQN master tick from `render_block` (also free-runs when transport stopped).

**Retrigger** (default On): cycle position + step column reset to 0 on new note entry (via `pending_retrigger` drained in `arp_tick`) and at clip loop wrap (`ns2==0` in `render_block`). Off: `master_anchor` stays 0, pattern free-runs on master clock.

**First-note clock sync**: empty→non-empty sets `pending_first_note=1`; first emission waits until `((arp_master_tick−master_anchor) % rate)==0`.

**Steps**: 8-entry level array (0=step off, 1–4=vel tiers; level 1=vel 10, level 4=incoming vel; intermediate lerp). Mute=rest but advance cycle; Skip=no fire, no advance. Column = `((arp_master_tick−master_anchor)/rate) & 7`.

**Gate** = `rate * gate_pct / 100`, clamped `[1, rate-1]` so note-off fires before next note-on.

`arp_silence(inst,tr)`: drops held + silences sounding; called from `silence_track_notes_v2`, Off-transition, `pfx_seq_arp_reset`, `pfx_reset`.

## Performance Effect Mode — Mod List

`perf_mods` bitmask bits 0–23. Drum tracks bypass all pitch mods (R1).

**R1 pitch** (bits 0–7): 0=Oct↑ (±12st/cycle alt) · 1=Oct↓ · 2=Sc↑ (ascending scale degrees, 4 cycles) · 3=Sc↓ · 4=5th (5th/10th/15th ascending) · 5=Tritone · 6=Drift (±1 scale deg/cycle accumulates) · 7=Storm (random ±6 scale deg/event)

**R2 vel/gate** (bits 8–15): 8=Decrsc (vel×(1−0.15×cycle)) · 9=Swell (16-cycle triangle) · 10=Cresc (vel×(1+0.15×cycle)) · 11=Pulse (even=full/odd=quiet) · 12=Sidechain (each note 15% quieter) · 13=Staccato (gate=cap/8) · 14=Legato (gate=cap−1) · 15=RampGate (gate ramps across notes)

**R3 wild** (bits 16–23): 16=½time (suppress odd cycles) · 17=3Skip (suppress every 3rd) · 18=Phantom (ghost −12st) · 19=Sparse (~50% suppress) · 20=Glitch (±2 scale deg random) · 21=Stagger (note N+N scale deg) · 22=Shuffle (randomise pitch order/cycle) · 23=Backwards (reverse pitch order)

`perf_apply()` runs in `pfx_send` for every looper-emitted event. Note-offs look up `perf_emitted_pitch[tr][raw]`. `looper_cycle` drives cycle-based animation. Staccato/Legato/RampGate use `perf_staccato_notes[16]` queue.
