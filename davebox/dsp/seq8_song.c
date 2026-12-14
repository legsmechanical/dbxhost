/* seq8_song.c — Song mode v2: a timeline of regions per track (seq8_song.h has
 * the model), their verbs, playback, readback and their part of the state file.
 * Part of the seq8.c single translation unit; never compiled on its own.
 *
 * Everything here runs on the SPI thread except song_parse (the load path) and
 * song_serialize (a save). No allocation, no file I/O, no logging.
 *
 * This file is the index: its parts, one job each, are the seq8_song_<job>.c
 * files #included at its end, in the order their definitions need (the
 * forward declarations below cover each use that comes before its part). */

static void song_pa_rest(seq8_instance_t *inst, song_pa_lane_t *l);
static int  song_pa_has_data(const song_t *s);
static void song_pa_play(seq8_instance_t *inst, uint32_t pos);
static void song_pa_rest_check(seq8_instance_t *inst);
static void song_pa_serialize(const seq8_instance_t *inst, FILE *fp);
static void song_pa_shift(seq8_instance_t *inst, uint32_t at, int64_t by);
static void song_recur(seq8_instance_t *inst);
static int  song_ud_room(int err);
static void song_release_tracks(seq8_instance_t *inst);
static void song_ed_focus(seq8_instance_t *inst);
static void song_ed_follow(seq8_instance_t *inst);   /* seq8_song_play.c */
static int  song_sr_id(const song_t *s, uint8_t id);   /* seq8_song_unique.c */
static int  song_split_at(seq8_instance_t *inst, int t, int i, uint32_t cut);
static void song_rg_remove(seq8_instance_t *inst, int t, int i, int release);
static int  song_unroll_run(seq8_instance_t *inst, const song_job_t *j);   /* seq8_unroll.c */
static int  song_flatten_run(seq8_instance_t *inst, const song_job_t *j);  /* seq8_flatten.c */
static int  song_shared_row(const seq8_instance_t *inst, uint8_t mask, int locked_only, uint64_t also);
static void song_uq_got(song_t *s, int t, int role, uint32_t off);
static void au_warp_carry(seq8_instance_t *inst, int t, int oldc, int c, int32_t old_now, int32_t new_now, uint32_t Ln);
static int song_au_origin(seq8_instance_t *inst, int t, int src, int c, uint32_t off, uint32_t len, uint32_t foff);
static void song_uq_swap(seq8_instance_t *inst);
static int  song_uq_count(const song_t *s);
static int  song_uq_rows(const song_t *s);
static int  song_uq_full(const song_t *s, int regions, int rows);
static void song_parts_sync(seq8_instance_t *inst);
static void song_row_release(seq8_instance_t *inst, int t, int h);
static void song_ud_commit(seq8_instance_t *inst);
static int  song_ud_idle(const seq8_instance_t *inst);
static void song_ud_check(seq8_instance_t *inst);
static void song_fit_empty(seq8_instance_t *inst, int t, int c, uint32_t len);
static int  song_fit_wants(const seq8_instance_t *inst, int t, int c, int session);
static int  song_fit_ready(const seq8_instance_t *inst, int t, int c);
static int  song_rg_of(const song_t *s, int t, uint8_t id);
static void song_sq_got(song_t *s, uint32_t off);
static int  song_sq_swap(seq8_instance_t *inst);
static void song_sq_unhold(seq8_instance_t *inst);
static void song_sq_done(song_t *s, int err);
static void song_sq_finish(seq8_instance_t *inst, uint32_t e);
static void song_sq_start(seq8_instance_t *inst);
static void song_sq_arm(seq8_instance_t *inst, uint32_t pos);
static void song_sq_due(seq8_instance_t *inst);
static int  song_sq_apply(seq8_instance_t *inst);
static int  song_parse_num(const char **pp);   /* seq8_song_io.c */
static int  song_parse_next(const char **pp, char sep);   /* seq8_song_io.c */
static int  song_rg_on_clip(const song_t *s, int t, int c);   /* seq8_song_edit.c */
static int  song_clear_range_track(seq8_instance_t *inst, int t, uint32_t a, uint32_t b);   /* seq8_song_edit.c */
static int  song_shift(seq8_instance_t *inst, int t, uint32_t at, int64_t by);   /* seq8_song_edit.c */
static int  song_paste_err(const seq8_instance_t *inst, int k, uint32_t at, int mode, int cut);   /* seq8_song_edit.c */
static int  song_paste_capture(const song_t *s, uint8_t id, uint32_t a, uint32_t L, song_sr_t *w, song_pl_t *e);   /* seq8_song_edit.c */
static void song_paste_place(seq8_instance_t *inst, const song_sr_t *w, const song_pl_t *e, uint32_t at, int mode,
                             int cut, const uint8_t *rows);   /* seq8_song_edit.c */
/* Is the transport running (the song, or the clips)? */
static int song_playing(const seq8_instance_t *inst) {
    return inst->playing || inst->song.run == SONG_RUNNING;
}

#include "seq8_song_store.c"
#include "seq8_song_jobs.c"
#include "seq8_song_undo.c"
#include "seq8_song_mutes.c"
#include "seq8_song_play.c"
#include "seq8_song_take.c"
#include "seq8_song_lanes.c"
#include "seq8_song_unique.c"
#include "seq8_song_edges.c"
#include "seq8_song_combine.c"
#include "seq8_song_edit.c"
#include "seq8_song_sq.c"
#include "seq8_song_io.c"
#include "seq8_song_verbs.c"
#include "seq8_song_remote.c"
