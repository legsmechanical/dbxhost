/* tests/test_song_combine_fuzz_drum_fx3.c — the Combine fuzz with track 2 a
 * drum track (FUZZDRUM=2) and echoes and arpeggios (FUZZFX=3), seeds
 * 1..400. No play, live or combined, may leave a note sounding or hold one on
 * a bar past the end. Named, the two songs whose copy's TAIL (echoes of notes
 * struck inside the span) still sounds past the span unlike live: 140, the
 * last region's note moved to a free lane of the one clip (the first
 * region's note had its lane), so the hit after the span on the lane it had
 * live no longer cuts its echoes; 142, one note on two lanes of a region,
 * its echoes ending on another tick. */
#define FUZZ_DRUM 2
#define FUZZ_FX 3
#define FUZZ_FX_KNOWN 140,142
#include "test_song_combine_fuzz.c"
