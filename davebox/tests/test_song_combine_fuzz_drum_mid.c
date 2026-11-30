/* tests/test_song_combine_fuzz_drum_mid.c — the Combine fuzz with a drum track (FUZZDRUM=1),
 * played from a step past the start and combined while it plays (FUZZMID=1).
 * Seeds 1..200. */
#define FUZZ_DRUM 1
#define FUZZ_MID 1
#include "test_song_combine_fuzz.c"
