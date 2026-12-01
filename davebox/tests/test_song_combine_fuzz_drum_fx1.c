/* tests/test_song_combine_fuzz_drum_fx1.c — the Combine fuzz with track 2 a
 * drum track (FUZZDRUM=2) and echoes (FUZZFX=1: MIDI DELAY on the lanes and
 * the melodic track), seeds 1..400. No play, live or combined, may leave a
 * note sounding or hold one on a bar past the end. */
#define FUZZ_DRUM 2
#define FUZZ_FX 1
#include "test_song_combine_fuzz.c"
