/* tests/test_song_combine_slicer_fuzz_uq_hard.c — the Slicer Make unique
 * fuzz with the chops laid at their own places, ratchets and coarser clip
 * steps (SLFZ_HARD_ON, as test_song_combine_slicer_fuzz_hard.c): every linked
 * region made unique plays frame for frame as it did. A remixed note answers
 * to its source step's ratchet and Random; where two that round to one
 * written step differ, the copy is written finer (ur_rmx_tps — seed 19 played
 * a ratchet on the wrong note before it). */
#define SLFZ_UQ 1
#define SLFZ_HARD_ON 1
#include "test_song_combine_slicer_fuzz.c"
