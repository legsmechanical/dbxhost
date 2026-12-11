/* seq8_song_jobs.c — the song's job queue: the copies an edit queues and
 * their run, what each costs against the song's memory and the queue's room,
 * the refusals an edit checks for before it changes anything, and the answer
 * an edit hands back to the verb layer (SONG_ANS_*).
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

/* Can every track in [t0, t1) take the split an edit of [a, b) would make? A
 * clear (b > a) splits the one region spanning the whole range; an insert
 * (b == a) splits the one region across `a`. Each needs a row in RAM and room
 * in the store. Checked BEFORE anything changes, so an edit is all or nothing. */
/* The memory a copy of clip slot c of track t takes from the song's budget:
 * its block if it has grown, and the blocks of its lanes past 512 points. */
static size_t song_slot_cost(const seq8_instance_t *inst, int t, int c) {
    size_t n = 0;
    const clip_t *cl = &inst->tracks[t].clips[c];
    if (cl->ext) n += ((const cb_hdr_t *)cl->ext)->bytes;
    {   /* a drum clip's grown lanes: each copied into a lane grown as far */
        const drum_clip_t *dc = inst->tracks[t].drum_clips[c];
        if (dc && inst->tracks[t].pad_mode == PAD_MODE_DRUM)
            for (int l = 0; l < DRUM_LANES; l++)
                if (((dc->real_mask >> l) & 1u) && dc->lane_p[l]->clip.ext)
                    n += ((const cb_hdr_t *)dc->lane_p[l]->clip.ext)->bytes;
    }
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && e->pblk && e->count > PA_ENTRY_POINTS)
            n += ((const cb_hdr_t *)e->pblk)->bytes;
    }
    return n;
}
static int song_affords(const seq8_instance_t *inst, size_t bytes) {
    return !bytes || __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + inst->song.promised + bytes <= g_cb_budget;
}
/* A job's copy is made (or will never be): what it was promised is no longer
 * owed. Its block, if it took one, is in g_cb_bytes from here on. */
static void song_job_paid(song_t *s, song_job_t *j) {
    s->promised -= j->cost < s->promised ? j->cost : s->promised;
    j->cost = 0;
}

/* Can the splits [a, b) makes on tracks t0..t1 be paid for? A long region's
 * right half takes as much memory as the left: refused whole, before
 * anything changes, rather than split with an empty half. */
/* (mask: a bit per track, so a song-wide edit costs its tracks together) */
static uint8_t song_tmask(int t0, int t1) {
    uint8_t m = 0;
    for (int t = t0; t < t1; t++) m |= (uint8_t)(1u << t);
    return m;
}
static size_t song_split_cost_m(const seq8_instance_t *inst, uint8_t mask, uint32_t a, uint32_t b) {
    const song_t *s = &inst->song;
    size_t need = 0;
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int i = 0; ((mask >> t) & 1u) && i < s->rg_n[t]; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const uint32_t S = song_st(s, t, i), E = song_rg_end(s, t, i);
            const int spans = b > a ? (S < a && E > b) : (S < a && E > a);
            if (spans && !SONG_RG_LINKED(r)) need += song_slot_cost(inst, t, CLIP_HID0 + r->row);
        }
    return need;
}

/* Why the splits [a, b) needs on tracks t0..t1 cannot be made: SONG_JOB_OK,
 * ROWS (no row in RAM / no room in a store), QUEUE, or FULL (the song's memory). */
/* Queue slots free. */
static int song_queue_room(const song_t *s) {
    return SONG_JOBS - (int)(uint8_t)(s->job_head - s->job_tail);
}
static int song_split_err_m(const seq8_instance_t *inst, uint8_t mask, uint32_t a, uint32_t b) {
    const song_t *s = &inst->song;
    int splits = 0;
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int i = 0; ((mask >> t) & 1u) && i < s->rg_n[t]; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const uint32_t S = song_st(s, t, i), E = song_rg_end(s, t, i);
            const int spans = b > a ? (S < a && E > b)
                                    : (S < a && E > a);
            if (!spans) continue;
            if (s->rg_n[t] >= SONG_ROWS) return SONG_JOB_ROWS;
            if (SONG_RG_LINKED(r)) continue;     /* a link's right half is another link: no row, no copy */
            if (song_free_row(inst, t, 0) < 0) return SONG_JOB_ROWS;
            splits++;
        }
    /* each split's copy is a job, and the song's memory pays for it */
    if (splits && splits > song_queue_room(s)) return SONG_JOB_QUEUE;
    if (!song_affords(inst, song_split_cost_m(inst, mask, a, b))) return SONG_JOB_FULL;
    return SONG_JOB_OK;
}
static int song_split_err(const seq8_instance_t *inst, int t0, int t1, uint32_t a, uint32_t b) {
    return song_split_err_m(inst, song_tmask(t0, t1), a, b);
}
static int song_split_room(const seq8_instance_t *inst, int t0, int t1, uint32_t a, uint32_t b) {
    return song_split_err(inst, t0, t1, a, b) == SONG_JOB_OK;
}
/* ...the same for song_shift's split. */
static int song_shift_err(const seq8_instance_t *inst, int t, uint32_t at, int64_t by) {
    const int t0 = t < 0 ? 0 : t, t1 = t < 0 ? SONG_TRACKS : t + 1;
    const uint32_t n = by < 0 ? (uint32_t)(-by) : 0;
    const int e = song_split_err(inst, t0, t1, at, by < 0 ? at + n : at);
    if (e || t >= 0) return e;
    /* song-wide: a region across the edit becomes two (song_sr_shift); a
     * unique one's second half is one more unique region */
    for (int k = 0; k < inst->song.sr_n; k++) {
        const uint32_t a = inst->song.sr[k].start, x = a + inst->song.sr[k].len;
        if (!(by > 0 ? (a < at && x > at) : (a < at && x > at + n))) continue;
        if (inst->song.sr_n >= SONG_SR_MAX) return SONG_JOB_REGIONS;
        if ((inst->song.sr[k].flags & SONG_SR_UNIQUE) && song_uq_full(&inst->song, 1, 1)) return SONG_JOB_UFULL;
    }
    return SONG_JOB_OK;
}

static void song_refuse(song_t *s, int err) {
    s->job_err = (uint8_t)err;
    s->job_seq++;
}
/* What an edit hands back to the verb layer (song_set_param, the one place
 * that answers one): a SONG_JOB_* code — SONG_JOB_OK done, any other refused —
 * answered at once, or SONG_ANS_NONE: no answer now (a job was queued, and
 * answers when it ends: song_job_end, song_uq_swap), or none at all (a key
 * that is not an edit). Either may carry SONG_ANS_CHANGED: the song changed
 * (song_changed, run before the answer). SONG_ANS_PASS: a helper did not take
 * the edit, and its caller does it as ever (song_uq_edit, song_link_split).
 * The song screen sends its next edit only after this one's answer, so each
 * answer (and each refusal) is its own. */
enum { SONG_ANS_PASS = -1, SONG_ANS_NONE = 0xFF, SONG_ANS_CHANGED = 0x100 };
#define SONG_ANS_CODE(r) ((r) & 0xFF)

/* ---- region copies (the job queue) ------------------------------------ */

/* Rows of track t let go of while it converted (song_row_release): released
 * once a job has ended after it. */
static void song_rel_after(seq8_instance_t *inst, int t) {
    song_t *s = &inst->song;
    for (int h = 0; h < SONG_ROWS; h++) {
        if (!((s->rel_after[t] >> h) & 1u)) continue;
        s->rel_after[t] &= ~(1ull << h);
        s->hold[t] &= ~(1ull << h);
        song_row_release(inst, t, h);
    }
}

/* The unique edit's rows, every one locked by the feeder: its swap writes
 * into them (a Merge's Audio composite, which no copy job waited for). */
static int song_uq_rows_locked(const seq8_instance_t *inst) {
    const song_uq_t *q = &inst->song.uq;
    const uint64_t lk = __atomic_load_n(&inst->hid_locked, __ATOMIC_ACQUIRE);
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((q->want >> t) & 1u)) continue;
        if (q->row[t] != SONG_RG_NONE && !((lk >> q->row[t]) & 1u)) return 0;
    }
    return 1;
}

/* One job. 0 = not yet. */
static int song_job_run(seq8_instance_t *inst, song_job_t *j) {
    song_t *s = &inst->song;
    inst->note_epoch_t[j->t]++;      /* a job rewrites one of this track's hidden clips */
    if (j->kind == SONG_JOB_FLATTEN) return song_flatten_run(inst, j);
    if (j->kind == SONG_JOB_UQS) {
        if (!song_uq_rows_locked(inst)) return 0;   /* (the feeder locks them: next block) */
        song_uq_swap(inst);
        return 1;
    }
    if (j->kind == SONG_JOB_UQB) {
        if (s->uq.err && !s->ur.busy) return 1;  /* the edit failed already: nothing more to build */
        if (!j->asis) return song_unroll_run(inst, j);   /* written out as it plays */
        /* copied as it is (an Audio clip shares its sample), into the held row */
        if (!((__atomic_load_n(&inst->hid_locked, __ATOMIC_ACQUIRE) >> j->row) & 1u)) return 0;
        if (!j->row_set) { hid_row_ensure(inst, j->row); song_row_release(inst, j->t, j->row); j->row_set = 1; }
        if (!j->copied) {
            if (!j->blank) {                     /* (a blank one: the row, let go above, is a fresh clip) */
                const int r = song_copy_slot(inst, j->t, j->src, j->row);
                if (r == 0) return 0;
                if (r < 0) { if (!s->uq.err) s->uq.err = SONG_JOB_FULL; return 1; }
            }
            j->copied = 1;
        }
        if (j->fit) {                            /* an empty copy for the region clip editor: the region's length */
            if (song_fit_wants(inst, j->t, CLIP_HID0 + j->row, 0)) {
                if (!song_fit_ready(inst, j->t, CLIP_HID0 + j->row)) return 0;   /* (its lanes: next block) */
                song_fit_empty(inst, j->t, CLIP_HID0 + j->row, j->len);
            }
            j->fit = 0;
        }
        /* an Audio clip's copy is its span: from where it starts in its
         * source (its origin), as long as the region (song_au_origin) — its
         * entry then plays it from its top */
        const int au = inst->tracks[j->t].pad_mode == PAD_MODE_AUDIO;
        if (au) {
            const int r = song_au_origin(inst, j->t, j->src, CLIP_HID0 + j->row, j->off, j->len, j->foff);
            if (r == 0) return 0;
            if (r < 0) { if (!s->uq.err) s->uq.err = SONG_JOB_FULL; return 1; }
        }
        /* an Audio clip's copy loads its sample: built once it is in (the
         * track then goes on from it with nothing to wait for) */
        if (au && au_slot(inst, j->t, CLIP_HID0 + j->row)->name[0]
            && au_slot(inst, j->t, CLIP_HID0 + j->row)->state == 1) return 0;
        song_uq_got(s, j->t, j->role, au ? 0 : j->off);
        return 1;
    }
    return 1;
}

/* The job at the queue's head has ended (made, or never to be): its promise
 * paid, it leaves the queue, a row its track let go of meanwhile may go, and
 * it answers (unless quiet) and changes the song (unless it only built a copy). */
static void song_job_end(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_job_t *j = &s->job[s->job_tail % SONG_JOBS];
    const int t = j->t;
    const int quiet = j->quiet;
    const int build = j->kind == SONG_JOB_UQB || j->kind == SONG_JOB_FLATTEN;
    song_job_paid(s, j);
    s->job_tail++;
    if (s->rel_after[t]) song_rel_after(inst, t);   /* a copy cancelled or made: a kept row may go */
    if (!quiet) s->job_seq++;                       /* (a unique edit answers once, from its swap) */
    /* a unique edit's copy changes nothing the song shows (its row is
     * held, in no region): no new revision, so a screen keeps what it
     * showed ahead of the answer instead of reading the song back as it
     * was. Its swap is the change. */
    if (!build) song_changed(inst);
}

/* Once per audio block, on the SPI thread. */
static void song_job_step(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    SONG_GEN_VERIFY(s, "a block");
    song_pa_rest_check(inst);
    song_ud_commit(inst);                            /* (a unique edit's answer comes from its jobs) */
    song_sq_due(inst);                               /* (a recording from Session, ended: written in) */
    if (s->job_tail == s->job_head) return;
    /* a track converting (a slice a block, its clips half one type and half
     * the other until the flip): the song's jobs wait, so no copy is made of
     * a half-converted clip nor a row added it would miss */
    for (int t = 0; t < NUM_TRACKS; t++) if (inst->cv[t].run) return;
    if (song_job_run(inst, &s->job[s->job_tail % SONG_JOBS])) {
        song_job_end(inst);
        song_ud_commit(inst);                        /* (its answer, if it was the edit's last) */
        song_ud_check(inst);                         /* (a job that changed the regions: the step goes) */
    }
    SONG_GEN_VERIFY(s, "a job's block");
}

