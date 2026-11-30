/* tests/test_song_combine_fuzz_fx3.c — the Combine fuzz with echoes and arpeggios
 * (FUZZFX=3), seeds 1..400: written in by the recorder (seq8_record.c, the
 * real engine playing the span). The songs that still differ, every one at a
 * span's edge, are named below and must be exactly these. */
#define FUZZ_FX 3
#define FUZZ_FX_KNOWN 9,14,30,37,42,68,72,75,102,106,123,136,142,155,158,168,169,186,187,192,202,208,209,214,218,224,226,244,246,251,256,270,275,276,283,293,300,302,306,313,329,333,349,357,362,370,379,382,392,394,396
#include "test_song_combine_fuzz.c"
