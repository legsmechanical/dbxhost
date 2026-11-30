/* tests/test_song_combine_slicer_fuzz_hard.c — the Slicer Combine fuzz with
 * the chops laid at their own places, ratchets and coarser steps (SLFZ_HARD):
 * notes that sounded otherwise than the written step they land on keep their
 * own sound (clip_t.xs), frame for frame. Seeds 1..300. */
#define SLFZ_HARD_ON 1
#include "test_song_combine_slicer_fuzz.c"
