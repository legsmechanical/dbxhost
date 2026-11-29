#!/usr/bin/env bash
# The track-type conversions run on the audio thread (set_param, and conv_step
# from the render): they take drum clips from the ring the feeder fills
# (drum_clips_take, dc_ring_take) and ask the feeder for grown memory, never
# allocating themselves. So do the drum-clip safety nets: a Capture's commit
# and a clip import (seq8_set_param.c, sp_track_clip.c) and a merge's
# placement (merge_place in seq8.c) take a missing drum clip from the ring
# (drum_clip_ensure). tests/test_convert_drum_ring.c drives each with the ring
# drained and counts drum_clip_new calls at run time; this pins the source, so
# a new allocation in these files fails here before anything runs.
set -uo pipefail
cd "$(dirname "$0")/.." || exit 2
files=(dsp/seq8_convert.c dsp/setparam/sp_track_config2.c dsp/setparam/sp_track_drum.c
       dsp/seq8_set_param.c dsp/setparam/sp_track_clip.c)
for f in "${files[@]}"; do
    [ -f "$f" ] || { echo "FAIL: $f is gone - the pin pins nothing" >&2; exit 1; }
done
hits=$(grep -nE '\b(drum_clips_alloc|drum_clip_new|calloc|malloc|realloc|strdup|posix_memalign|mmap)[[:space:]]*\(' "${files[@]}")
if [ -n "$hits" ]; then
    echo "FAIL: an allocation on the conversion path (the audio thread):" >&2
    echo "$hits" >&2
    exit 1
fi
# merge_place, inside seq8.c (which allocates elsewhere, off the audio thread)
mp=$(awk '/^static void merge_place\(/,/^}/' dsp/seq8.c)
[ -n "$mp" ] || { echo "FAIL: merge_place not found in seq8.c - the pin pins nothing" >&2; exit 1; }
if echo "$mp" | grep -qE '\b(drum_clips_alloc|drum_clip_new|calloc|malloc|realloc|strdup)[[:space:]]*\('; then
    echo "FAIL: an allocation in merge_place (the audio thread)" >&2
    exit 1
fi
# control: the pattern finds an allocation where there is one
if ! grep -qE '\bdrum_clip_new[[:space:]]*\(' dsp/seq8.c; then
    echo "FAIL: control - the pattern no longer finds drum_clip_new in seq8.c" >&2
    exit 1
fi
echo "PASS: no allocation on the conversion path"
