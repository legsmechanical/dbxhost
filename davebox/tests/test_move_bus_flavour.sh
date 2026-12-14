#!/usr/bin/env bash
# Source-invariant pins for the MOVE flavour of sound mode (P8a 1b).
#
# Everything here is a silent failure mode: the module keeps loading, the screen
# keeps drawing, and the only symptom is a row that reads empty or writes into
# the void. None of it is reachable from a unit test without stubbing the whole
# shadow param bus, so it is pinned at the source.
set -u
cd "$(dirname "$0")/.." || exit 2
fail=0
ok()   { echo "  ok   — $1"; }
bad()  { echo "  FAIL — $1"; fail=1; }

echo "move-bus flavour invariants:"

# 1. The `move_fx:` prefix is 1-BASED and built in exactly ONE place. A second
#    site is how an off-by-one gets fixed on one screen and not the other —
#    and there are now two screens addressing a bus (sound mode's strip and
#    session view's level knob), which is exactly when that starts to bite.
n=$(grep -c "'move_fx:'" ui/*.mjs | awk -F: '{s+=$2} END {print s+0}')
[ "$n" = "1" ] && ok "move_fx: prefix built once (moveBusComp)" \
                || bad "move_fx: prefix built in $n places — must be 1 (moveBusComp)"
grep -q "^export function moveBusComp" ui/ui_engine.mjs \
    && ok "the bus key builders live in ui_engine (shared by both screens)" \
    || bad "moveBusComp is gone from ui_engine — the key builders have scattered"
# The bus is WHICH MOVE INSTRUMENT the track plays — its channel, which is what
# the Instrument row sets. NOT the track index: track 6 may play `Move 2`, and
# reading the index there opens another instrument's inserts silently.
n=$(grep -c "moveBusForChannel(" ui/*.mjs | awk -F: '{s+=$2} END {print s+0}')
[ "$n" -ge 3 ] && ok "bus number resolved through moveBusForChannel at every site" \
               || bad "only $n moveBusForChannel site(s) — expected the definition plus both screens"
grep -qE "moveBusForChannel\((GS|S)\.trackChannel\[" ui/ui_sound.mjs \
    && ok "sound mode's bus follows the track's Move instrument (channel), not its index" \
    || bad "moveBusFor no longer derives the bus from the track's channel"
grep -qE "moveBusForChannel\((GS|S)\.trackChannel\[" ui/ui_tick.mjs \
    && ok "session view's bus follows the track's channel too" \
    || bad "the session-view level resolver no longer derives the bus from the channel"
grep -q "return n < 1 ? 1 : (n > MOVE_BUSES ? MOVE_BUSES : n);" ui/ui_engine.mjs \
    && ok "the bus is clamped to Move's four instruments" \
    || bad "moveBusForChannel no longer clamps the bus to 1-4"

echo "mixer-position level rows (one row kind, two backing stores):"
# A chain slot and a Move bus are alternative occupants of ONE mixer position,
# so their five level rows are the same rows in the same place. The failure this
# pins is silent: a SLOT level written through queueWrite() lands in the
# COMPONENT namespace, so the row moves on screen and the value goes nowhere.
grep -q "^const SLOT_LEVELS = \[" ui/ui_sound.mjs \
    && ok "the slot's level rows are declared once" \
    || bad "SLOT_LEVELS is gone — slot levels have scattered again"
n=$(grep -c "kind: 'buslevel', label: lv.label" ui/ui_sound.mjs || true)
[ "$n" = "2" ] && ok "both flavours build level rows from the same row kind" \
               || bad "$n level-row builder(s) — expected 2 (slot + bus)"
grep -q "if (sp.slot) queueSlotCfgWrite(sp.key, v, !!sp.int);" ui/ui_sound.mjs \
    && ok "a slot level edit goes to the SLOT queue, not the component one" \
    || bad "slot level edits no longer route to queueSlotCfgWrite — writes would vanish"
grep -q "if (_r.spec.slot) queueSlotCfgWrite(_r.spec.key, _r.val, true);" ui/ui_sound.mjs \
    && ok "a slot toggle (mute/solo) goes to the SLOT queue too" \
    || bad "slot toggles no longer route to queueSlotCfgWrite"
grep -q "r.spec.slot$" ui/ui_sound.mjs \
    && ok "the level READ picks its store from the same flag as the write" \
    || bad "read and write disagree about which store a level row uses"
# int-vs-fixed rides on the QUEUED ITEM. Three drains used to re-find the row in
# a table to decide; a row that left that table silently started writing "1.000"
# where the host parses with atoi, turning a mute into a level.
# ⚠ Pins the w.int BRANCH, not the formatter on the other side of it. It used
# to spell out ": w.val.toFixed(3)", so switching volume to faderWire's five
# decimals (2026-09-11) failed a guard that is about table lookups, not
# precision. The intent is unchanged: every drain decides int-ness from w.int.
n=$(grep -c "w.int ? String(w.val) :" ui/ui_sound.mjs || true)
[ "$n" = "3" ] && ok "all 3 slot-write drains take int from the queued item" \
               || bad "$n drain(s) use w.int — expected 3; a table lookup has crept back"
# Grouping rules are REAL ROWS on their own line. They were briefly a flag on a
# neighbouring row, which fails twice over: the render layer builds new cell
# objects and dropped the flag entirely, and even when forwarded the line landed
# inside a row's band — clipping its glyph tops and vanishing under selection.
grep -q "rows.splice(i + 1, 0, { kind: 'div' });" ui/ui_sound.mjs \
    && ok "grouping rules are inserted as their own rows" \
    || bad "the grouping rules are no longer rows — a flag will be dropped by the cell mapper"
# ⚠ Re-anchored 2026-08-27: this matched the literal `fill_rect(0, ...)` and the
# box-aware refactor changed that 0 to the list's own left edge, with the divider
# behaving identically. Per this file's own warning two checks below, pin the
# MECHANISM — a 1px rule, full row width, centred in the band — and let the
# origin expression move.
grep -qE "if \(row\.divider\) \{ fill_rect\([A-Za-z0-9_]+, y \+ \(rowH >> 1\) - 1, fillW, 1, 1\); continue; \}" ui/ui_movy.mjs \
    && ok "drawKitList draws a rule row centred in its band" \
    || bad "drawKitList no longer renders a divider row"
# ⚠ A real row is a cursor STOP unless something steps over it.
# Pinned in TWO places since 2026-08-24, after this check spent a day red for the
# wrong reason: it matched the literal `S.pickRow = pickStep(delta);`, and the
# SOUND + CONFIG arc split that line in two (the top row now has to test the
# clamped edge before committing the move) without touching the mechanism at
# all. A source pin that names one line is a pin on the LINE, not on the
# behaviour — so the second grep below pins the part that actually matters and
# survives the call site being rearranged again.
grep -q "const next = pickStep(delta);" ui/ui_sound.mjs \
    && ok "the jog's pick step goes through pickStep" \
    || bad "the jog no longer routes its cursor move through pickStep"
grep -q "kind !== 'div'" ui/ui_sound.mjs \
    && ok "...and pickStep is what steps OVER the rules" \
    || bad "pickStep no longer skips divider rows — the list stops on nothing"
n=$(grep -c "kind !== 'div'" ui/ui_sound.mjs || true)
[ "$n" -ge 1 ] && ok "pickStep knows what a rule is" \
               || bad "pickStep no longer recognises a rule row"
grep -q "kind: 'settings', label: 'LFOs'" ui/ui_sound.mjs \
    && ok "the settings door is LFOs (2026-09-04: the Knobs row moved to MACROS, the LFOs are all that is behind it)" \
    || bad "the LFOs door is gone or renamed"

echo "session-view level knob (both flavours):"
# A Move-routed track is a mixer position exactly like a chain slot, so its
# level knob must work. The bug this pins: the handler asked "is this track a
# Schwung chain" and bailed on everything else, killing the level knob on
# tracks 1-4 (Move-routed by DEFAULT) — half the session view, silently.
grep -q "if (S.sessVolBus\[knobIdx\] <= 0) {" ui/ui_input_cc.mjs \
    && ok "the level knob serves a Move bus as well as a chain slot" \
    || bad "_sessionKnobVolume gates on the chain route again — Move tracks lose their level knob"
grep -q "engineSet(0, moveBusComp(_bus), _wKey, _v);" ui/ui_tick.mjs \
    && ok "a Move-routed track's pending level writes the BUS fader" \
    || bad "the session level write no longer reaches the bus — turns would vanish"
# The cached level belongs to whatever source it was read from. Re-routing a
# track, or pointing it at another Move instrument, must re-seed it or the first
# detent jumps from a level that belongs to something else.
grep -q "if (S.sessVolBus\[_t\] !== _bus) {" ui/ui_tick.mjs \
    && ok "a changed source invalidates the cached level" \
    || bad "the level cache is no longer invalidated when the track's source changes"
grep -q "S.sessVolBus\[_t\] = -1;" ui/ui_dsp_bridge.mjs \
    && ok "a project load drops the cached levels (they belong to the old project)" \
    || bad "the level cache survives a project load — first turn moves from a stale base"

# 2. A bus component's :module takes a DSP PATH; a chain component takes an ID.
#    Passing an id loads nothing (the host answers error 7 and the row stays
#    empty), so the branch that picks between them must stay.
grep -q "engineLoadModule(slot, comp, bus ? (mod.path || '') : mod.id" ui/ui_sound.mjs \
    && ok "bus inserts still load by DSP path, chain components by id" \
    || bad "loadSelected no longer distinguishes bus PATH from chain ID"

# 3. Move>Slot is retired host-side — no key, no row, nowhere.
if grep -rqE "['\"]move_to_slot['\"]" ui/*.mjs dsp/*.c 2>/dev/null; then
    bad "move_to_slot is back; the host has no such key (retired in P8a 1a)"
else
    ok "no move_to_slot survivor"
fi

# 4. Both Move- and Schwung-routed tracks take the same door into sound mode.
#    EVERY route now takes it, EXT included: `Track to` lives on that screen, so
#    refusing entry would strand a MIDI-routed track with nowhere to route it
#    back from. The old gate reported 'NO SOUND TO EDIT' and was a trap once the
#    destination row moved in — it was fixed on the tick-side FOLLOW first and
#    left open at the ENTRY, which is the half a user actually hits.
# ⚠ Match the CALL, not the words: the code comment explains the old refusal and
# names it, so a bare string grep pins the comment and fails on a correct tree.
grep -q "showActionPopup('NO SOUND TO EDIT'" ui/ui_input_cc.mjs \
    && bad "the route gate is back — an EXT track cannot reach its own Track to row" \
    || ok "Shift+Note/Session opens Track Control on EVERY route"
# Both halves, pinned together so neither can be fixed alone again.
grep -q "if (S.trackRoute\[_nt\] === 1) {" ui/ui_tick.mjs \
    && ok "tick still picks the Move flavour by route" \
    || bad "the tick-side flavour choice is gone"
grep -qE "trackRoute\[_nt\] !== 0\) \{\s*$" ui/ui_tick.mjs \
    && bad "tick closes the screen on EXT again — the other half of the same trap" \
    || ok "tick keeps Track Control open on an EXT track"

# 5. Co-run entry from sound mode goes through the consume-flag, not an import:
#    ui_sound importing ui_corun would close a cycle.
grep -qE "^import .*ui_corun" ui/ui_sound.mjs \
    && bad "ui_sound imports ui_corun — that closes an import cycle" \
    || ok "ui_sound does not import ui_corun (co-run via soundConsumeCoRunRequest)"
grep -q "soundConsumeCoRunRequest" ui/ui_tick.mjs \
    && ok "the tick consumes the co-run request" \
    || bad "nothing consumes soundConsumeCoRunRequest — the SYNTH row is dead"

# 6. The volume knob's target is derived in ONE place. Both halves of this are
#    silent: a Move bus that does NOT claim the knob lets Move move its master
#    AND writes the turn into chain slot 0 (S.slot is pinned to 0 on a bus), and
#    a write site that bypasses volTarget() sends a bus value to a chain key.
n=$(grep -c "engineSetSlotParam(S.slot, SLOT_LEVEL_KEY" ui/ui_sound.mjs || true)
[ "$n" = "0" ] && ok "no volume write bypasses writeVolLevel()" \
                || bad "$n volume write(s) bypass writeVolLevel() — bus value into a chain key"
grep -q "claimVolume(S.slot);" ui/ui_sound.mjs \
    && ok "the Move flavour CLAIMS the volume knob" \
    || bad "soundEnterMove no longer claims the knob — Move's master will move too"

# 7. Retarget keeps your place ONLY when you were inside a block's editor. Any
#    other origin (picker, slot settings, a preset list) must land on the block
#    list — otherwise switching tracks drops you a level deeper than you were,
#    and the two flavours disagree about it.
grep -q "const keepPlace = !leftMoveBus && S.view === VIEW_EDIT;" ui/ui_sound.mjs \
    && ok "retarget keeps your place only from inside a block editor" \
    || bad "the retarget landing rule changed — picker vs editor asymmetry is back"

echo "co-run return-to-origin (1d):"
# 8. Note/Session is a co-run EXIT (to Session View since 2026-09-30). Back
#    exits only at the top of Move's menu: Move owns it for its own menus.
grep -q "if (d2 === 127) { S.pendingSessionAfterCoRun = true; exitMoveNativeCoRun(); }" ui/ui_input_cc.mjs \
    && ok "Note/Session exits Move co-run" \
    || bad "Menu no longer exits Move co-run — with Back owned by Move there is no way out"
# 9. The origin is recorded at ENTRY. Nothing on the return path can infer it:
#    sound mode is exited on the way in.
grep -q "enterMoveNativeCoRun(_cr, 'sound')" ui/ui_tick.mjs \
    && ok "the SYNTH row records a 'sound' origin" \
    || bad "co-run entry from sound mode no longer passes its origin"
grep -q "S.moveCoRunOrigin = (origin === 'sound')" ui/ui_corun.mjs \
    && ok "enterMoveNativeCoRun stores the origin" \
    || bad "the origin is not stored — Menu will always land on track view"
# 10. The FX-bus picker's old entry point is gone, and must NOT come back as a
#     second Menu meaning: the buses live in sound mode now.
grep -rqE "S\.coRunOverlayScreen" ui/*.mjs \
    && bad "coRunOverlayScreen is back — Menu has two meanings in co-run again" \
    || ok "the co-run FX-picker overlay entry is gone"

echo "bus mute/solo rows:"
# 11. The bus's mixer state is reachable at all. A host that gates the mix on
#     move_fx:N:muted with no row to set it is a feature nobody can use.
for k in muted soloed; do
    grep -q "key: '$k', label:" ui/ui_sound.mjs \
        && ok "the Move bus has a $k row" \
        || bad "the Move bus has no $k row — the host state is unreachable from the UI"
done
# 12. A 0/1 value has nothing to scrub, so the click IS the edit — entering the
#     level editor on a toggle leaves a row you can only change by jog-turning
#     past 1.
grep -q "if (_r.spec.toggle)" ui/ui_sound.mjs \
    && ok "jog-click flips a toggle row instead of opening the level editor" \
    || bad "toggle rows fall through to the level editor"
# 13. Written as an int. The host parses these with atoi, so "1.000" would read
#     back as a level in the set meta file.
grep -q "queueWrite(_r.spec.key, String(_r.val), _r.spec.comp)" ui/ui_sound.mjs \
    && ok "a toggle writes an int, not a fixed-point level" \
    || bad "toggle writes are not integers"
# 14. Solo is exclusive host-side, so flipping it invalidates every other row.
grep -q "if (_r.spec.key === 'soloed') S.pendingAction = { t: 'names' }" ui/ui_sound.mjs \
    && ok "flipping solo re-reads the other rows" \
    || bad "solo does not trigger a re-read — other rows will show a stale solo"

exit $fail
