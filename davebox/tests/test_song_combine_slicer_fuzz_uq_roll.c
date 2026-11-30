/* tests/test_song_combine_slicer_fuzz_uq_roll.c — the Slicer Make unique
 * fuzz with ROLLing remixes (SLFZ_ROLL): each copy's ROLL repeats at their own
 * levels (clip_t.xs). Seeds 1..300. */
#define SLFZ_UQ 1
#define SLFZ_ROLL_ON 1
#include "test_song_combine_slicer_fuzz.c"
