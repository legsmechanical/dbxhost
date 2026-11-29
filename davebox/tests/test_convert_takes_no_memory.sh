#!/usr/bin/env bash
# The track-type conversions run on the audio thread (set_param, and conv_step
# from the render): they take drum clips from the ring the feeder fills
# (drum_clips_take, dc_ring_take) and ask the feeder for grown memory, never
# allocating themselves. tests/test_convert_drum_ring.c counts drum_clip_new
# calls across the conversions at run time; this pins the source, so a new
# allocation in these files fails here before anything runs.
set -uo pipefail
cd "$(dirname "$0")/.." || exit 2
files=(dsp/seq8_convert.c dsp/setparam/sp_track_config2.c dsp/setparam/sp_track_drum.c)
for f in "${files[@]}"; do
    [ -f "$f" ] || { echo "FAIL: $f is gone - the pin pins nothing" >&2; exit 1; }
done
hits=$(grep -nE '\b(drum_clips_alloc|drum_clip_new|calloc|malloc|realloc|strdup|posix_memalign|mmap)[[:space:]]*\(' "${files[@]}")
if [ -n "$hits" ]; then
    echo "FAIL: an allocation on the conversion path (the audio thread):" >&2
    echo "$hits" >&2
    exit 1
fi
# control: the pattern finds an allocation where there is one
if ! grep -qE '\bdrum_clip_new[[:space:]]*\(' dsp/seq8.c; then
    echo "FAIL: control - the pattern no longer finds drum_clip_new in seq8.c" >&2
    exit 1
fi
echo "PASS: no allocation on the conversion path"
