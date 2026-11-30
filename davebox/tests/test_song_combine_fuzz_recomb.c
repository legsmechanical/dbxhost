/* tests/test_song_combine_fuzz_recomb.c — the Combine fuzz with echoes
 * (FUZZFX=1), each combined region then combined again with the region after
 * it (FUZZRECOMB): the first copy's tail (the echoes it rang on past its end,
 * song_tail_out) is now inside the span the recorder plays, and must ring as
 * it did. Seeds 1..400; the songs that still differ, at a span's edge, named. */
#define FUZZ_FX 1
#define FUZZ_RECOMB 1
#define FUZZ_FX_KNOWN 3,11,34,42,56,60,73,74,75,76,94,117,122,130,137,140,170,177,179,181,188,190,195,215,230,231,233,239,245,254,261,266,295,299,302,315,336,342,371,394
#include "test_song_combine_fuzz.c"
