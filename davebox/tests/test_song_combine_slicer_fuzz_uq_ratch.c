/* tests/test_song_combine_slicer_fuzz_uq_ratch.c — the Slicer Make unique
 * fuzz with ratchets on some steps and some clips at a coarser step (1/8 ..
 * 1 bar), so a copy on finer steps writes a ratchet as its hits — each hit's
 * step with the remix's flip and semitones when REMIX is written in.
 *
 * Only the seeds below (of 1..1200) run: the ones that reach that path and
 * sound the same. Six others in that range (260 282 497 616 990 1038) differ
 * by a frame or a semitone, a Slicer step being ONE sound: a ratchet hit or a
 * note early for the next step reads that step's (see SLFZ_HARD in
 * test_song_combine_slicer_fuzz.c) — what the copy should hold there is not
 * decided. Combine is not run so: it writes every ratchet as its hits. */
#define SLFZ_UQ 1
#define SLFZ_RATCH 1
#define SLFZ_SEEDS 41, 114, 389, 418, 637, 720, 822, 948, 1000, 1102, 1104
#include "test_song_combine_slicer_fuzz.c"
