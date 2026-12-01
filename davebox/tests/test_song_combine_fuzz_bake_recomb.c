/* tests/test_song_combine_fuzz_bake_recomb.c — test_song_combine_fuzz_bake_drum
 * with each combined region combined again with its neighbour
 * (FUZZRECOMB=1): a baked drum copy's echoes, walked a second time, stay
 * echoes (an echo waiting for its hit's end still waits) and never become
 * hits on the lane. None known open. */
#define FUZZ_DRUM 2
#define FUZZ_FX 1
#define FUZZ_BAKE 1
#define FUZZ_RECOMB 1
#include "test_song_combine_fuzz.c"
