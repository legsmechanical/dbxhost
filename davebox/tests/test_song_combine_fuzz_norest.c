/* tests/test_song_combine_fuzz_norest.c — the Combine fuzz with cc targets
 * that half the time have no recorded resting value (FUZZNOREST=1): a lane
 * gives back its source's first point, a combined lane what its span's last
 * region gave back. Seeds 1..200. */
#define FUZZ_NOREST 1
#include "test_song_combine_fuzz.c"
