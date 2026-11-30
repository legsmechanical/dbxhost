/* tests/test_song_combine_fuzz_at.c — the Combine fuzz with pad pressure
 * (FUZZAT=1): a pressure lane on some of track 1's clips, held across launches
 * of the same clip and across a combined span's edges. Seeds 1..200. */
#define FUZZ_AT 1
#include "test_song_combine_fuzz.c"
