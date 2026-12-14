/* seq8_song_sq.c — recording Session into the song (Josh, 2026-12-04; the
 * design "Recording Session into the song"): armed from Session View, Layer
 * or Overwrite, it logs what every track plays while the song's table stays
 * as it is, and when it ends one edit writes the log in — one undo step.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own.
 *
 * Where it starts: the song running, its next step (from where the song is);
 * the clips playing with the song off, the next bar, the song started there
 * in place; the transport stopped, after a bar's count-in, the transport and
 * the song started together. The song starts at the loop start with the loop
 * on, else at 0. It ends at a Stop, at song_sq_end, when the song is turned
 * off, when the clock goes back, or — with the loop on — at the loop's end,
 * which stops the transport (one pass).
 *
 * While it runs: Overwrite takes every track off the song, each playing on
 * what it plays (a song link's clip, a song copy's row, looping) as Session
 * does; Layer leaves on the song every track Session has nothing on, and a
 * track whose clip stops goes back on it. The song runs on past its end. Its
 * edits answer BUSY until the log is written in. */

/* Where a recording made from outside the song starts it: the loop start
 * with the loop on, else the song's start. */
static uint32_t song_sq_from(const song_t *s) {
    return s->loop_set && s->loop_on ? s->loop_a : 0;
}
/* The tracks Session has something on: a clip playing or queued. */
static uint8_t song_sq_session(const seq8_instance_t *inst) {
    uint8_t m = 0;
    for (int t = 0; t < NUM_TRACKS; t++) {
        const seq8_track_t *tr = &inst->tracks[t];
        if (tr->clip_playing || tr->queued_clip >= 0 || tr->will_relaunch) m |= (uint8_t)(1u << t);
    }
    return m;
}
static void song_sq_log_reset(song_sq_t *q) {
    q->n = 0;
    q->full = 0;
    q->lch = 0xFF;                           /* (the first step logs every track) */
    memset(q->cur, 0, sizeof q->cur);
}
/* The outcome of a recording is in: SONG_JOB_OK, or why it was not written.
 * Until then it is on (song edits BUSY), its copies' build included. */
static void song_sq_done(song_t *s, int err) {
    s->sq.st = SONG_SQ_IDLE;
    s->sq.err = (uint8_t)err;
    s->sq.seq++;
}

/* The song starts here, recording (a count-in's end, or the bar the clips
 * reached): the song from its start point, the transport left as it is. */
static void song_sq_start(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    const uint8_t sess = song_sq_session(inst);
    song_start_at(inst, song_sq_from(s));
    s->off = s->sq.mode == SONG_SQ_OVERWRITE ? 0xFF : sess;
    s->sq.a = s->from;
    s->sq.st = SONG_SQ_REC;
    song_sq_log_reset(&s->sq);
}
/* The song running: recording from this step on (song_tick, before the
 * tracks move). */
static void song_sq_arm(seq8_instance_t *inst, uint32_t pos) {
    song_t *s = &inst->song;
    s->sq.a = pos;
    s->sq.st = SONG_SQ_REC;
    song_sq_log_reset(&s->sq);
    if (s->sq.mode == SONG_SQ_OVERWRITE) song_take_tracks(inst, 0xFF);
}
/* It ends at step e (exclusive): the log waits to be written in
 * (song_sq_apply, from the job step), or — nothing logged — there is nothing
 * to write. One not started yet is called off. */
static void song_sq_finish(seq8_instance_t *inst, uint32_t e) {
    song_t *s = &inst->song;
    song_sq_t *q = &s->sq;
    if (q->st == SONG_SQ_REC) {
        if (q->n && e > q->a) {
            q->e = e < SONG_MAX_STEPS ? e : SONG_MAX_STEPS;
            q->st = SONG_SQ_DUE;
        } else {
            q->st = SONG_SQ_IDLE;
            song_sq_done(s, SONG_JOB_OK);
        }
        return;
    }
    if (q->st == SONG_SQ_COUNT && inst->count_in_song) {
        inst->count_in_ticks = 0;
        inst->count_in_song = 0;
    }
    if (q->st == SONG_SQ_COUNT || q->st == SONG_SQ_WAIT || q->st == SONG_SQ_ARM) {
        q->st = SONG_SQ_IDLE;
        song_sq_done(s, SONG_JOB_OK);
    }
}

/* Once per master step while recording, after the tracks have played its
 * first tick (render): what each track plays, logged where it changed or the
 * track was launched. A Layer track whose clip has stopped goes back on the
 * song (placed on the next step; silent on this one, as it is heard). */
static void song_sq_step(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_sq_t *q = &s->sq;
    if (q->st != SONG_SQ_REC || s->run != SONG_RUNNING || s->enter) return;
    const uint32_t pos = song_pos(inst);
    q->origin = s->origin;
    for (int t = 0; t < NUM_TRACKS; t++) {
        const seq8_track_t *tr = &inst->tracks[t];
        const uint8_t bit = (uint8_t)(1u << t);
        song_sq_ev_t d;
        memset(&d, 0, sizeof d);
        d.pos = pos;
        d.t = (uint8_t)t;
        if (!(s->off & bit)) d.kind = SONG_SQ_SONG;            /* (Layer only: Overwrite took every track off) */
        else if (tr->clip_playing) { d.kind = SONG_SQ_CLIP; d.clip = tr->active_clip; d.o = tr->rec_origin; }
        else if (q->mode == SONG_SQ_LAYER && tr->queued_clip < 0) {
            s->off &= (uint8_t)~bit;                            /* (its part is the song's from here) */
            s->replace |= bit;
            d.kind = SONG_SQ_SONG;
        }
        const song_sq_ev_t *c = &q->cur[t];
        if (!(q->lch & bit) && c->kind == d.kind && (d.kind != SONG_SQ_CLIP || (c->clip == d.clip && c->o == d.o)))
            continue;
        if (q->n >= SONG_SQ_EV) {                               /* the log is full: the recording ends here */
            q->full = 1;
            song_sq_finish(inst, pos);
            return;
        }
        d.pad = (uint8_t)((q->lch & bit) != 0);                 /* (a launch landed: a region starts here) */
        q->ev[q->n++] = d;
        q->cur[t] = d;
    }
    q->lch = 0;
    q->last = pos;
}

/* ---- the apply: the log written into the song ------------------------- */

/* Track t's entry for a clip it plays from step x on (event d): a Session
 * slot is a link, a hidden row a copy, its offset where the clip is at x. */
static song_sq_ent_t song_sq_ent_clip(const song_sq_t *q, const song_sq_ev_t *d, uint32_t x) {
    song_sq_ent_t e;
    memset(&e, 0, sizeof e);
    const uint32_t el = (x + q->origin) * (uint32_t)TICKS_PER_STEP - d->o;
    const uint32_t e0 = (d->pos + q->origin) * (uint32_t)TICKS_PER_STEP - d->o;
    e.off = el > 0x7FFFFFFFu ? 0 : el / TICKS_PER_STEP;        /* (launched later in its step than x: its top) */
    e.foff = e0 > 0x7FFFFFFFu ? 0 : e0 / TICKS_PER_STEP;
    e.src = d->clip;
    e.row = SONG_RG_NONE;
    if (d->clip < NUM_CLIPS) e.kind = SONG_SQE_LINK;
    else if (d->clip >= CLIP_HID0 && d->clip < CLIP_SLOTS) e.kind = SONG_SQE_COPY;
    return e;
}
/* Track t's entry in the song as it is, from step x on (inside region k):
 * its link, offset on to x; its copy's row as the source of a copy. */
static song_sq_ent_t song_sq_ent_song(const seq8_instance_t *inst, int k, int t, uint32_t x) {
    const song_t *s = &inst->song;
    song_sq_ent_t e;
    memset(&e, 0, sizeof e);
    e.row = SONG_RG_NONE;
    if (k < 0) return e;
    const int i = song_rg_of(s, t, s->sr[k].id);
    if (i < 0) return e;
    const song_rg_t *r = &s->rg[t][i];
    e.off = r->off + (x - s->sr[k].start);
    if (SONG_RG_LINKED(r)) {
        e.kind = SONG_SQE_LINK;
        e.src = (uint8_t)SONG_RG_SLOT(r);
        e.foff = r->off;
        if (inst->tracks[t].pad_mode == PAD_MODE_AUDIO) {
            uint32_t at;
            song_au_entry(inst, t, i, &at, &e.foff);
            e.skip = at - r->off;
        }
    } else {
        e.kind = SONG_SQE_COPY;
        e.src = (uint8_t)(CLIP_HID0 + r->row);
        e.asis = song_comp(inst, t, r) != NULL;
        e.bk = r->e.bk;
    }
    return e;
}
static void song_sq_sort_u32(uint32_t *a, int n) {
    for (int i = 1; i < n; i++) {
        const uint32_t v = a[i];
        int j = i - 1;
        while (j >= 0 && a[j] > v) { a[j + 1] = a[j]; j--; }
        a[j + 1] = v;
    }
}
/* A segment with every track as the song has it, from region k. */
static int song_sq_add_song(seq8_instance_t *inst, int k, uint32_t x, uint32_t y) {
    song_sq_t *q = &inst->song.sq;
    if (q->nseg >= SONG_SR_MAX) return SONG_JOB_REGIONS;
    song_sq_seg_t *g = &q->seg[q->nseg++];
    memset(g, 0, sizeof *g);
    g->start = x;
    g->len = y - x;
    g->color = inst->song.sr[k].color;
    g->keep = (inst->song.sr[k].flags & SONG_SR_KEEP) != 0;
    for (int t = 0; t < SONG_TRACKS; t++) g->e[t] = song_sq_ent_song(inst, k, t, x);
    return SONG_JOB_OK;
}

/* Does segment c carry segment p straight on: end to end, every track the
 * same thing on from where p leaves it, the same color, and its start no
 * launch's landing and no edge a region keeps (one the recording does not
 * write over)? */
static int song_sq_carries(const seq8_instance_t *inst, const song_sq_seg_t *p, const song_sq_seg_t *c) {
    const song_t *s = &inst->song;
    const song_sq_t *q = &s->sq;
    const uint32_t x = c->start;
    if (p->start + p->len != x || p->color != c->color) return 0;
    for (int i = 0; i < q->n; i++) if (q->ev[i].pos == x && q->ev[i].pad) return 0;
    for (int k = 0; k < s->sr_n; k++) {
        const uint32_t S = s->sr[k].start, E = S + s->sr[k].len;
        if ((x == S || x == E) && (q->mode == SONG_SQ_LAYER || x <= q->a || x >= q->e)) return 0;
    }
    int has = 0;
    for (int t = 0; t < SONG_TRACKS; t++) {
        const song_sq_ent_t *a = &p->e[t], *b = &c->e[t];
        if (a->kind != b->kind) return 0;
        if (a->kind == SONG_SQE_NONE) continue;
        has = 1;
        if (a->src != b->src || a->asis != b->asis || a->bk != b->bk || b->off != a->off + p->len) return 0;
    }
    /* two empty ones: a recorded gap and a kept region's empty part stay apart
     * (one with it, the gap would be put as a region, or the part dropped) */
    return has || p->keep == c->keep;
}

/* The segments: the log cut at every change and (Layer) every region edge;
 * every interval in Overwrite, those where a clip plays in Layer; then every
 * region a segment touches covered whole by segments of the song as it is.
 * SONG_JOB_OK, or why not. */
static int song_sq_segments(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_sq_t *q = &s->sq;
    int nb = 0;
    q->nseg = 0;
    q->bnd[nb++] = q->a;
    q->bnd[nb++] = q->e;
    for (int i = 0; i < q->n; i++)
        if (q->ev[i].pos > q->a && q->ev[i].pos < q->e) q->bnd[nb++] = q->ev[i].pos;
    if (q->mode == SONG_SQ_LAYER)
        for (int k = 0; k < s->sr_n; k++) {
            const uint32_t S = s->sr[k].start, E = S + s->sr[k].len;
            if (S > q->a && S < q->e) q->bnd[nb++] = S;
            if (E > q->a && E < q->e) q->bnd[nb++] = E;
        }
    song_sq_sort_u32(q->bnd, nb);
    {
        int u = 0;
        for (int i = 0; i < nb; i++) if (!u || q->bnd[i] != q->bnd[u - 1]) q->bnd[u++] = q->bnd[i];
        nb = u;
    }
    song_sq_ev_t cur[SONG_TRACKS];
    memset(cur, 0, sizeof cur);
    int ei = 0;
    for (int b = 0; b + 1 < nb; b++) {
        const uint32_t x = q->bnd[b], y = q->bnd[b + 1];
        while (ei < q->n && q->ev[ei].pos <= x) { cur[q->ev[ei].t] = q->ev[ei]; ei++; }
        int clip = 0;
        for (int t = 0; t < SONG_TRACKS; t++) clip |= cur[t].kind == SONG_SQ_CLIP;
        if (q->mode == SONG_SQ_LAYER && !clip) continue;
        if (q->nseg >= SONG_SR_MAX) return SONG_JOB_REGIONS;
        const int k = song_sr_at(s, x);
        song_sq_seg_t *g = &q->seg[q->nseg++];
        memset(g, 0, sizeof *g);
        g->start = x;
        g->len = y - x;
        g->color = q->mode == SONG_SQ_LAYER && k >= 0 ? s->sr[k].color : 0;
        for (int t = 0; t < SONG_TRACKS; t++) {
            if (cur[t].kind == SONG_SQ_CLIP) g->e[t] = song_sq_ent_clip(q, &cur[t], x);
            else if (cur[t].kind == SONG_SQ_SONG) g->e[t] = song_sq_ent_song(inst, k, t, x);
            else g->e[t].row = SONG_RG_NONE;
        }
    }
    /* every region a segment touches, covered whole */
    const int nrec = q->nseg;
    for (int k = 0; k < s->sr_n; k++) {
        const uint32_t S = s->sr[k].start, E = S + s->sr[k].len;
        int touched = 0;
        for (int g = 0; g < nrec && !touched; g++)
            touched = q->seg[g].start < E && q->seg[g].start + q->seg[g].len > S;
        if (!touched) continue;
        uint32_t x = S;
        for (int g = 0; g < nrec && x < E; g++) {           /* (the recorded segments are in order) */
            const uint32_t gs = q->seg[g].start, ge = gs + q->seg[g].len;
            if (ge <= x || gs >= E) continue;
            if (gs > x) { const int r = song_sq_add_song(inst, k, x, gs); if (r) return r; }
            x = ge;
        }
        if (x < E) { const int r = song_sq_add_song(inst, k, x, E); if (r) return r; }
    }
    /* in order */
    for (int i = 1; i < q->nseg; i++) {
        const song_sq_seg_t v = q->seg[i];
        int j = i - 1;
        while (j >= 0 && q->seg[j].start > v.start) { q->seg[j + 1] = q->seg[j]; j--; }
        q->seg[j + 1] = v;
    }
    /* a segment that only carries on the one before it is one with it (a
     * track a press took off the song plays the song's own clip until its
     * launch lands) — not where a launch landed, nor where a region already
     * had an edge it keeps */
    {
        int u = 0;
        for (int i = 0; i < q->nseg; i++) {
            if (u && song_sq_carries(inst, &q->seg[u - 1], &q->seg[i])) {
                q->seg[u - 1].len += q->seg[i].len;
                q->seg[u - 1].keep |= q->seg[i].keep;
                continue;
            }
            q->seg[u++] = q->seg[i];
        }
        q->nseg = (uint16_t)u;
    }
    /* a segment with a copy is unique, its links copies too (ruling 7) */
    for (int i = 0; i < q->nseg; i++) {
        song_sq_seg_t *g = &q->seg[i];
        g->any = g->keep;
        for (int t = 0; t < SONG_TRACKS; t++) {
            g->unique |= g->e[t].kind == SONG_SQE_COPY;
            g->any |= g->e[t].kind != SONG_SQE_NONE;
        }
        if (g->unique)
            for (int t = 0; t < SONG_TRACKS; t++) if (g->e[t].kind == SONG_SQE_LINK) g->e[t].kind = SONG_SQE_COPY;
    }
    return SONG_JOB_OK;
}

/* The segments in: each run of them cleared (it holds every region it
 * touches whole), then each put — a region and its tracks' entries. */
static int song_sq_swap(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_sq_t *q = &s->sq;
    if (s->gen != q->gen) return SONG_JOB_MOVED;
    for (int i = 0; i < q->nseg;) {
        const uint32_t x0 = q->seg[i].start;
        uint32_t x1 = x0 + q->seg[i].len;
        while (++i < q->nseg && q->seg[i].start == x1) x1 += q->seg[i].len;
        song_sr_clear(inst, x0, x1);
    }
    /* the regions the clears emptied go now, before any is put: the room
     * check counts them gone, and the table holds no more than SONG_SR_MAX */
    song_sr_reconcile(inst, 0);
    for (int i = 0; i < q->nseg; i++) {
        const song_sq_seg_t *g = &q->seg[i];
        if (!g->any) continue;
        song_sr_t w;
        memset(&w, 0, sizeof w);
        w.start = g->start;
        w.len = g->len;
        w.id = song_sr_take_id(s);
        w.flags = (uint8_t)((g->unique ? SONG_SR_UNIQUE : 0) | (g->keep ? SONG_SR_KEEP : 0));
        w.color = g->color;
        song_sr_put(s, &w);
        for (int t = 0; t < SONG_TRACKS; t++) {
            const song_sq_ent_t *e = &g->e[t];
            if (e->kind == SONG_SQE_NONE) continue;
            song_pl_t p;
            memset(&p, 0, sizeof p);
            p.start = g->start;
            p.len = g->len;
            p.r.off = e->off;
            p.r.id = w.id;
            if (e->kind == SONG_SQE_LINK) { p.r.lnk = (uint8_t)(e->src + 1); p.r.row = SONG_RG_NONE; }
            else { p.r.row = e->row; p.r.e.bk = e->bk; }
            (void)song_rg_insert(s, t, &p);
        }
    }
    song_recur(inst);
    return SONG_JOB_OK;
}

/* The log written into the song: SONG_JOB_OK | SONG_ANS_CHANGED (no copy to
 * build: in at once), SONG_ANS_NONE (its copies queued: its swap answers),
 * SONG_JOB_EMPTY (nothing to write: a Layer recording where no clip played),
 * or why not. One edit, one undo step (the verb is SONG_V_UNDO). */
static int song_sq_apply(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_sq_t *q = &s->sq;
    q->refused = 0;
    if (q->e <= q->a || !q->n) { song_sq_done(s, SONG_JOB_OK); return SONG_JOB_OK; }
    if (s->uq.op) { song_sq_done(s, SONG_JOB_QUEUE); return SONG_JOB_QUEUE; }
    int err = song_sq_segments(inst);
    if (!err && !q->nseg) { song_sq_done(s, SONG_JOB_EMPTY); return SONG_JOB_EMPTY; }   /* (Layer, no clip played: nothing to write) */
    /* room: regions, each track's entries, unique regions and rows */
    int touched = 0, tuq = 0, put = 0, nu = 0;
    int ent[SONG_TRACKS] = {0};
    if (!err) {
        /* (every region a segment overlaps goes: the segments cover it whole) */
        for (int k = 0; k < s->sr_n; k++) {
            const uint32_t S = s->sr[k].start, E = S + s->sr[k].len;
            int in = 0;
            for (int g = 0; g < q->nseg && !in; g++) in = q->seg[g].start < E && q->seg[g].start + q->seg[g].len > S;
            if (!in) continue;
            touched++;
            tuq += (s->sr[k].flags & SONG_SR_UNIQUE) != 0;
            for (int t = 0; t < SONG_TRACKS; t++) ent[t] -= song_rg_of(s, t, s->sr[k].id) >= 0;
        }
        for (int g = 0; g < q->nseg; g++) {
            if (!q->seg[g].any) continue;
            put++;
            nu += q->seg[g].unique;
            for (int t = 0; t < SONG_TRACKS; t++) ent[t] += q->seg[g].e[t].kind != SONG_SQE_NONE;
        }
        if (s->sr_n - touched + put > SONG_SR_MAX) err = SONG_JOB_REGIONS;
        for (int t = 0; t < SONG_TRACKS && !err; t++) if (s->rg_n[t] + ent[t] > SONG_ROWS) err = SONG_JOB_ROWS;
        if (!err && nu && (song_uq_count(s) - tuq + nu > SONG_UQ_MAX || song_uq_rows(s) + nu > SONG_UQ_MAX)) err = SONG_JOB_UFULL;
    }
    /* each unique segment's copies, one row index for its tracks */
    song_uq_plan_t p[SONG_JOBS];
    int np = 0;
    uint64_t also = 0;
    for (int g = 0; g < q->nseg && !err; g++) {
        song_sq_seg_t *sg = &q->seg[g];
        if (!sg->unique || !sg->any) continue;
        uint8_t m = 0;
        for (int t = 0; t < SONG_TRACKS; t++) if (sg->e[t].kind == SONG_SQE_COPY) m |= (uint8_t)(1u << t);
        const int h = song_shared_row(inst, m, 0, also);
        if (h < 0) { err = SONG_JOB_NOROW; break; }
        also |= 1ull << h;
        for (int t = 0; t < SONG_TRACKS; t++) {
            if (!((m >> t) & 1u)) continue;
            if (np >= SONG_JOBS - 1) { err = SONG_JOB_QUEUE; break; }
            sg->e[t].row = (uint8_t)h;
            p[np] = song_uq_p(t, sg->e[t].src, sg->start, sg->len, sg->e[t].off + sg->e[t].skip, h, sg->e[t].asis ? 1 : 0, SONG_UQR_REC);
            p[np].foff = sg->e[t].foff;
            q->cpseg[np] = (uint8_t)g;
            q->cpt[np] = (uint8_t)t;
            np++;
        }
    }
    if (!err && np) err = song_uq_room(inst, p, np);
    if (err && song_ud_room(err)) { q->refused = (uint8_t)err; return err; }   /* (the dispatcher may retry it) */
    if (err) { song_sq_done(s, err); return err; }
    q->gen = s->gen;
    if (!np) {
        err = song_sq_swap(inst);
        song_sq_done(s, err);
        return err ? err : (SONG_JOB_OK | SONG_ANS_CHANGED);
    }
    {
        song_sr_t w;
        memset(&w, 0, sizeof w);
        song_uq_open(s, SONG_UQ_REC, &w);
    }
    q->ncp = (uint16_t)np;
    q->got = 0;
    song_uq_queue(inst, p, np);
    return SONG_ANS_NONE;
}
/* A recording's copy built (song_uq_got, in queue order): what its entry
 * plays from. */
static void song_sq_got(song_t *s, uint32_t off) {
    song_sq_t *q = &s->sq;
    if (q->got >= q->ncp) return;
    q->seg[q->cpseg[q->got]].e[q->cpt[q->got]].off = off;
    q->got++;
}
/* ...and its rows let go at the swap (song_uq_swap): the ones the song now
 * plays stay in use as any region's do. */
static void song_sq_unhold(seq8_instance_t *inst) {
    song_sq_t *q = &inst->song.sq;
    for (int i = 0; i < q->ncp; i++) {
        const int h = q->seg[q->cpseg[i]].e[q->cpt[i]].row;
        if (h != SONG_RG_NONE && ((inst->song.hold[q->cpt[i]] >> h) & 1u)) song_unhold(inst, q->cpt[i], h);
    }
    q->ncp = q->got = 0;
}

/* The log waits and nothing is building: it is written in, as the edit it
 * is (song_job_step, once a block). */
/* Does writing the log in build a copy? A hidden row a track played, or a
 * unique region the recording reaches (its pieces are re-expressed as
 * copies). Copies are built once the transport has stopped (ruling 7: after
 * Stop). */
static int song_sq_copies(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    const song_sq_t *q = &s->sq;
    for (int i = 0; i < q->n; i++)
        if (q->ev[i].kind == SONG_SQ_CLIP && q->ev[i].clip >= NUM_CLIPS) return 1;
    for (int k = 0; k < s->sr_n; k++)
        if ((s->sr[k].flags & SONG_SR_UNIQUE) && s->sr[k].start < q->e && s->sr[k].start + s->sr[k].len > q->a) return 1;
    return 0;
}
static int song_set_param(seq8_instance_t *inst, const char *key, const char *val);
static void song_sq_due(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_sq_t *q = &s->sq;
    if (q->st == SONG_SQ_DUE && q->refused) {      /* refused for room, and not retried in: final */
        const int err = q->refused;
        q->refused = 0;
        song_sq_done(s, err);
        return;
    }
    if (q->st == SONG_SQ_COUNT && !inst->count_in_ticks && !inst->playing) {   /* (its count-in called off) */
        inst->count_in_song = 0;
        q->st = SONG_SQ_IDLE;
        song_sq_done(s, SONG_JOB_OK);
        return;
    }
    if (q->st != SONG_SQ_DUE || s->uq.op || s->ud_pend || !song_ud_idle(inst)) return;   /* (its copies building: once) */
    if (inst->playing && song_sq_copies(inst)) return;
    song_set_param(inst, "song_sq_apply", "");
}
