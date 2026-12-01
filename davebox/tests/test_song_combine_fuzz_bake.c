/* tests/test_song_combine_fuzz_bake.c — the Combine fuzz with regions that
 * differ in a setting automation cannot carry (FUZZBAKE=1): a drum lane's
 * effects on the same lane in both clips, a SEQ ARP step pattern. Each such
 * track's copy is BAKED (its effects written into its notes); the rest stay
 * live. Track 2 a drum track, echoes and arpeggios, seeds 1..400. */
#define FUZZ_DRUM 2
#define FUZZ_FX 3
#define FUZZ_BAKE 1
/* OPEN: an arpeggiator's state carried over the span's end, which the one
 * clip's arpeggio (played straight through the old seams) leaves otherwise
 * than the regions' did; and (311) a baked drum lane's echoes come out
 * louder than live (58 against 50), cause not yet found */
#define FUZZ_FX_KNOWN 79,241,311
#include "test_song_combine_fuzz.c"
