/* seq8_song_undo.c — Undo and Redo of the song screen's edits: one step
 * each way, its region tables kept whole and the hidden rows it holds.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

/* ---- undo: one step of the song screen's edits ------------------------ */

/* The region table's hash, field by field (padding is never read): each
 * entry's span as it plays (its region's, read through a kept table's own
 * index; the song's own, any held apart inside an edit, from dt_m / dt). */
static uint32_t song_ud_hash(const song_rg_t (*rg)[SONG_ROWS], const uint8_t *rg_n,
                             const song_sr_t *sr, uint8_t sr_n,
                             const uint64_t *dt_m, const song_span_t (*dt)[SONG_ROWS]) {
    uint32_t h = 2166136261u;
    uint8_t idx[256];
    memset(idx, 0, sizeof idx);
    for (int k = (sr_n < SONG_SR_MAX ? sr_n : SONG_SR_MAX) - 1; k >= 0; k--) idx[sr[k].id] = (uint8_t)(k + 1);
#define UDH(v) do { uint32_t _v = (uint32_t)(v); for (int _b = 0; _b < 4; _b++) { h ^= (_v >> (8 * _b)) & 0xFFu; h *= 16777619u; } } while (0)
    for (int t = 0; t < SONG_TRACKS; t++) {
        UDH(rg_n[t]);
        for (int i = 0; i < rg_n[t] && i < SONG_ROWS; i++) {
            const song_rg_t *r = &rg[t][i];
            song_span_t p = { 0, 0 };
            if (dt_m && ((dt_m[t] >> i) & 1u)) p = dt[t][i];
            else if (idx[r->id]) { p.start = sr[idx[r->id] - 1].start; p.len = sr[idx[r->id] - 1].len; }
            UDH(p.start); UDH(p.len); UDH(r->off); UDH(r->row); UDH(r->lnk); UDH(r->id);
            UDH(r->e.cin); UDH(r->e.cout); UDH(r->e.cq); UDH(r->e.ca); UDH(r->e.cb); UDH(r->e.ce); UDH(r->e.c0);
            UDH(r->e.cat); UDH(r->e.bk);
        }
    }
    UDH(sr_n);
    for (int k = 0; k < sr_n && k < SONG_SR_MAX; k++)
        { UDH(sr[k].start); UDH(sr[k].len); UDH(sr[k].id); UDH(sr[k].flags); UDH(sr[k].color); }
#undef UDH
    return h;
}
static uint32_t song_ud_hash_song(const song_t *s) { return song_ud_hash(s->rg, s->rg_n, s->sr, s->sr_n, s->dt_m, s->dt); }
static uint32_t song_ud_hash_step(const song_ud_t *u) { return song_ud_hash(u->rg, u->rg_n, u->sr, u->sr_n, NULL, NULL); }

/* The undo hash is only ever compared, and the tables change only through
 * the store, which moves song_t.gen (the top of this file). So the hash is
 * computed again only when gen has moved:
 *   song_ud_hash_now  the song's hash now, kept with the gen it was taken at;
 *   song_ud_same      does the song still hash to step u's check? With gen
 *                     where it stood when u last matched, the tables are
 *                     what they were then: yes, unhashed. With gen moved, the
 *                     hash decides exactly as it always did — a table written
 *                     back with the same values, or changed and changed back,
 *                     still matches (a bare counter would drop the step).
 * Under the tests every answer given unhashed is checked against the hash. */
#ifdef SEQ8_TESTING
static void song_ud_verify(song_t *s, uint32_t want, const char *what) {
    SONG_GEN_VERIFY(s, what);
    if (song_ud_hash_song(s) != want) {
        fprintf(stderr, "SONG_GEN: %s with gen unmoved (%u), but the table no longer hashes to it\n", what, (unsigned)s->gen);
        abort();
    }
}
#define SONG_UD_VERIFY(s, want, what) song_ud_verify((s), (want), (what))
#else
#define SONG_UD_VERIFY(s, want, what) ((void)0)
#endif
static uint32_t song_ud_hash_now(song_t *s) {
    if (s->hok && s->hgen == s->gen) {
        SONG_UD_VERIFY(s, s->hval, "the hash kept");
        return s->hval;
    }
    s->hval = song_ud_hash_song(s);
    s->hgen = s->gen;
    s->hok = 1;
    return s->hval;
}
static int song_ud_same(song_t *s, song_ud_t *u) {
    if (u->gen == s->gen) {
        SONG_UD_VERIFY(s, u->check, "a step's check");
        return 1;
    }
    if (song_ud_hash_now(s) != u->check) return 0;
    u->gen = s->gen;                                /* (it matches here: unhashed while gen stands) */
    return 1;
}
/* Step u's check: the song as it is now. */
static void song_ud_mark(song_t *s, song_ud_t *u) {
    u->check = song_ud_hash_now(s);
    u->gen = s->gen;
}

static void song_ud_take(song_ud_t *u, const song_t *s) {
    memcpy(u->rg, s->rg, sizeof u->rg); memcpy(u->rg_n, s->rg_n, sizeof u->rg_n);
    memcpy(u->sr, s->sr, sizeof u->sr); u->sr_n = s->sr_n;
}

/* The rows a kept table names on track t: its copies' rows and, a composite,
 * its parts (read from the row, which a kept table keeps). */
static uint64_t song_ud_rows(const seq8_instance_t *inst, const song_ud_t *u, int t) {
    uint64_t m = 0;
    for (int i = 0; i < u->rg_n[t] && i < SONG_ROWS; i++) {
        const song_rg_t *r = &u->rg[t][i];
        if (SONG_RG_LINKED(r)) continue;
        m |= 1ull << (r->row & (SONG_ROWS - 1));
        const au_clip_t *a = song_comp(inst, t, r);
        for (int k = 0; a && k < a->npart; k++) m |= 1ull << (a->prow[k] & (SONG_ROWS - 1));
    }
    return m;
}
/* ukeep again from the kept tables; a row no longer kept, and in no other
 * use, is freed. */
static void song_ud_keep(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    for (int t = 0; t < SONG_TRACKS; t++) {
        uint64_t m = 0;
        if (s->ud[SONG_UD_UNDO].ok) m |= song_ud_rows(inst, &s->ud[SONG_UD_UNDO], t);
        if (s->ud[SONG_UD_REDO].ok) m |= song_ud_rows(inst, &s->ud[SONG_UD_REDO], t);
        if (s->ud_pend)             m |= song_ud_rows(inst, &s->ud[SONG_UD_STAGE], t);
        const uint64_t gone = s->ukeep[t] & ~m;
        __atomic_store_n(&s->ukeep[t], m, __ATOMIC_RELAXED);
        for (int h = 0; gone && h < SONG_ROWS; h++)
            if (((gone >> h) & 1u) && !((song_track_busy(s, t) >> h) & 1u)
                && hid_row_inited(inst, CLIP_HID0 + h))
                song_row_release(inst, t, h);
    }
}
/* No undo or redo step any more (a change no step can be put back over). */
static void song_ud_drop(seq8_instance_t *inst) {
    inst->song.ud[SONG_UD_UNDO].ok = 0;
    inst->song.ud[SONG_UD_REDO].ok = 0;
    song_ud_keep(inst);
}
/* A clip undo step opened (song_undo_opened): the Undo button is a clip's
 * now. The digest says so (ud_owner), so a UI that reads the song's step
 * late does not take the button back for it; the song's step goes with its
 * rows, as when the UI gives the button to something else (song_undo_drop),
 * and one an edit is still making is not taken when it answers. */
static void song_undo_lost(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    s->ud_owner = SONG_UD_OWNER_CLIP;
    if (!(s->ud[SONG_UD_UNDO].ok || s->ud[SONG_UD_REDO].ok || s->ud_pend)) return;
    s->ud_pend = 0;
    song_ud_drop(inst);
}
/* An undo step's life: song_ud_begin before the edit (song_set_param, the
 * only place that begins one); song_ud_commit once it has answered — at once
 * for an edit answered at once, or when its job ends (song_job_end's caller,
 * song_job_step) for one that queued a job — and the step is taken if the
 * regions changed; song_ud_extend for a link into the region a gesture is
 * still making, which joins the step already taken. */

/* Before an edit: the table as it is, kept until the edit answers. Only with
 * the engine idle: a copy still under way would leave a row half-built in it.
 * Otherwise (0) the edit is not undoable, and no older step survives it. */
static int song_ud_begin(seq8_instance_t *inst, int build) {
    song_t *s = &inst->song;
    if (!song_ud_idle(inst)) { song_ud_drop(inst); return 0; }
    song_ud_take(&s->ud[SONG_UD_STAGE], s);
    song_ud_mark(s, &s->ud[SONG_UD_STAGE]);
    s->ud_pend = 1;
    s->ud_jseq = s->job_seq;
    song_ud_keep(inst);
    s->ud[SONG_UD_STAGE].build = (uint8_t)build;
    return 1;
}
/* A link into the region its gesture is still making (song_ud_grows): part of
 * the step that region's first link took, which now ends here. */
static void song_ud_extend(seq8_instance_t *inst) {
    song_ud_mark(&inst->song, &inst->song.ud[SONG_UD_UNDO]);
    song_ud_keep(inst);
}
/* The begun edit answered (job_seq moved, no unique edit still building):
 * if it changed the regions, the table before it is the undo step. */
static void song_ud_commit(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (!s->ud_pend || s->job_seq == s->ud_jseq || s->uq.op) return;
    s->ud_pend = 0;
    if (!song_ud_same(s, &s->ud[SONG_UD_STAGE])) {
        s->ud[SONG_UD_UNDO] = s->ud[SONG_UD_STAGE];
        song_ud_mark(s, &s->ud[SONG_UD_UNDO]);
        s->ud[SONG_UD_UNDO].ok = 1;
        s->ud[SONG_UD_REDO].ok = 0;
        s->ud_seq++;
        s->ud_owner = SONG_UD_OWNER_SONG;
    }
    song_ud_keep(inst);
    /* the rows it keeps must not take the song past SONG_UQ_MAX: the two
     * row indices kept free are what lets a Combine always run. Near SONG
     * FULL an edit is not undoable */
    if (s->ud[SONG_UD_UNDO].ok && song_uq_rows(s) > SONG_UQ_MAX) song_ud_drop(inst);
}
/* A step the song no longer hashes to (something else changed the regions:
 * Clear Song, a load) goes at once, and its rows with it. */
static void song_ud_check(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (s->ud_pend || !(s->ud[SONG_UD_UNDO].ok || s->ud[SONG_UD_REDO].ok)) return;
    int gone = 0;
    for (int k = SONG_UD_UNDO; k <= SONG_UD_REDO; k++)
        if (s->ud[k].ok && !song_ud_same(s, &s->ud[k])) { s->ud[k].ok = 0; gone = 1; }
    if (gone) song_ud_keep(inst);
}
/* Undo (redo 0) or Redo (1): the kept table back, the one it replaces kept
 * for the other. A SONG_JOB_* answer. */
static int song_ud_apply(seq8_instance_t *inst, int redo) {
    song_t *s = &inst->song;
    song_ud_t *u = &s->ud[redo ? SONG_UD_REDO : SONG_UD_UNDO];
    song_ud_t *o = &s->ud[redo ? SONG_UD_UNDO : SONG_UD_REDO];
    if (!u->ok) return SONG_JOB_NOUNDO;
    /* a Combine's or Make unique's step: putting it back (or on again) swaps
     * regions' content, which those edits themselves never do under playback */
    if (u->build && song_playing(inst)) return SONG_JOB_PLAYING;
    if (s->ud_pend || !song_ud_idle(inst)) return SONG_JOB_BUSY;
    if (!song_ud_same(s, u)) { song_ud_drop(inst); return SONG_JOB_UCHANGED; }
    const uint32_t back = song_ud_hash_step(u);     /* the song once the step is in */
    song_ud_take(o, s);
    o->check = back;
    o->ok = 1;
    o->build = u->build;                   /* (its Redo rebuilds as much as its Undo) */
    song_store_restore(s, u);
    o->gen = s->hgen = s->gen;             /* (the song's tables are u's now: they hash to back) */
    s->hval = back;
    s->hok = 1;
    u->ok = 0;
    s->sr_fresh = 0;
    /* the rows the step now kept for the other name are kept from here; the
     * ones no longer kept go only after song_changed has read the parts of
     * the composites now in the song (prows), or a composite brought back
     * would lose its parts */
    for (int t = 0; t < SONG_TRACKS; t++)
        __atomic_store_n(&s->ukeep[t], s->ukeep[t] | song_ud_rows(inst, o, t), __ATOMIC_RELAXED);
    song_recur(inst);
    song_changed(inst);
    song_ud_keep(inst);
    return SONG_JOB_OK;
}
