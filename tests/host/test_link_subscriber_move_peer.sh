#!/usr/bin/env bash
# The Link Audio sidecar picks THIS device's Move by hostname, once, in the
# discovery callback (link_move_peer.h, unit-tested by test_link_move_peer.c).
# What that unit cannot see is whether link_subscriber.cpp asks it: a name
# filter there ("Move" anywhere in the peer name, or a fixed list of Move-N
# spellings) misses a renamed Move ("Move3", a custom hostname) and takes a
# second Move on the network for ours.
set -u
cd "$(dirname "$0")/../.." || exit 2
F=src/host/link_subscriber.cpp
fail=0; say() { echo "FAIL: $*" >&2; fail=1; }

grep -q '#include "link_move_peer.h"' "$F" || say "link_subscriber.cpp does not include link_move_peer.h"
grep -q 'gethostname(' "$F" || say "the Move peer is not matched against the hostname"
grep -q 'lmp_choose_peer(' "$F" || say "discovery does not choose the Move peer with lmp_choose_peer"
grep -q 'ch.peerName == "Schwung"' "$F" || say "our own peer is not excluded from the candidates"
grep -q 'lmp_track_slot(pc.name' "$F" || say "slot mapping does not use lmp_track_slot"
grep -qE 'find\("Move"\)|link_peer_is_move|peerName == "Move"' "$F" \
    && say "a fixed Move peer-name filter is back in link_subscriber.cpp"

[ "$fail" = 0 ] && echo "PASS: link subscriber picks the Move peer by hostname" || exit 1
