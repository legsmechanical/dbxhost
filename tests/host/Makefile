# Host-side unit tests for code that's worth testing standalone, on the
# dev machine, without the Move device or its toolchain.
#
# Currently:
#   - test_midi_coalesce — relative-encoder CC merging: lossless for knobs,
#     and provably inert for notes/buttons (merging those would DELETE a
#     press or release, the bug it exists to make rarer).
#   - test_timespec_delta — elapsed-microsecond maths across a second boundary,
#     where the obvious inline version wraps to ~1.8e16 and poisons a max tracker.
#   - test_ui_midi_policy — which events may be dropped from the shim ->
#     shadow_ui ring when it is full: knob detents yes, presses/releases never.
#   - test_midi_inject_writer — exercises the lock-free MPSC helper for
#     the /schwung-midi-inject ring with multi-threaded producers.
#   - test_sa_master_volume — the session's own master volume, which Move's
#     Settings.json cannot carry (see src/host/sa_master_volume.h).
#   - test_spawn_command — the exit-status/PATH contract of the process
#     launcher that replaced fork + execvp (see src/host/spawn_command.h).
#   - test_stipple — the checkerboard parity rule behind stipple_rect: 50%
#     coverage, complementary phases, a CHECKERBOARD rather than stripes (a
#     row-parity bug passes the first two), and no seam across a call boundary.
#   - test_shadow_param_lane — the param LANE (shadow_ui -> shim): an SPSC
#     byte ring for fire-and-forget parameter SETs, many per SPI frame
#     ahead of the mailbox. Covers round-trip order/bytes, the not-ready
#     handshake, oversize refusal, fill-then-drain, the end-of-buffer skip
#     marker, the uint32 cursor wrap, the first-drain seed (tail_published,
#     not head), and a concurrent producer/consumer pair.
#   - test_param_lane_policy — WHICH keys may take that lane: the lifecycle
#     and blob exclusions, each with a near-miss control, so an exclusion
#     cannot quietly widen into a whole-prefix ban.
#   - test_module_path_guard — which paths the FX-bus and overtake module
#     loaders may dlopen(): only inside the module trees, symlinks and '..'
#     resolved, each refusal beside a control that must pass.
#   - test_render_pool — the fork-join pool under the per-slot chain render:
#     the longest-first plan with pinned slots on the caller's lane, every
#     task exactly once per round, the bail that poisons and skips the task
#     a stuck helper still holds, and the serial-equivalent counter.
#
#   - test_native_host — a session without Move: the power button's reports and
#     their answer, and the volume knob (see src/host/native_host.h).
#   - test_shim_power_gate — the POWER button: the SysEx always goes to Move;
#     a claimed press is Move's own prompt announcement, only in mode 2. And
#     the bytes were APPENDED.
#
#   - test_power_sysex_out — Move's outgoing power messages (the 39 re-arm,
#     the 3A query) survive a full overtake's LED strip; its LED sysex does not.
#
#   - test_project_path — dbx_project_dir(): resolving a set-library entry to
#     the directory a project's files really live in. Today the identity
#     function, and that claim is pinned as hard as the symlink case, because
#     it is what makes routing every caller through the seam a safe no-op.
#
# Usage: `make -C tests/host test`

CC ?= cc
CFLAGS ?= -O2 -g -Wall -Wextra -Wno-unused-parameter -std=c11
INCLUDES = -I../../src/host
LDFLAGS = -lpthread

# -MF puts the .d beside the TARGET, not beside the source. Without it a
# multi-source recipe is fatal under clang ("cannot specify -o when generating
# multiple output files") and, under gcc, scatters one .d per source next to
# the sources — where `-include $(TARGETS:=.d)` below can never find them.
DEPFLAGS = -MMD -MP -MF $@.d

BUILD_DIR = ../../build/tests/host

TARGETS = $(BUILD_DIR)/test_project_path \
          $(BUILD_DIR)/test_surface_live \
          $(BUILD_DIR)/test_audio_live \
          $(BUILD_DIR)/test_timespec_delta \
          $(BUILD_DIR)/test_host_api_null_run \
          $(BUILD_DIR)/test_split_voices_parse \
          $(BUILD_DIR)/test_midi_coalesce \
          $(BUILD_DIR)/test_ui_midi_policy \
          $(BUILD_DIR)/test_ui_midi_ring_order \
          $(BUILD_DIR)/test_midi_inject_writer \
          $(BUILD_DIR)/test_seq_midi_bridge \
          $(BUILD_DIR)/test_ext_midi_in \
          $(BUILD_DIR)/test_remote_surface \
          $(BUILD_DIR)/test_sa_master_volume \
          $(BUILD_DIR)/test_spawn_command \
          $(BUILD_DIR)/test_stipple \
          $(BUILD_DIR)/test_shadow_midi_out_capacity \
          $(BUILD_DIR)/test_ui_midi_out_ring \
          $(BUILD_DIR)/test_ui_midi_out_carry \
          $(BUILD_DIR)/test_ui_midi_out_ring_threads \
          $(BUILD_DIR)/test_ui_midi_dsp_ring \
          $(BUILD_DIR)/test_ui_midi_dsp_ring_threads \
          $(BUILD_DIR)/test_midi_in_compact \
          $(BUILD_DIR)/test_master_fx_saved_state \
          $(BUILD_DIR)/test_json_compact \
          $(BUILD_DIR)/test_sampler_wav_trim \
          $(BUILD_DIR)/test_sampler_take \
          $(BUILD_DIR)/test_jack_state \
          $(BUILD_DIR)/test_stem_take \
          $(BUILD_DIR)/test_slot_feed \
          $(BUILD_DIR)/test_fx_midi_filter \
          $(BUILD_DIR)/test_overtake_native_led_repaint \
          $(BUILD_DIR)/test_link_move_peer \
          $(BUILD_DIR)/test_forward_channel \
          $(BUILD_DIR)/test_link_audio_backlog_trim \
          $(BUILD_DIR)/test_link_audio_reorder \
          $(BUILD_DIR)/test_display_pull \
          $(BUILD_DIR)/test_link_audio_conceal \
          $(BUILD_DIR)/test_control_layout \
          $(BUILD_DIR)/test_shadow_param_queue \
          $(BUILD_DIR)/test_shadow_param_lane \
          $(BUILD_DIR)/test_param_lane_policy \
          $(BUILD_DIR)/test_module_path_guard \
          $(BUILD_DIR)/test_dirty_policy \
          $(BUILD_DIR)/test_loaded_set_policy \
          $(BUILD_DIR)/test_set_request \
          $(BUILD_DIR)/test_chain_idle_tick \
          $(BUILD_DIR)/test_chain_clock_state \
          $(BUILD_DIR)/test_move_clock_setting \
          $(BUILD_DIR)/test_move_settings_text \
          $(BUILD_DIR)/test_corun_back_top \
          $(BUILD_DIR)/test_direct_fanout \
          $(BUILD_DIR)/test_shim_power_gate \
          $(BUILD_DIR)/test_power_sysex_out \
          $(BUILD_DIR)/test_native_host \
          $(BUILD_DIR)/test_render_pool \
          $(BUILD_DIR)/test_json_span

.PHONY: all test clean

all: $(TARGETS)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# $(DEPFLAGS) emits a .d file per target listing the HEADERS it included, and
# the -include below feeds those back to make.
#
# ⚠⚠ Without this, editing a header-only unit does NOT rebuild its test: make
# sees the .c unchanged and reuses the old binary, so the suite passes against
# the PREVIOUS code. Found 2026-08-25 by mutation-testing shadow_midi_coalesce.h
# — two mutations "survived" that the tests do in fact catch, because the binary
# under test was stale. A green run meant nothing for every header-only unit
# here (sa_master_volume.h, spawn_command.h, surface_trace.h included).
#
# ⚠ The .d files only exist AFTER one build, so the very first run in a clean
# tree still cannot know its headers — that is inherent to this scheme, not a
# bug. It cost a confused round here: two mutations reported SURVIVED, were
# diagnosed as stale, and still reported SURVIVED until a bootstrap build had
# generated the deps. If a mutation on a header-only unit survives, run
# `make -C tests/host all` once and try again before believing it.
#
# ⚠⚠ AND ONE THE DEPS CANNOT FIX: make's mtime granularity is ONE SECOND, so a
# restore that lands in the SAME second as the binary built from the mutated
# header reads as "not newer" and the binary is REUSED. Hit 2026-09-12 with
# tools/mutate.sh on chain_idle_tick.h: two mutations were correctly caught,
# then the restored, CORRECT tree kept failing — the binary was still the
# mutated build, same-second mtime, and `touch`ing the header fixed it.
# The direction that bites silently is the opposite one: a mutation applied
# within a second of the previous build reports SURVIVED without ever being
# compiled. So for a header-only unit, mutate with a forcing build
# (`make -B -C tests/host test`) or touch the header first.
#
# ⚠⚠ Two more things the plain `-MMD -MP` form got wrong, both fixed by
# DEPFLAGS above plus $(filter %.c,$^) in the multi-source recipes:
#   - without -MF, gcc writes each .d NEXT TO ITS SOURCE, so a multi-source
#     recipe's deps landed in src/host/ where -include can never see them:
#     test_sa_master_volume and test_spawn_command had NO header tracking at
#     all, and a green run meant nothing for either. Under clang the same
#     recipe is fatal outright ("cannot specify -o when generating multiple
#     output files"), which is how it was found.
#   - -include pulls the .d's header list into $^, so a bare $^ then hands
#     those .h files to the compiler as if they were sources. Compile only
#     $(filter %.c,$^).
$(BUILD_DIR)/%: %.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

# Links the unit under test rather than re-declaring it: a test that copies the
# implementation passes forever after the real one changes.
$(BUILD_DIR)/test_sa_master_volume: test_sa_master_volume.c ../../src/host/sa_master_volume.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $(filter %.c,$^) -o $@ $(LDFLAGS) -lm

$(BUILD_DIR)/test_stem_take: test_stem_take.c ../../src/host/stem_take.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) -I../../src $(filter %.c,$^) -o $@ $(LDFLAGS)

# The build's own module roots point into the build directory, so the test can
# create real trees there and check module_path_allowed() — the compiled-in
# list — admits BOTH (a fork's Master FX lives in the stock tree).
$(BUILD_DIR)/test_module_path_guard: test_module_path_guard.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) \
	  -DSCHWUNG_INSTALL_DIR='"$(CURDIR)/$(BUILD_DIR)/mpg/install"' \
	  -DSCHWUNG_STOCK_DIR='"$(CURDIR)/$(BUILD_DIR)/mpg/stock"' \
	  $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_spawn_command: test_spawn_command.c ../../src/host/spawn_command.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $(filter %.c,$^) -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_midi_in_compact: test_midi_in_compact.c ../../src/host/shadow_midi_filter.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $(filter %.c,$^) -o $@ $(LDFLAGS)

# shadow_led_queue.c reaches unified_log.h -> "host/schwung_paths.h", so it
# needs src/ on the include path as well as src/host (the fork's headers are
# split that way; upstream's are not).
$(BUILD_DIR)/test_overtake_native_led_repaint: test_overtake_native_led_repaint.c ../../src/host/shadow_led_queue.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) -D_POSIX_C_SOURCE=200809L $(INCLUDES) -I../../src $(filter %.c,$^) -o $@ $(LDFLAGS)

# Header-only unit: link_audio_in_trim_pos lives in link_audio.h, so the
# DEPFLAGS header tracking above is what keeps this honest when it changes.
$(BUILD_DIR)/test_link_audio_backlog_trim: test_link_audio_backlog_trim.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $(filter %.c,$^) -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_link_audio_conceal: test_link_audio_conceal.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $(filter %.c,$^) -o $@ $(LDFLAGS)

# Header-only unit: display_pull_serve lives in display_pull.h.
$(BUILD_DIR)/test_display_pull: test_display_pull.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $(filter %.c,$^) -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_link_audio_reorder: test_link_audio_reorder.c ../../src/host/link_audio_reorder.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_forward_channel: test_forward_channel.c ../../src/host/forward_channel.h ../../src/host/shadow_chain_types.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $<

$(BUILD_DIR)/test_control_layout: test_control_layout.c ../../src/host/shadow_constants.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_direct_fanout: test_direct_fanout.c ../../src/host/shadow_direct_fanout.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

# AddressSanitizer: one case hands the helper a buffer that ends mid-message,
# and only a read past it — not the result — shows a missing bounds check.
$(BUILD_DIR)/test_power_sysex_out: test_power_sysex_out.c ../../src/host/shadow_led_queue.c ../../src/host/shim_power_gate.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -fsanitize=address -fno-omit-frame-pointer $(DEPFLAGS) -D_POSIX_C_SOURCE=200809L $(INCLUDES) -I../../src $(filter %.c,$^) -o $@ $(LDFLAGS) -fsanitize=address

$(BUILD_DIR)/test_shim_power_gate: test_shim_power_gate.c ../../src/host/shim_power_gate.h ../../src/host/shadow_constants.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_native_host: test_native_host.c ../../src/host/native_host.h ../../src/host/master_volume_curve.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS) -lm

# Header-only units: name the headers so a FIRST build (no .d yet) still
# rebuilds when they change.
$(BUILD_DIR)/test_set_request: test_set_request.c ../../src/host/shadow_set_request.h ../../src/host/shadow_loaded_set_policy.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

# chain_idle_tick.h lives with the chain DSP and is standalone by construction
# (it includes no chain_internal.h), so the unit compiles against that dir
# instead of src/host.
$(BUILD_DIR)/test_chain_idle_tick: test_chain_idle_tick.c ../../src/modules/chain/dsp/chain_idle_tick.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) -I../../src/modules/chain/dsp $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_chain_clock_state: test_chain_clock_state.c ../../src/modules/chain/dsp/chain_clock_state.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_shadow_param_queue: test_shadow_param_queue.c ../../src/host/shadow_param_queue.h ../../src/host/shadow_constants.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_move_clock_setting: test_move_clock_setting.c ../../src/host/move_clock_setting.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_move_settings_text: test_move_settings_text.c ../../src/host/move_settings_text.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_ext_midi_in: test_ext_midi_in.c ../../src/host/ext_midi_in.h ../../src/host/shadow_constants.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_remote_surface: test_remote_surface.c ../../src/host/remote_surface.h ../../src/host/shadow_midi_inject_writer.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_seq_midi_bridge: test_seq_midi_bridge.c ../../src/host/seq_midi_bridge.h ../../src/host/shadow_constants.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_corun_back_top: test_corun_back_top.c ../../src/host/corun_back_top.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD_DIR)/test_render_pool: test_render_pool.c ../../src/host/render_pool.h ../../src/host/shim_thread.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

-include $(TARGETS:=.d)

test: $(TARGETS)
	@for t in $(TARGETS); do \
		echo "==> $$t"; \
		$$t || exit 1; \
	done

clean:
	rm -rf $(BUILD_DIR)
