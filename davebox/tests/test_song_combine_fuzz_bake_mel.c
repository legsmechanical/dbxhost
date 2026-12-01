/* tests/test_song_combine_fuzz_bake_mel.c — the Combine fuzz, two melodic
 * tracks, echoes and arpeggios, SEQ ARP step patterns of their own
 * (FUZZBAKE=1: a track whose regions' patterns differ is BAKED by the
 * recorder), seeds 1..400. */
#define FUZZ_FX 3
#define FUZZ_BAKE 1
/* OPEN: an arpeggiator's state carried over the span's end (what it holds,
 * an echo it takes there), which the one clip's arpeggio leaves otherwise
 * than the regions' did */
#define FUZZ_FX_KNOWN 168,169,195,279,357,358
#include "test_song_combine_fuzz.c"
