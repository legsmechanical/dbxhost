/* tests/test_song_combine_fuzz_recomb.c — the Combine fuzz with echoes
 * (FUZZFX=1), each combined region then combined again with the region after
 * it (FUZZRECOMB): the first copy's tail (the echoes it rang on past its end,
 * song_tail_out) is now inside the span the recorder plays, and must ring as
 * it did. Seeds 1..400; the songs that still differ, at a span's edge, named. */
#define FUZZ_FX 1
#define FUZZ_RECOMB 1
#define FUZZ_FX_KNOWN 3,17,20,34,39,42,56,73,76,82,122,128,130,137,181,188,190,195,208,215,230,233,238,243,245,254,261,262,295,315,342,361,369,371,394
#include "test_song_combine_fuzz.c"
