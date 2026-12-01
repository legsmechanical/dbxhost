/* tests/test_song_combine_fuzz_drum_fx2.c — the Combine fuzz with track 2 a
 * drum track (FUZZDRUM=2) and arpeggios (FUZZFX=2: SEQ ARP on the melodic
 * track's clips), seeds 1..400. No play, live or combined, may leave a note
 * sounding or hold one on to the end. */
#define FUZZ_DRUM 2
#define FUZZ_FX 2
#include "test_song_combine_fuzz.c"
