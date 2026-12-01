/* tests/test_song_combine_fuzz_bake_drum.c — the Combine fuzz with a drum
 * track whose lanes differ in their effects between the regions (FUZZBAKE=1:
 * a lane shared by both clips, its own echoes), echoes only (FUZZFX=1),
 * seeds 1..400: each such copy BAKED, its echoes out of the lane's echo
 * queue as live (a hit still sounding rings on; an echo's off waits for its
 * hit's end) and its echoes past the span's end handed on. Every song the
 * same before and after the span: none known open. */
#define FUZZ_DRUM 2
#define FUZZ_FX 1
#define FUZZ_BAKE 1
#include "test_song_combine_fuzz.c"
