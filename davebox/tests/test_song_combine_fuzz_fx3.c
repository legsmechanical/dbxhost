/* tests/test_song_combine_fuzz_fx3.c — the Combine fuzz with echoes and arpeggios
 * (FUZZFX=3), seeds 1..400: written in by the recorder (seq8_record.c, the
 * real engine playing the span). The songs that still differ, every one at a
 * span's edge, are named below and must be exactly these. */
#define FUZZ_FX 3
#define FUZZ_FX_KNOWN 9,10,11,14,35,37,42,47,59,62,72,79,85,102,106,110,112,118,124,128,136,137,142,153,155,158,171,173,186,187,190,191,192,196,198,206,207,208,210,212,214,216,218,219,224,225,226,231,244,251,255,256,269,270,272,273,276,281,282,283,287,293,300,302,306,310,312,313,317,331,333,347,349,357,361,362,369,370,376,379,387,395,396
#include "test_song_combine_fuzz.c"
