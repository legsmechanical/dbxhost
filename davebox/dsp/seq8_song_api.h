/* seq8_song_api.h — THE SEAM: everything the engine asks of the song, or
 * tells it. Part of the seq8.c single translation unit (included right after
 * seq8_instance_t); never compiled on its own.
 *
 * The engine (every file but seq8_song*, seq8_unroll.c, seq8_flatten.c and
 * seq8_record.c) calls the song ONLY through what is declared here, and reads
 * no song_t field: a question it needs answered is a function here.
 * tests/test_song_seam.sh fails on a call to anything else, and on a song
 * field read outside the song's files. The song's own functions that are not
 * here are its internals, free to change without the engine knowing.
 *
 * (The engine's own song_carry_* / song_drum_lane_ends, in seq8.c, are the
 * engine's: what a track does at a section edge, asked per note.) */
#ifndef SEQ8_SONG_API_H
#define SEQ8_SONG_API_H

/* ---- the row masks (seq8_song.h): which hidden rows the song uses ---- */
static inline uint64_t song_hid_mask(const song_t *s);          /* any track's regions, a composite's parts, an undo step's */
static inline uint64_t song_save_mask(const song_t *s);         /* ...those a save writes */
static inline uint64_t song_track_rows(const song_t *s, int t); /* track t's */

/* ---- small questions, answered from the song's fields ---- */

/* Is the song playing? (Its only states: SONG_OFF, SONG_RUNNING.) */
static inline int song_running(const seq8_instance_t *inst) {
    return inst->song.run == SONG_RUNNING;
}

/* Does the song take this step's start (song_tick)? While it runs, and while
 * a recording from Session waits for the bar the clips reach to start it. */
static inline int song_ticks(const seq8_instance_t *inst) {
    return inst->song.run == SONG_RUNNING || inst->song.sq.st == SONG_SQ_WAIT;
}

/* Does the hidden-row pool have work: a region, or a job waiting? */
static inline int song_rows_wanted(const seq8_instance_t *inst) {
    return song_has_regions(&inst->song)
        || __atomic_load_n(&inst->song.job_head, __ATOMIC_RELAXED) != __atomic_load_n(&inst->song.job_tail, __ATOMIC_RELAXED);
}

/* The rows a job holds (a placement being built, a source kept for a copy). */
static inline uint64_t song_rows_held(const seq8_instance_t *inst) {
    uint64_t m = 0;
    for (int t = 0; t < SONG_TRACKS; t++) m |= __atomic_load_n(&inst->song.hold[t], __ATOMIC_RELAXED);
    return m;
}

/* Bytes of the budget promised to copies a song edit is building
 * (song_t.promised): the feeder (any thread) grows nothing of its own into
 * them meanwhile. */
static inline size_t song_promised(const seq8_instance_t *inst) {
    return __atomic_load_n(&inst->song.promised, __ATOMIC_RELAXED);
}

/* Is this audio result the file a song bake is waiting for (song_bake_land)? */
static inline int song_bake_awaits(const seq8_instance_t *inst, const au_res_t *r) {
    return inst->song.bk_on && r->track == inst->song.bk_t && r->clip == inst->song.bk_c && r->gen == inst->song.bk_gen;
}

/* The automation targets the song's own lanes write, one bit per target. */
static inline uint64_t song_lane_targets(const seq8_instance_t *inst) {
    uint64_t m = 0;
    for (int i = 0; i < SONG_PA_LANES; i++)
        if (inst->song.pa[i].used) {
            const unsigned tg = (unsigned)inst->song.pa[i].target;
            if (tg < PA_MAX_TARGETS) m |= 1ull << tg;
        }
    return m;
}

static void song_undo_lost(seq8_instance_t *inst);
static inline int song_holds_undo(const song_t *s);            /* the Undo button is the song's step's */
/* A clip undo step opens (every undo_begin_*): a Session cut's moved links
 * (song_lmv_cut) are not this step's, so its Undo does not move them back
 * (song_lmv_turn); and the Undo button is the clip step's now, the last
 * undoable edit's (song_undo_lost). */
static inline void song_undo_opened(seq8_instance_t *inst) {
    inst->undo_opens++;              /* (a bake job's REMIX step: still the current one?) */
    inst->song.lmv_on = 0;
    inst->song.lmv_mask = 0;
    song_undo_lost(inst);
}

/* ---- the transport and the clock (render: the audio thread) ---- */
static void song_tick(seq8_instance_t *inst);                    /* a step's start, before any track plays it */
static void song_sq_step(seq8_instance_t *inst);                 /* ...and after the tracks played its first tick */
static int  song_count_in_done(seq8_instance_t *inst);
static int  song_count_in_ok(seq8_instance_t *inst, int t);
static void song_off(seq8_instance_t *inst);
static void song_transport_stopped(seq8_instance_t *inst, int panic);
static void song_track_launched(seq8_instance_t *inst, int t, int clip, uint32_t how);   /* every launch's end (track_launch_at) */
static void song_job_step(seq8_instance_t *inst);                /* a bounded share of the jobs, each block */

/* ---- what a track plays, asked per note / per step ---- */
static int  song_track_baked(const seq8_instance_t *inst, int t);
static int  song_edge(const seq8_instance_t *inst, int t);
static double song_au_rest(seq8_instance_t *inst, int t);
static int  song_pa_holds(const seq8_instance_t *inst, int target);

/* ---- a hand, a record, a mute: the engine tells the song ---- */
static void song_take_tracks(seq8_instance_t *inst, uint8_t mask);
static void song_ms_note(seq8_instance_t *inst, int t, int kind, int val);
static int  song_rec_arm(seq8_instance_t *inst, int t);
static int  song_capture_ok(seq8_instance_t *inst, int t, int c);
static void song_take_launch(seq8_instance_t *inst, const char *val, int offline_ok);
static void song_take_end(seq8_instance_t *inst);
static void song_take_over(seq8_instance_t *inst);               /* its last step's end: its track stops there, the tail still recorded */
static inline int song_takes(const seq8_instance_t *inst) { return inst->song.tk != 0; }   /* the resample is the song's */
static int  song_copy_at(const seq8_instance_t *inst, int t, int c, uint32_t *a, uint32_t *b);   /* a hidden row's region: its song steps */
static int  song_bake_land(seq8_instance_t *inst, const au_res_t *r);
/* An input take (seq8_audio_rec.c) into track t's clip c: whose it is. */
enum { SONG_AR_NONE = 0,      /* a Session clip, as ever */
       SONG_AR_OWN,           /* a unique region's own copy: one pass of the region */
       SONG_AR_LINK };        /* the Session clip of a linked region the clip editor is on: inside it */
static int  song_ar_ask(const seq8_instance_t *inst, int t, int c, uint8_t *id, uint32_t *x0, uint32_t *len, int *err);
static uint32_t song_ar_from(const seq8_instance_t *inst, int t, int id);
static int  song_ar_pos(const seq8_instance_t *inst, int t, int id, uint32_t *x);
static void song_ar_land(seq8_instance_t *inst, int t, int id, uint32_t ticks, const char *path);
static uint32_t song_copy_span(const seq8_instance_t *inst, int t, int c, uint32_t *from, uint32_t *at);   /* a hidden row's region */

/* ---- a clip edit the song follows ---- */
static void song_lmv_cut(seq8_instance_t *inst, int t, int from, int to);
static void song_lmv_turn(seq8_instance_t *inst, int redo);
static void song_track_converting(seq8_instance_t *inst, int t);
static void song_parts_sync(seq8_instance_t *inst);

/* ---- the project: state and params ---- */
static void song_reset(seq8_instance_t *inst);
static int  song_has_data(const seq8_instance_t *inst);
static void song_serialize(const seq8_instance_t *inst, FILE *fp);
static void song_parse(seq8_instance_t *inst, const char *buf);
static void song_pa_parse(seq8_instance_t *inst, const char *buf);
static int  song_set_param(seq8_instance_t *inst, const char *key, const char *val);
static int  song_get_param(const seq8_instance_t *inst, const char *key, char *out, int out_len);

/* ---- the browser editor: what it is shown of the song ---- */
static uint32_t song_remote_sig(const seq8_instance_t *inst, uint32_t h);   /* what changes without an edit, hashed on */
static int  song_remote_snapshot(seq8_instance_t *inst, char *out, int n, int out_len);   /* its rui_song* fields appended at n */

#endif
