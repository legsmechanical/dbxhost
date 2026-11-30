/* tests/test_song_combine_fuzz_drum_fx2.c — the Combine fuzz with track 2 a
 * drum track (FUZZDRUM=2) and arpeggios (FUZZFX=2: SEQ ARP on the melodic
 * track's clips), seeds 1..400. No play, live or combined, may leave a note
 * sounding or hold one on to the end; the songs that still differ are named
 * below and must be exactly these. */
#define FUZZ_DRUM 2
#define FUZZ_FX 2
#define FUZZ_FX_KNOWN 30,114,150,189,216,286,301
#include "test_song_combine_fuzz.c"
