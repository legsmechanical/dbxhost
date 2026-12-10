#!/usr/bin/env bash
set -euo pipefail

# The link-subscriber sidecar has two independent jobs, each with its own switch:
#
#   link_audio_routing  - the rebuild: Move's per-track audio comes back in
#                          (derived from track routing, see
#                          test_link_routing_is_derived.sh)
#   link_audio_publish  - Schwung->Link: Schwung-N / Schwung-Master sinks out
#                          to Live
#
# dbxhost#9: the monitor gated the sidecar on routing ALONE, so in any set with
# no track routed to Move it was killed and Schwung->Link silently published
# nothing. The fix has three parts, and each is pinned here:
#
#   1. the monitor keeps the sidecar alive while EITHER switch is on;
#   2. every shim write into the publish segment is gated on the publish
#      switch, so Schwung->Link off costs the audio thread nothing;
#   3. the sidecar takes Move's tracks only while the shim says the rebuild
#      wants them (move_in_wanted), so publish-only does not make Move encode
#      four tracks nobody reads.
#
# Plus the zombie: a WNOHANG wait straight after SIGKILL left a <defunct>
# link-subscriber per kill.

proc="src/host/shadow_process.c"
shim="src/schwung_shim.c"
sub="src/host/link_subscriber.cpp"
hdr="src/host/link_audio.h"
fail=0
die() { echo "FAIL: $*" >&2; fail=1; }

# --- 1. monitor lifecycle -----------------------------------------------------
if grep -qE '!host\.link_audio->enabled *\|\| *!link_audio_routing_enabled\) *\{' "$proc"; then
  die "$proc gates the subscriber on link_audio_routing alone again (dbxhost#9):"
  echo "      Schwung->Link publishes nothing when no track is routed to Move." >&2
fi
if ! tr -s ' \n' ' ' < "$proc" | grep -qF '!(link_audio_routing_enabled || link_audio_publish_enabled)'; then
  die "$proc no longer keeps the subscriber alive while routing OR publish is on."
fi

# --- zombie: the post-SIGKILL wait must block --------------------------------
if grep -qE 'waitpid\(link_sub_pid, *NULL, *WNOHANG\)' "$proc"; then
  die "$proc reaps the SIGKILLed subscriber with WNOHANG again: the child is"
  echo "      usually not dead yet, link_sub_pid is reset, and it stays <defunct>." >&2
fi

# --- 2. every publish-segment write is gated on the publish switch -----------
# Each writer reaches a slot as `&shadow_pub_audio_shm->slots[...]`. The gating
# condition sits on the enclosing `if` / assignment a few lines above, so look
# back ten lines from each one. The active-flag block (which handles
# publish OFF explicitly) assigns `.active` directly and is not matched.
writers=$(grep -n '&shadow_pub_audio_shm->slots\[' "$shim" | cut -d: -f1)
n=0
for ln in $writers; do
  n=$((n + 1))
  start=$((ln > 10 ? ln - 10 : 1))
  if ! sed -n "${start},${ln}p" "$shim" | grep -q 'link_audio_publish_enabled'; then
    die "$shim:$ln writes the publish segment without checking link_audio_publish_enabled."
    echo "      With Schwung->Link off nothing reads it, and this is the audio thread." >&2
  fi
done
# Zero matched would make the loop above vacuous: six writers exist today
# (fallback slot, Move bus, three slot paths, master).
if [ "$n" -lt 6 ]; then
  die "expected at least 6 publish-segment writers in $shim, found $n."
  echo "      If writers were merged, update this count; if the grep broke, fix it." >&2
fi

# --- 3. Move track subscriptions follow the rebuild --------------------------
if ! grep -q 'volatile int *move_in_wanted;' "$hdr"; then
  die "$hdr lost link_audio_pub_shm_t.move_in_wanted."
fi
if ! grep -qE 'move_in_wanted = link_audio_routing_enabled;' "$shim"; then
  die "$shim no longer writes move_in_wanted from link_audio_routing."
fi
if ! grep -qE 'slot_idx >= 0 && !move_in_wanted' "$sub"; then
  die "$sub subscribes to Move's tracks even when the rebuild does not want them."
fi
if ! grep -qE 'move_in_wanted != move_in_subscribed' "$sub"; then
  die "$sub no longer re-runs its subscription pass when move_in_wanted changes."
fi
# The pub segment must be opened BEFORE the main loop, so the first
# subscription pass already reads move_in_wanted (a ~1 s retry let it run
# without, and publish-only launches flickered every Schwung-N in Live).
if ! awk '/try_open_pub_shm\(\);/{seen=1} /while \(g_running\)/{exit !seen}' "$sub"; then
  die "$sub no longer opens the pub segment before its main loop."
fi
# Published buffers are stamped on LINK'S clock (CLOCK_MONOTONIC_RAW on Linux),
# never steady_clock (CLOCK_MONOTONIC): the two drift apart with uptime, and at
# -372 ms Live dropped every Schwung buffer while Move's own channels played.
if grep -q 'steady_clock::now' "$sub"; then
  die "$sub uses steady_clock again: Link's clock is CLOCK_MONOTONIC_RAW, and"
  echo "      the drift between them makes Live drop every published buffer." >&2
fi
if ! grep -q 'link.clock().micros()' "$sub"; then
  die "$sub no longer stamps published buffers from link.clock()."
fi
if ! grep -q 'frames_behind' "$sub"; then
  die "$sub stamps every block of one drain with the same time again."
fi
# move_in_wanted is the LAST member, so the slot offsets never move; a member
# added after it must bump LINK_AUDIO_PUB_SHM_VERSION too.
if ! awk '/move_in_wanted;/{getline; exit !/link_audio_pub_shm_t/}' "$hdr"; then
  die "$hdr: move_in_wanted is no longer the last member of link_audio_pub_shm_t."
fi
if grep -qE 'define LINK_AUDIO_PUB_SHM_VERSION 1\b' "$hdr"; then
  die "$hdr: the pub segment layout changed but LINK_AUDIO_PUB_SHM_VERSION is still 1."
fi

[ "$fail" -eq 0 ] && echo "PASS: link publish lifecycle (routing/publish switches, gating, zombie)"
exit "$fail"
