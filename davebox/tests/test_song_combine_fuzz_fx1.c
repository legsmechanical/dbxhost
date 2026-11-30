/* tests/test_song_combine_fuzz_fx1.c — the Combine fuzz with echoes
 * (FUZZFX=1), seeds 1..400: written in by the recorder (seq8_record.c, the
 * real engine playing the span). The songs that still differ, every one at a
 * span's edge, are named below and must be exactly these. */
#define FUZZ_FX 1
#define FUZZ_FX_KNOWN 3,11,34,73,74,75,94,117,122,130,140,170,179,190,195,231,239,254,266,299,302,336,371
#include "test_song_combine_fuzz.c"
