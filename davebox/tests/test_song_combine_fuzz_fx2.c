/* tests/test_song_combine_fuzz_fx2.c — the Combine fuzz with arpeggios
 * (FUZZFX=2), seeds 1..400: written in by the recorder (seq8_record.c, the
 * real engine playing the span). The songs that still differ, every one at a
 * span's edge, are named below and must be exactly these. */
#define FUZZ_FX 2
#define FUZZ_FX_KNOWN 27,60,93,167,293,327,352
#include "test_song_combine_fuzz.c"
