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
 * than the regions' did. (311, a baked drum lane's echoes louder than live,
 * was a ratcheted step's notes struck in reverse on its third sub-hit, and
 * the bake keeping an echo the lane's retrigger drops: fixed.) */
#define FUZZ_FX_KNOWN 79,241
#include "test_song_combine_fuzz.c"
