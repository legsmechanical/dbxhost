/* tests/test_song_combine_slicer_fuzz_uq_ratch.c — the Slicer Make unique
 * fuzz with ratchets on some steps and some clips at a coarser step (1/8 ..
 * 1 bar), so a copy on finer steps writes a ratchet as its hits — each hit's
 * step with the remix's flip and semitones when REMIX is written in.
 *
 * Only the seeds below (of 1..1200) run: the ones that reach that path. A
 * hit or a note early for the next step that sounded otherwise than its
 * written step keeps its own sound (clip_t.xs: 260 282 497 990 1038 differed
 * before it); 616 played a ratchet on a remixed note that rounds to the
 * ratcheted step after its own, until a copy that needs it is written finer
 * (ur_rmx_tps). All 1..1200 pass; these are the ones on that path. Combine is
 * not run so: it writes every ratchet as its hits. */
#define SLFZ_UQ 1
#define SLFZ_RATCH 1
#define SLFZ_SEEDS 41, 114, 260, 282, 389, 418, 497, 616, 637, 720, 822, 948, 990, 1000, 1038, 1102, 1104
#include "test_song_combine_slicer_fuzz.c"
