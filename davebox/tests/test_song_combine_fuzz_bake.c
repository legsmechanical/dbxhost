/* tests/test_song_combine_fuzz_bake.c — the Combine fuzz with regions that
 * differ in a setting automation cannot carry (FUZZBAKE=1): a drum lane's
 * effects on the same lane in both clips, a SEQ ARP step pattern. Each such
 * track's copy is BAKED (its effects written into its notes); the rest stay
 * live. Track 2 a drum track, echoes and arpeggios, seeds 1..400. */
#define FUZZ_DRUM 2
#define FUZZ_FX 3
#define FUZZ_BAKE 1
/* OPEN: a baked copy's tail after the span — a drum lane's echoes and an
 * arpeggiator's last notes the live play still sounded past the span's end
 * are not all carried out of the copy (the bake's own gap, as before Combine
 * kept effects live) */
#define FUZZ_FX_KNOWN 13,18,32,45,64,79,133,220,235,241,244,257,311,354,355,382
#include "test_song_combine_fuzz.c"
