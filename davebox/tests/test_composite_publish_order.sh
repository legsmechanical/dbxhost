#!/usr/bin/env bash
# An Audio track's combined region is a COMPOSITE (au_clip_t npart + its part
# arrays), written on the song's side and read by the save worker on its own
# thread (au_save_state). The worker reads the count, then that many parts; a
# count stored before its parts lets it save a half-written composite (parts
# of the slot's last contents, or zeros) as the project's. So every writer
# publishes the count LAST, with a release store, and the reader acquires it.
# This pins the SOURCE (a race the single-threaded harness cannot produce):
#   - song_comb_apply and song_au_origin (the song's files, dsp/seq8_song*.c)
#     store npart only through __atomic_store_n(..., __ATOMIC_RELEASE), after
#     their last part write;
#   - au_save_state (seq8_audio.c) loads it with __ATOMIC_ACQUIRE.
set -uo pipefail
cd "$(dirname "$0")/.." || exit 2
fail=0
for fn in song_comb_apply song_au_origin; do
    body=$(awk "/^static [a-z_ ]+\\*?${fn}\\(/,/^}/" dsp/seq8_song*.c)
    [ -n "$body" ] || { echo "FAIL: $fn not found in dsp/seq8_song*.c - the pin pins nothing" >&2; exit 1; }
    if echo "$body" | grep -nE -- '->npart[[:space:]]*=[^=]'; then
        echo "FAIL: $fn stores npart plainly (the save worker may read the count before the parts)" >&2
        fail=1
    fi
    pub=$(echo "$body" | grep -nE '__atomic_store_n\(&[a-z]+->npart,.*__ATOMIC_RELEASE\)' | tail -1 | cut -d: -f1)
    last=$(echo "$body" | grep -nE -- '->(poff|prow|pst|pln|pspan)(\[[a-z]+\])?[[:space:]]*=[^=]' | tail -1 | cut -d: -f1)
    if [ -z "$pub" ]; then
        echo "FAIL: $fn does not publish npart with a release store" >&2; fail=1
    elif [ -z "$last" ]; then
        echo "FAIL: $fn writes no parts - the pin pins nothing" >&2; fail=1
    elif [ "$pub" -le "$last" ]; then
        echo "FAIL: $fn publishes npart (line $pub of it) before its last part write (line $last)" >&2; fail=1
    fi
done
sv=$(awk '/^static void au_save_state\(/,/^}/' dsp/seq8_audio.c)
[ -n "$sv" ] || { echo "FAIL: au_save_state not found - the pin pins nothing" >&2; exit 1; }
if ! echo "$sv" | grep -qE '__atomic_load_n\(&cl->npart, __ATOMIC_ACQUIRE\)'; then
    echo "FAIL: au_save_state does not acquire npart (its parts may be read before the count's store)" >&2
    fail=1
fi
[ "$fail" = 0 ] && echo "PASS: a composite's part count is published last (release) and read first (acquire)"
exit "$fail"
