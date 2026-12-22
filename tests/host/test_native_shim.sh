#!/usr/bin/env bash
# tests/host/test_native_shim.sh — what the shim does when it is preloaded into
# the stand-in instead of Move (src/host/native_host.h).
#
# The decisions with logic in them are unit-tested (test_native_host.c), and the
# stand-in runs for real against a fake device (test_native_driver.sh). The shim
# itself cannot be linked into a unit test, so this pins the places where
# leaving native mode out would be silent: a dark panel, no sound, a dead knob.
set -u
cd "$(dirname "$0")/../.." || exit 2
s=src/schwung_shim.c
fail=0; ok(){ echo "  ok   — $1"; }; bad(){ echo "  FAIL — $1" >&2; fail=1; }
# The code on one line, comments out.
flat="$(python3 -c 'import re,sys; print(" ".join(re.sub(r"/\*.*?\*/", " ", open(sys.argv[1]).read(), flags=re.S).split()))' "$s")"
has() { case "$flat" in *"$2"*) ok "$1" ;; *) bad "$1 — not found: $2" ;; esac; }

ctor=$(grep -n '^static void shim_spi_init(void)' "$s" | cut -d: -f1)
set_at=$(grep -n 'shim_native = dlsym(RTLD_DEFAULT, NATIVE_HOST_SYMBOL) != NULL;' "$s" | cut -d: -f1)
cb_at=$(grep -n 'schwung_spi_set_callbacks(g_spi_handle' "$s" | cut -d: -f1)
if [ -n "$ctor" ] && [ -n "$set_at" ] && [ -n "$cb_at" ] && [ "$ctor" -lt "$set_at" ] && [ "$set_at" -lt "$cb_at" ]; then
    ok "native is decided in the constructor, before any callback can run"
else bad "native is not decided before the callbacks are registered ($ctor/$set_at/$cb_at)"; fi
[ "$(grep -c 'shim_native = ' "$s")" = 2 ] && ok "and nothing changes it afterwards" || bad "shim_native is assigned somewhere else"
grep -q "define NATIVE_HOST_SYMBOL \"$(sed -n 's/.*\(dbx_native_driver\).*/\1/p' src/native/davebox_native_host.c | sort -u | head -1)\"" src/host/native_host.h \
    && ok "the stand-in exports the symbol the shim asks for" || bad "the symbol the stand-in exports is not the one the shim looks up"

want="$(sed -n 's/^#define NATIVE_HOST_SYMBOL "\(.*\)"$/\1/p' src/host/native_host.h)"
got="$(sed -n 's/^#define SEQ8_NATIVE_SYMBOL "\(.*\)"$/\1/p' davebox/dsp/seq8.c)"
[ -n "$want" ] && [ "$want" = "$got" ] && ok "dAVEBOx's engine asks for the same symbol" || bad "the engine asks for '$got', the shim for '$want'"
has "the UI is told, in both directions" 'shadow_control->native_session = shim_native ? 1 : 0;'
grep -q 'JS_NewBool(ctx, shadow_control && shadow_control->native_session)' src/shadow/shadow_ui.c \
    && grep -q '"host_native_session", JS_NewCFunction' src/shadow/shadow_ui.c \
    && ok "...through host_native_session()" || bad "host_native_session() does not answer from the control block"

echo "the panel:"
has "the display cannot be handed back" 'if (shim_native) { shadow_display_mode = 1; if (shadow_control) shadow_control->display_mode = 1; }'
# Every OTHER place that drops it must be the one door that refuses in native.
drops=$(grep -n 'shadow_display_mode = 0;' "$s" | grep -v 'static uint8_t' | cut -d: -f1)
n=0; for l in $drops; do n=$((n+1)); done
door=$(grep -n '^static void shim_dismiss_shadow_ui' "$s" | cut -d: -f1)
if [ "$n" = 2 ] && printf '%s\n' "$drops" | awk -v d="${door:-0}" '$1 > d && $1 < d + 5 {f=1} END {exit !f}'; then
    ok "a gesture drops it through one function, which does nothing in native mode"
else bad "the display is dropped in $n places (want the sync and shim_dismiss_shadow_ui)"; fi
has "...it returns first" 'static void shim_dismiss_shadow_ui(const char *why) { if (shim_native) return;'
has "Move's screen is never captured" 'int native_display_visible = !shim_native && ('
has "a volume touch draws the volume instead of hiding the UI" '} else if (shim_native) { draw_native_volume = 1;'
has "the mirror shows the frame the panel got" 'else if (shim_native) { if (shadow_panel_frame) memcpy(display_live_shm, shadow_panel_frame'

echo "the sound:"
has "the mix always runs" 'if (!shim_native && !any_slot &&'
has "it is soft-clipped once" 'if (shim_native) { mix_soft_clip_block(me_unity, me_unity_i16, FRAMES_PER_BLOCK * 2); } else if (!rebuild_from_la)'
has "the speaker gets its EQ" '(rebuild_from_la || shim_native) && speaker_eq_initialized && eq_on'

echo "the knob and the button:"
has "both are read from the hardware every frame" 'shim_power_back_frame(); shim_native_input_frame(hw_midi);'
has "a press goes where Move's prompt went" 'NATIVE_POWER_PRESS) { if (shadow_control->overtake_mode == 2 && shadow_control->power_claim) shadow_control->power_prompt = 1;'
has "the knob respects Shift and a tool that took it" 'if (!detents || shadow_shift_held || shadow_control->vol_block) return;'
has "the level is saved off the audio thread" '.native_volume_save = shim_native_volume_save,'
grep -q 'worker_hooks.native_volume_save()' src/host/shim_worker.c && ok "...by the worker" || bad "the worker never saves it"
has "the picker's LED strip leaves the power answer alone" 'int power_span = move_power_sysex_out_span(midi_out, i, HW_MIDI_OUT_SIZE); if (power_span) { i += power_span - 4; continue; } if (type == 0x90 || type == 0x80'

[ $fail = 0 ] && echo "PASS: $(basename "$0")" || echo "FAIL: $(basename "$0")"
exit $fail
