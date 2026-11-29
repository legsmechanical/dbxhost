#!/usr/bin/env bash
# The track-type conversions run on the audio thread (set_param, and conv_step
# from the render). This pins their SOURCE: no direct allocator call (calloc,
# malloc, drum_clip_new, ...) in the files below, and no dl_w in
# seq8_convert.c — dl_w may calloc a lane block when the pool is empty
# (lane_take), so the conversion uses dl_w_pool, and conv_ready owns every
# lane ahead from the pool. It cannot see an allocation reached through a
# helper; tests/test_convert_drum_ring.c checks that at run time (drum_clip_new
# calls and lane_rt_allocs unchanged across every conversion, with the ring
# and the lane pool drained). The drum-clip safety nets are pinned the same
# way: a Capture's commit and a clip import (seq8_set_param.c,
# sp_track_clip.c), a merge's placement (merge_place in seq8.c), a row copy
# and a drum Undo / Redo (sp_globals_edit.c, drum_row_restore in seq8.c) take
# a missing drum clip from the ring (drum_clip_ensure).
set -uo pipefail
cd "$(dirname "$0")/.." || exit 2
files=(dsp/seq8_convert.c dsp/setparam/sp_track_config2.c dsp/setparam/sp_track_drum.c
       dsp/seq8_set_param.c dsp/setparam/sp_track_clip.c dsp/setparam/sp_globals_edit.c)
for f in "${files[@]}"; do
    [ -f "$f" ] || { echo "FAIL: $f is gone - the pin pins nothing" >&2; exit 1; }
done
hits=$(grep -nE '\b(drum_clips_alloc|drum_clip_new|calloc|malloc|realloc|strdup|posix_memalign|mmap)[[:space:]]*\(' "${files[@]}")
if [ -n "$hits" ]; then
    echo "FAIL: an allocation on the conversion path (the audio thread):" >&2
    echo "$hits" >&2
    exit 1
fi
if grep -nE '\bdl_w[[:space:]]*\(' dsp/seq8_convert.c; then
    echo "FAIL: dl_w in seq8_convert.c (it callocs a lane when the pool is empty: dl_w_pool)" >&2
    exit 1
fi
# drum_row_restore, inside seq8.c
dr=$(awk '/^static void drum_row_restore\(/,/^}/' dsp/seq8.c)
[ -n "$dr" ] || { echo "FAIL: drum_row_restore not found in seq8.c - the pin pins nothing" >&2; exit 1; }
if echo "$dr" | grep -qE '\b(drum_clips_alloc|drum_clip_new|calloc|malloc|realloc|strdup)[[:space:]]*\('; then
    echo "FAIL: an allocation in drum_row_restore (the audio thread)" >&2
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
