/* tests/test_song_combine_fuzz_recomb.c — the Combine fuzz with echoes
 * (FUZZFX=1), each combined region then combined again with the region after
 * it (FUZZRECOMB): what the first copy rang on past its end is now inside the
 * span, and what follows still sounds as it did. Seeds 1..400. */
#define FUZZ_FX 1
#define FUZZ_RECOMB 1
#include "test_song_combine_fuzz.c"
