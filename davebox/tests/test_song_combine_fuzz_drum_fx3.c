/* tests/test_song_combine_fuzz_drum_fx3.c — the Combine fuzz with track 2 a
 * drum track (FUZZDRUM=2) and echoes and arpeggios (FUZZFX=3), seeds
 * 1..400. No play, live or combined, may leave a note sounding or hold one on
 * a bar past the end, and every song sounds the same combined. (Two songs
 * once differed at the span's edge, both from Combine moving a hit to
 * another lane: one where two regions played the same lane on two notes,
 * one with a note on two lanes of a region. A lane's note is the track's
 * now, so the first cannot happen, and the copy keeps every lane where it
 * was, so the second sounds as it does live.) */
#define FUZZ_DRUM 2
#define FUZZ_FX 3
#include "test_song_combine_fuzz.c"
