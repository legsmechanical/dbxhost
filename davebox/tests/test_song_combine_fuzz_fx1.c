/* tests/test_song_combine_fuzz_fx1.c — the Combine fuzz with echoes
 * (FUZZFX=1), seeds 1..400: written in by the recorder (seq8_record.c, the
 * real engine playing the span). The songs that still differ, every one at a
 * span's edge, are named below and must be exactly these. */
#define FUZZ_FX 1
#define FUZZ_FX_KNOWN 3,34,39,56,73,82,128,190,195,208,230,243,254,262,342,361,371,394
#include "test_song_combine_fuzz.c"
