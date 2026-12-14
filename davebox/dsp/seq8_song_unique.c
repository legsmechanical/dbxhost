/* seq8_song_unique.c — unique regions: every edit that makes copies (Make
 * unique, Split, a paste of a unique region, a clip assigned into one, an
 * edit cutting into one) builds them as jobs first, then swaps the whole
 * edit in at once; a track playing the region goes on from its copy.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

/* ---- unique regions -------------------------------------------------------
 *
 * A unique region's tracks each hold a copy of their own, all in one hidden
 * row index. Every edit that makes copies — Make unique, Split (its second
 * half), a paste of a unique region, a clip assigned into one — is a UNIQUE
 * EDIT (song_t.uq): its copies are built first, one job per track
 * (SONG_JOB_UQB), into rows held for it while the song plays on as it was;
 * then one job (SONG_JOB_UQS) checks that the region is still as asked and
 * applies the whole edit at once — or lets every row go and changes nothing.
 * A track playing the region goes on from its copy on that very tick, at the
 * same place, its program not sent again when it is the same.
 *
 * A copy is the track's clip as it plays there, written out to the region's
 * length (seq8_unroll.c: Iter and direction as they play from the region's start,
 * drum lanes each on its own, play effects left live). An Audio clip's copy is
 * the clip itself, looping and sharing its sample; so is a copy of a copy
 * (a unique region's, already written out). The edit answers once, from its
 * swap (the copies' jobs are quiet). */

static int song_uq_count(const song_t *s) {
    int n = 0;
    for (int k = 0; k < s->sr_n; k++) n += (s->sr[k].flags & SONG_SR_UNIQUE) != 0;
    return n;
}
/* Hidden row indices in use on any track: regions', a composite's parts',
 * and rows an edit holds. */
static uint64_t song_rows_in_use(const song_t *s) {
    uint64_t m = song_hid_mask(s);
    for (int t = 0; t < SONG_TRACKS; t++) m |= s->hold[t];
    return m;
}
static int song_uq_rows(const song_t *s) {
    return __builtin_popcountll(song_rows_in_use(s));
}
/* Would `regions` more unique regions, taking `rows` more row indices, pass
 * SONG_UQ_MAX? Kept under it, two indices are always free on every track:
 * the two a Combine needs, so Combine is the way out of SONG FULL. */
static int song_uq_full(const song_t *s, int regions, int rows) {
    return song_uq_count(s) + regions > SONG_UQ_MAX || song_uq_rows(s) + rows > SONG_UQ_MAX;
}

/* A row index free on every track of `mask` (no region of theirs uses it, no
 * job holds it): a locked one first; -1 none. */
static int song_shared_row(const seq8_instance_t *inst, uint8_t mask, int locked_only, uint64_t also) {
    const song_t *s = &inst->song;
    const uint64_t lk = __atomic_load_n(&inst->hid_locked, __ATOMIC_ACQUIRE);
    uint64_t busy = also;
    for (int t = 0; t < SONG_TRACKS; t++)
        if ((mask >> t) & 1u) busy |= song_track_busy(s, t);
    for (int h = 0; h < SONG_ROWS; h++) if (!((busy >> h) & 1u) && ((lk >> h) & 1u)) return h;
    if (!locked_only)
        for (int h = 0; h < SONG_ROWS; h++) if (!((busy >> h) & 1u)) return h;
    return -1;
}

static int song_sr_id(const song_t *s, uint8_t id) {
    const int k = (int)s->sri[id] - 1;      /* (the store's index: the first region with that id) */
#ifdef SEQ8_TESTING
    int j = 0;
    while (j < s->sr_n && s->sr[j].id != id) j++;
    if ((j < s->sr_n ? j : -1) != k) {
        fprintf(stderr, "SONG_GEN: the region index for id %u says %d, the regions %d\n", (unsigned)id, k, j < s->sr_n ? j : -1);
        abort();
    }
#endif
    return k;
}
/* Track t's entry in the song-wide region `id`, or -1. */
static int song_rg_of(const song_t *s, int t, uint8_t id) {
    return s->rgx[t][id] ? s->rgx[t][id] - 1 : -1;
}
/* Is track t's copy of clip `src` written out (along its span)? An empty
 * clip is copied as it is. */
static int song_uq_unrolls(const seq8_instance_t *inst, int t, int src) {
    const seq8_track_t *tr = &inst->tracks[t];
    /* (an Audio clip too: its automation is written out along the span, as
     * any clip's; its audio is the copy's origin — song_au_origin) */
    if (!song_slot_has_content(inst, t, src)) return 0;
    if (tr->pad_mode == PAD_MODE_DRUM && !tr->drum_clips[src]) return 0;
    return 1;
}
/* What one copy takes from the song's memory: what it is copied as (its
 * blocks), or what the walk that writes it out will grow (ur_copy_cost). */
static size_t ur_copy_cost(const seq8_instance_t *inst, int t, int src, uint32_t off, uint32_t len,
                           int staged, int ssrc, uint32_t soff, uint32_t slen);
/* One copy a unique edit will build: track t's clip src, from `off` for
 * `len` steps, into row `row`, as role. mode 0: written out where it can be
 * (song_uq_unrolls), 1: copied as it is, 2: written out (a stage's row: it
 * is empty until its own copy runs). */
typedef struct {
    uint8_t  t, src, row, mode, role;
    uint32_t start, len, off;
    uint32_t foff;                                /* from a Session slot: its region's own entry (song_job_t) */
    uint8_t  fit;                                 /* an empty clip for the region clip editor (song_job_t) */
    uint8_t  blank;                               /* no source: a fresh empty clip (song_job_t) */
    uint8_t  chain;                               /* a link's passes from its chain's launch (song_job_t) */
    uint32_t cel, ce0;
    /* written out from a stage still to be built (a Split's): costed as the
     * stage will be, slot ssrc from soff for slen steps */
    uint8_t  staged, ssrc;
    uint32_t soff, slen;
    uint8_t  lch;                                 /* its region launched at its start (song_job_t) */
} song_uq_plan_t;
#define SONG_UQ_PLAN (SONG_TRACKS * 2)
static song_uq_plan_t song_uq_p(int t, int src, uint32_t start, uint32_t len, uint32_t off, int row, int mode, int role) {
    song_uq_plan_t p;
    memset(&p, 0, sizeof p);
    p.t = (uint8_t)t; p.src = (uint8_t)src; p.start = start; p.len = len; p.off = off;
    p.row = (uint8_t)row; p.mode = (uint8_t)mode; p.role = (uint8_t)role;
    return p;
}
/* A copy of linked region i of track t written out: its passes (Iter) count
 * from where the link's chain launched the clip — a link carried straight on
 * from the one before it (a split's or an insert's second half) was not
 * launched at its own start — as the link plays it. */
static void song_uq_chain(const seq8_instance_t *inst, int t, int i, song_uq_plan_t *p) {
    song_chain_pos(inst, t, i, &p->cel, &p->ce0);
    p->chain = 1;
}
static int song_uq_plan_unrolls(const seq8_instance_t *inst, const song_uq_plan_t *p) {
    return p->mode == 2 || (p->mode == 0 && song_uq_unrolls(inst, p->t, p->src));
}
static size_t song_uq_cost(const seq8_instance_t *inst, const song_uq_plan_t *p) {
    if (!song_uq_plan_unrolls(inst, p)) return song_slot_cost(inst, p->t, p->src);
    return ur_copy_cost(inst, p->t, p->src, p->off, p->len, p->staged, p->ssrc, p->soff, p->slen);
}
/* The planned copies: queue room and the song's memory, or why not. */
static int song_uq_room(const seq8_instance_t *inst, const song_uq_plan_t *p, int n) {
    size_t cost = 0;
    if (n + 1 > song_queue_room(&inst->song)) return SONG_JOB_QUEUE;
    for (int i = 0; i < n; i++) cost += song_uq_cost(inst, &p[i]);
    return song_affords(inst, cost) ? SONG_JOB_OK : SONG_JOB_FULL;
}

/* One planned copy into the queue, its row held for it. */
static void song_uq_push(seq8_instance_t *inst, const song_uq_plan_t *p) {
    song_t *s = &inst->song;
    song_job_t *j = &s->job[s->job_head % SONG_JOBS];
    const int un = song_uq_plan_unrolls(inst, p);
    const int t = p->t;
    memset(j, 0, sizeof *j);
    j->t = (uint8_t)t; j->kind = SONG_JOB_UQB; j->src = p->src;
    j->start = p->start; j->len = p->len; j->off = p->off;
    j->row = p->row;
    j->asis = (uint8_t)!un;                      /* 1: copied as it is */
    j->role = p->role;
    j->foff = p->foff;
    j->fit = p->fit;
    j->blank = p->blank;
    j->chain = p->chain; j->cel = p->cel; j->ce0 = p->ce0;
    j->lch = p->lch;
    j->quiet = 1;
    j->cost = (uint32_t)song_uq_cost(inst, p);
    s->promised += j->cost;
    s->hold[t] |= 1ull << p->row;
    s->uq.want |= (uint8_t)(1u << t);
    s->uq.need[t]++;
    if (p->role == SONG_UQR_FIRST) s->uq.row1[t] = p->row;
    else if (p->role == SONG_UQR_STAGE) s->uq.stage[t] = p->row;
    else if (p->role == SONG_UQR_SECOND) s->uq.row2[t] = p->row;
    else if (p->role != SONG_UQR_REC) s->uq.row[t] = p->row;   /* (a recording's: song_t.sq keeps them) */
    s->job_head++;
}
/* A copy built: what its entry will play (a written-out copy: from its top,
 * looping, being exactly its span). */
static void song_uq_got(song_t *s, int t, int role, uint32_t off) {
    s->uq.done[t]++;
    if (role == SONG_UQR_MAIN) s->uq.off[t] = off;
    else if (role == SONG_UQR_FIRST) s->uq.off1[t] = off;
    else if (role == SONG_UQR_SECOND) s->uq.off2[t] = off;
    else if (role == SONG_UQR_REC) song_sq_got(s, off);
}
/* ...and the job that applies the edit once every copy is built. */
static void song_uq_close(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_job_t *j = &s->job[s->job_head % SONG_JOBS];
    memset(j, 0, sizeof *j);
    j->kind = SONG_JOB_UQS;
    j->quiet = 1;
    s->job_head++;
}
/* Room checked, then every planned copy queued and the swap after them. */
static void song_uq_queue(seq8_instance_t *inst, const song_uq_plan_t *p, int n) {
    for (int i = 0; i < n; i++) song_uq_push(inst, &p[i]);
    song_uq_close(inst);
}
/* A new unique edit: op on region w. */
static void song_uq_open(song_t *s, int op, const song_sr_t *w) {
    memset(&s->uq, 0, sizeof s->uq);
    s->uq.op = (uint8_t)op;
    s->uq.id = w->id;
    s->uq.start = w->start;
    s->uq.len = w->len;
    memset(s->uq.srow, SONG_RG_NONE, sizeof s->uq.srow);
    memset(s->uq.row, SONG_RG_NONE, sizeof s->uq.row);
    memset(s->uq.row1, SONG_RG_NONE, sizeof s->uq.row1);
    memset(s->uq.stage, SONG_RG_NONE, sizeof s->uq.stage);
    memset(s->uq.row2, SONG_RG_NONE, sizeof s->uq.row2);
    memset(s->uq.xsrow, SONG_RG_NONE, sizeof s->uq.xsrow);
}

/* The tracks sounding region `id` right now. */
static uint8_t song_uq_sounding(const seq8_instance_t *inst, uint8_t id) {
    const song_t *s = &inst->song;
    uint8_t m = 0;
    if (s->run != SONG_RUNNING || s->enter) return 0;
    for (int t = 0; t < SONG_TRACKS; t++)
        if (!((s->off >> t) & 1u) && song_cur(s, t) != SONG_RG_NONE && song_cur(s, t) < s->rg_n[t]
            && s->rg[t][song_cur(s, t)].id == id && inst->tracks[t].clip_playing)
            m |= (uint8_t)(1u << t);
    return m;
}
/* A table groove's early claims (notes already fired ahead of their tick),
 * moved from the clip that fired them onto the copy that now plays: the same
 * note there — its pitch, due where the copy is on that tick — so its own
 * tick finds the claim and stands down instead of playing it again. `el`:
 * the copy's elapsed ticks now. A claim with no such note is dropped. */
static void song_uq_claims(seq8_instance_t *inst, int t, int oldc, int c, uint32_t el, uint8_t ntok) {
    seq8_track_t *tr = &inst->tracks[t];
    const uint32_t now = groove_master_tick(inst);
    int k = 0;
    for (int i = 0; i < ntok && i < GROOVE_TOK_MAX; i++) {
        const uint8_t lane = inst->song_tok_keep[i].lane;
        const clip_t *oc, *ncl;
        int q;
        if (inst->song_tok_keep[i].clip != oldc) continue;
        if (lane == 0xFF) {
            oc = &tr->clips[oldc]; ncl = &tr->clips[c]; q = tr->pfx.quantize;
        } else {
            if (lane >= DRUM_LANES || !tr->drum_clips[oldc] || !tr->drum_clips[c]) continue;
            oc = &dl_r(tr->drum_clips[oldc], lane)->clip;
            ncl = &dl_r(tr->drum_clips[c], lane)->clip;
            q = dl_r(tr->drum_clips[c], lane)->pfx_params.quantize;
        }
        if (inst->song_tok_keep[i].ni >= oc->note_count) continue;
        const uint8_t pitch = oc->notes[inst->song_tok_keep[i].ni].pitch;
        const uint32_t tps = ncl->ticks_per_step ? ncl->ticks_per_step : TICKS_PER_STEP;
        const uint32_t L = (uint32_t)(ncl->length ? ncl->length : 1) * tps;
        const uint32_t x = (uint32_t)ncl->loop_start * tps + (el + (inst->song_tok_keep[i].due - now)) % L;
        for (uint16_t j = 0; j < ncl->note_count; j++) {
            const note_t *n = &ncl->notes[j];
            if (!n->active || n->pitch != pitch || note_audio_reverse_cmp_tick(n, ncl, q) != x) continue;
            tr->early_tok[k] = inst->song_tok_keep[i];
            tr->early_tok[k].ni = j;
            tr->early_tok[k].clip = (uint8_t)c;
            k++;
            break;
        }
    }
    tr->early_tok_n = (uint8_t)k;
}

/* Track t, which was sounding the region an edit just changed, goes on from
 * the copy now under the playhead on this very tick, at the same place, its
 * program not sent again when the copy's is the same (it carries the
 * clip's). `same`: the copy holds what was playing (a split, an insert's or a
 * paste's parts — Make unique never swaps while playing), so
 * nothing the track has under way is touched — notes, ratchet hits still to
 * come, what an arpeggiator holds — and it plays on as if nothing changed;
 * otherwise (a new clip assigned) what is sounding rings on, as at a region's
 * edge. A track whose clip did not change is left as it is. */
static void song_uq_relaunch(seq8_instance_t *inst, int t, int same_content) {
    song_t *s = &inst->song;
    seq8_track_t *tr = &inst->tracks[t];
    const uint32_t pos = song_pos(inst);
    const int i = song_rg_at(s, t, pos);
    if (i < 0 || SONG_RG_LINKED(&s->rg[t][i])) return;
    song_pl_t rv;
    if (!song_view(inst, t, i, pos, &rv)) { song_cur_lose(s, t); return; }
    const song_rg_t *r = &rv.r;                  /* (a composite: its part there) */
    if (!s->cur_lnk[t] && s->cur_row[t] == r->row && s->cur_start[t] == rv.start && tr->active_clip == CLIP_HID0 + r->row) {
        song_cur_to(s, t, i);
        s->replace &= (uint8_t)~(1u << t);       /* (it plays on: an entry replaced around it is not a new place) */
        return;
    }
    const int c = CLIP_HID0 + r->row;
    const uint32_t el = (pos - rv.start + r->off) * (uint32_t)TICKS_PER_STEP + inst->master_tick_in_step;
    clip_t *nc = &tr->clips[c];
    const clip_t *oc = &tr->clips[tr->active_clip];
    const int16_t p = nc->program, bm = nc->bank_msb, bl = nc->bank_lsb;
    const int same = oc->program == p && oc->bank_msb == bm && oc->bank_lsb == bl;
    if (same) nc->program = nc->bank_msb = nc->bank_lsb = -1;      /* nothing to send: it is already there */
    if (!same_content) song_carry_hand_off(inst, tr);
    const int oldc = tr->active_clip;
    uint8_t ntok = 0;
    au_track_t *at = &inst->au_trk[t];
    const int32_t keep_lt = at->last_tick;
    const uint8_t keep_fo = at->free_on;
    const int32_t keep_now = song_clip_tick(tr);
    if (same_content) {                          /* the launch clears a table groove's early claims */
        ntok = tr->early_tok_n;
        memcpy(inst->song_tok_keep, tr->early_tok, sizeof inst->song_tok_keep);
    }
    track_launch_at(inst, t, c, el);
    nc->program = p; nc->bank_msb = bm; nc->bank_lsb = bl;
    if (same_content) song_uq_claims(inst, t, oldc, c, el, ntok);
    if (same_content && tr->pad_mode == PAD_MODE_AUDIO)           /* its sample plays on (a Free one too: the copy plays what it was playing) */
        song_au_carry(inst, t, oldc, c, keep_lt, keep_fo, keep_now, song_clip_tick(tr));
    song_cur_on(s, t, i, r->row, 0, rv.start);
}

/* ---- an edit cutting into a unique region -------------------------------
 *
 * An insert, a remove, a clear or a paste that cuts into a unique region X
 * (across it, or into its head) first writes X's parts to their own copies,
 * as Split does — the part before the cut (FIRST) and the part after it
 * (SECOND, a region of its own) — so each part made longer later repeats only
 * what it held; then the edit runs on the parts, in the same swap. */

/* The unique region an edit of [a, b) (b == a: an insert at a) cuts into:
 * across it (a part stays each side) or into its head (the part after b
 * stays); -1 none. skip: a region not to count (a cut paste's source). */
static int song_uq_cutting(const song_t *s, uint32_t a, uint32_t b, int skip) {
    for (int k = 0; k < s->sr_n; k++) {
        const song_sr_t *w = &s->sr[k];
        const uint32_t S = w->start, E = w->start + w->len;
        if (k == skip || !(w->flags & SONG_SR_UNIQUE)) continue;
        if (b == a ? (S < a && E > a) : ((S < a && E > b) || (S >= a && S < b && E > b))) return k;
    }
    return -1;
}

/* The copies X's parts need, added to p (n): rows h1 (FIRST), h2 (SECOND),
 * one index each across X's tracks, none of `also`. Or why not. */
static int song_uq_xplan(const seq8_instance_t *inst, int k, uint32_t a, uint32_t b, uint64_t also,
                         song_uq_plan_t *p, int *n) {
    const song_t *s = &inst->song;
    const song_sr_t *w = &s->sr[k];
    const uint32_t S = w->start, E = w->start + w->len;
    uint8_t m1 = 0;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((w->tracks >> t) & 1u)) continue;
        const song_rg_t *r = &s->rg[t][song_rg_of(s, t, w->id)];
        if (a > S && (song_uq_unrolls(inst, t, CLIP_HID0 + r->row) || song_comp(inst, t, r))) m1 |= (uint8_t)(1u << t);
    }
    const int h2 = song_shared_row(inst, w->tracks, 0, also);
    const int h1 = m1 ? song_shared_row(inst, m1, 0, also | (h2 >= 0 ? 1ull << h2 : 0)) : SONG_RG_NONE;
    if (h2 < 0 || h1 < 0) return SONG_JOB_NOROW;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((w->tracks >> t) & 1u)) continue;
        const song_rg_t *r = &s->rg[t][song_rg_of(s, t, w->id)];
        const int src = CLIP_HID0 + r->row;
        const uint32_t o2 = r->off + (b - S);
        if ((m1 >> t) & 1u) p[(*n)++] = song_uq_p(t, src, S, a - S, r->off, h1, song_comp(inst, t, r) ? 1 : 2, SONG_UQR_FIRST);
        p[(*n)++] = song_uq_p(t, src, b, E - b, o2, h2,
                              song_uq_unrolls(inst, t, src) ? 2 : 1, SONG_UQR_SECOND);
    }
    return SONG_JOB_OK;
}
/* The edit under way cuts X: noted in it (after song_uq_open). */
static void song_uq_xnote(song_t *s, int k, uint32_t a, uint32_t b) {
    const song_sr_t *w = &s->sr[k];
    s->uq.xid = w->id; s->uq.xstart = w->start; s->uq.xlen = w->len; s->uq.xa = a; s->uq.xb = b;
    for (int t = 0; t < SONG_TRACKS; t++)
        if ((w->tracks >> t) & 1u) s->uq.xsrow[t] = s->rg[t][song_rg_of(s, t, w->id)].row;
}
/* X as noted, still as it was? */
static int song_uq_xsame(const song_t *s) {
    const song_uq_t *q = &s->uq;
    const int k = song_sr_id(s, q->xid);
    if (k < 0 || s->sr[k].start != q->xstart || s->sr[k].len != q->xlen) return 0;
    for (int t = 0; t < SONG_TRACKS; t++) {
        const int i = song_rg_of(s, t, q->xid);
        if ((q->xsrow[t] == SONG_RG_NONE) != (i < 0)) return 0;
        if (i >= 0 && (SONG_RG_LINKED(&s->rg[t][i]) || s->rg[t][i].row != q->xsrow[t])) return 0;
    }
    return 1;
}
/* X in its parts: the part before xa (its own copy where one was built, else
 * as it was), the part from xb a unique region of its own; X gone when none
 * of it is before xa. The rows its parts no longer use, in old[]; the new
 * region's id, in *yid. */
static void song_uq_shape(seq8_instance_t *inst, uint8_t *old, uint8_t *yid) {
    song_t *s = &inst->song;
    song_uq_t *q = &s->uq;
    const int k = song_sr_id(s, q->xid);
    const song_sr_t X = s->sr[k];
    const uint32_t S = X.start, E = X.start + X.len;
    song_sr_t y = song_sr_from(&X, q->xb);
    y.id = song_sr_take_id(s);
    y.tracks = 0;
    memset(y.lnk, 0, sizeof y.lnk);
    *yid = y.id;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((X.tracks >> t) & 1u)) continue;
        const int i = song_rg_of(s, t, X.id);
        song_pl_t r = song_pl(s, t, i);
        const uint8_t xbk = r.r.e.bk;              /* (a baked copy's parts: baked) */
        if (q->xa > S) {
            r.len = q->xa - S;
            if (q->row1[t] != SONG_RG_NONE) {
                old[t] = r.r.row;
                r.r.row = q->row1[t]; r.r.off = q->off1[t];
            }
            song_rg_put(s, t, i, &r);
        } else {
            old[t] = r.r.row;
            song_rg_remove(inst, t, i, 0);
        }
        song_pl_t sec;
        memset(&sec, 0, sizeof sec);
        sec.start = q->xb; sec.len = E - q->xb;
        sec.r.off = q->off2[t]; sec.r.row = q->row2[t]; sec.r.id = y.id;
        sec.r.e.bk = xbk;
        song_rg_insert(s, t, &sec);
    }
    if (q->xa > S) { song_sr_t x = s->sr[k]; x.len = q->xa - S; song_sr_set(s, k, &x); }
    else song_sr_remove(s, k);
    song_sr_put(s, &y);
}
/* After the edit: a track that was sounding X and is still on one of its
 * parts where that part was put (the same content under it) goes on from
 * its copy at once; the rows X's parts let go, go. */
static void song_uq_xafter(seq8_instance_t *inst, uint8_t was, const uint8_t *old, uint8_t yid) {
    song_t *s = &inst->song;
    const song_uq_t *q = &s->uq;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((was >> t) & 1u)) continue;
        const int i = song_rg_at(s, t, song_pos(inst));
        if (i < 0) continue;
        const song_rg_t *r = &s->rg[t][i];
        const uint32_t S = song_st(s, t, i);
        if ((r->id == q->xid && S == q->xstart) || (r->id == yid && S == q->xb)) song_uq_relaunch(inst, t, 1);
    }
    for (int t = 0; t < SONG_TRACKS; t++) if (old[t] != SONG_RG_NONE) song_row_release(inst, t, old[t]);
}

/* An insert (INS: n at a), a remove (RM: [a, b)) or a clear (CLR: [a, b))
 * that cuts into a unique region: taken as a unique edit (its parts written
 * first) — refused, or queued (SONG_ANS_NONE). SONG_ANS_PASS: it cuts into
 * none — the caller does it as ever. */
static int song_uq_edit(seq8_instance_t *inst, int kind, uint32_t a, uint32_t b, uint32_t n) {
    song_t *s = &inst->song;
    song_uq_plan_t p[SONG_UQ_PLAN];
    int np = 0;
    const int k = song_uq_cutting(s, a, kind == SONG_UQE_INS ? a : b, -1);
    if (k < 0) return SONG_ANS_PASS;
    if (s->uq.op) return SONG_JOB_QUEUE;
    const song_sr_t X = s->sr[k];
    if (X.start < a && song_uq_full(s, 1, 1)) return SONG_JOB_UFULL;
    if (s->sr_n >= SONG_SR_MAX) return SONG_JOB_REGIONS;
    for (int t = 0; t < SONG_TRACKS; t++)
        if (((X.tracks >> t) & 1u) && s->rg_n[t] >= SONG_ROWS) return SONG_JOB_ROWS;
    {
        int e = song_uq_xplan(inst, k, a, kind == SONG_UQE_INS ? a : b, 0, p, &np);
        if (!e) e = song_uq_room(inst, p, np);
        if (e) return e;
    }
    song_uq_open(s, SONG_UQ_EDIT, &X);
    s->uq.ekind = (uint8_t)kind;
    s->uq.at = n;
    song_uq_xnote(s, k, a, kind == SONG_UQE_INS ? a : b);
    memcpy(s->uq.srow, s->uq.xsrow, sizeof s->uq.srow);
    song_uq_queue(inst, p, np);
    return SONG_ANS_NONE;
}

static int song_comb_apply(seq8_instance_t *inst);
static void song_sr_clear(seq8_instance_t *inst, uint32_t a, uint32_t b);   /* (seq8_song_edit.c) */
/* The edit under way, applied (its copies all built): SONG_JOB_OK, or why
 * not — nothing changed then. */
static int song_uq_apply(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_uq_t *q = &s->uq;
    if (q->op == SONG_UQ_COMBINE) return song_comb_apply(inst);   /* (no one region to find: a range) */
    if (q->op == SONG_UQ_REC) return song_sq_swap(inst);          /* (a recording: its segments) */
    /* Make unique: the transport started while the copies were built (a clock
     * or a start from outside) — nothing changes under it, it is refused */
    if (q->op == SONG_UQ_MAKE && (inst->playing || s->run == SONG_RUNNING)) return SONG_JOB_PLAYING;
    const int k = song_sr_id(s, q->id);
    uint8_t old[SONG_TRACKS];
    memset(old, SONG_RG_NONE, sizeof old);
    if (k < 0 || s->sr[k].start != q->start || s->sr[k].len != q->len) return SONG_JOB_MOVED;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((q->want >> t) & 1u)) continue;
        const int i = song_rg_of(s, t, q->id);
        if (q->srow[t] == SONG_RG_NONE && !q->lnk[t]) { if (i >= 0) return SONG_JOB_MOVED; continue; }   /* (an assign onto no entry) */
        if (i < 0 || s->rg[t][i].lnk != q->lnk[t] || (!q->lnk[t] && s->rg[t][i].row != q->srow[t])) return SONG_JOB_MOVED;
    }
    const uint8_t was = song_uq_sounding(inst, q->id);
    const uint32_t end = q->start + q->len;
    switch (q->op) {
    case SONG_UQ_MAKE:
        if ((s->sr[k].flags & SONG_SR_UNIQUE) || s->sr[k].tracks != q->want) return SONG_JOB_MOVED;
        for (int t = 0; t < SONG_TRACKS; t++) {
            if (!((q->want >> t) & 1u)) continue;
            const int i = song_rg_of(s, t, q->id);
            song_rg_t r = s->rg[t][i];
            r.lnk = 0; r.row = q->row[t]; r.off = q->off[t];
            song_rg_set(s, t, i, &r);
        }
        {
            song_sr_t x = s->sr[k];
            x.flags |= SONG_SR_UNIQUE;
            song_sr_set(s, k, &x);
        }
        break;
    case SONG_UQ_SPLIT: {
        if (s->sr[k].tracks != q->want) return SONG_JOB_MOVED;
        if (s->sr_n >= SONG_SR_MAX) return SONG_JOB_REGIONS;
        for (int t = 0; t < SONG_TRACKS; t++) if (((q->want >> t) & 1u) && s->rg_n[t] >= SONG_ROWS) return SONG_JOB_ROWS;
        /* (sr[k] is the region as asked: its start and length are q's, checked above) */
        song_sr_t first = s->sr[k];
        song_sr_t nw = song_sr_split(&first, q->at, q->at);
        song_sr_set(s, k, &first);
        nw.id = song_sr_take_id(s);
        nw.flags = (uint8_t)(SONG_SR_UNIQUE | (s->sr[k].flags & (SONG_SR_BAKED | SONG_SR_KEEP)));
        for (int t = 0; t < SONG_TRACKS; t++) {
            if (!((q->want >> t) & 1u)) continue;
            const int i = song_rg_of(s, t, q->id);
            song_pl_t r = song_pl(s, t, i);
            if (q->row1[t] != SONG_RG_NONE) {    /* a copy's first half: its own span now */
                old[t] = r.r.row;
                r.r.row = q->row1[t]; r.r.off = q->off1[t];
            }
            r.len = q->at - q->start;
            song_rg_put(s, t, i, &r);
            song_pl_t right;
            memset(&right, 0, sizeof right);
            right.start = q->at; right.len = nw.len;
            right.r.off = q->off[t]; right.r.row = q->row[t]; right.r.id = nw.id;
            right.r.e.bk = r.r.e.bk;                 /* (a baked copy's halves: baked) */
            song_rg_insert(s, t, &right);
        }
        song_sr_put(s, &nw);
        break;
    }
    case SONG_UQ_ASSIGN:
        if (!(s->sr[k].flags & SONG_SR_UNIQUE)) return SONG_JOB_MOVED;
        for (int t = 0; t < SONG_TRACKS; t++)
            if (((q->want >> t) & 1u) && q->srow[t] == SONG_RG_NONE) {
                if (!song_track_fits(s, t, q->start, end)) return SONG_JOB_ROWS;
                const int e = song_split_err_m(inst, (uint8_t)(1u << t), q->start, end);
                if (e) return e;
            }
        for (int t = 0; t < SONG_TRACKS; t++) {
            if (!((q->want >> t) & 1u)) continue;
            const int i = song_rg_of(s, t, q->id);
            if (i >= 0) {
                song_rg_t r = s->rg[t][i];
                old[t] = r.row;
                r.row = q->row[t]; r.off = q->off[t];
                song_rg_set(s, t, i, &r);
            } else {
                song_pl_t r;
                (void)song_clear_range_track(inst, t, q->start, end);
                memset(&r, 0, sizeof r);
                r.start = q->start; r.len = q->len; r.r.off = q->off[t];
                r.r.row = q->row[t]; r.r.id = q->id;
                song_rg_insert(s, t, &r);
            }
        }
        break;
    case SONG_UQ_PASTE: {
        song_sr_t w;
        song_pl_t e[SONG_TRACKS];
        uint8_t yid = 0, wx = 0;
        int err = song_paste_err(inst, k, q->at, q->mode, q->cut);
        if (!err) err = song_paste_capture(s, q->id, q->start, q->len, &w, e);
        if (!err && q->xid && !song_uq_xsame(s)) err = SONG_JOB_MOVED;
        if (err) return err;
        if (q->xid) {                            /* the region it cuts into, in its parts first */
            wx = song_uq_sounding(inst, q->xid);
            song_uq_shape(inst, old, &yid);
        }
        song_paste_place(inst, &w, e, q->at, q->mode, q->cut, (w.flags & SONG_SR_UNIQUE) && !q->cut ? q->row : NULL);
        if (q->xid) song_uq_xafter(inst, wx, old, yid);
        return SONG_JOB_OK;
    }
    case SONG_UQ_EDIT: {
        uint8_t yid = 0;
        if (s->sr_n >= SONG_SR_MAX) return SONG_JOB_REGIONS;
        for (int t = 0; t < SONG_TRACKS; t++) if (((q->want >> t) & 1u) && s->rg_n[t] >= SONG_ROWS) return SONG_JOB_ROWS;
        if (q->ekind == SONG_UQE_INS && (uint64_t)song_reach(s, q->xa) + q->at > SONG_MAX_STEPS) return SONG_JOB_BARS;
        song_uq_shape(inst, old, &yid);
        /* a clear: as any song-wide clear, the regions cut with their
         * entries — X's parts end at xa and start at xb, so what it cuts is
         * the rest (a region across xa is trimmed to what is left of it) */
        if (q->ekind == SONG_UQE_CLR) song_sr_clear(inst, q->xa, q->xb);
        else if (q->ekind == SONG_UQE_INS) (void)song_shift(inst, -1, q->xa, (int64_t)q->at);
        else (void)song_shift(inst, -1, q->xa, -(int64_t)(q->xb - q->xa));
        song_uq_xafter(inst, was, old, yid);
        return SONG_JOB_OK;
    }
    default:
        return SONG_JOB_MOVED;
    }
    for (int t = 0; t < SONG_TRACKS; t++) if ((was >> t) & 1u) song_uq_relaunch(inst, t, q->op != SONG_UQ_ASSIGN);
    /* the copies they replaced go, once nothing plays them */
    for (int t = 0; t < SONG_TRACKS; t++) if (old[t] != SONG_RG_NONE) song_row_release(inst, t, old[t]);
    return SONG_JOB_OK;
}

/* The edit's last job: applied whole, or nothing; every row it held that no
 * region now uses goes; the edit answers. */
static void song_uq_swap(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_uq_t *q = &s->uq;
    int err = q->err;
    for (int t = 0; t < SONG_TRACKS && !err; t++)
        if (((q->want >> t) & 1u) && q->done[t] != q->need[t]) err = SONG_JOB_FULL;
    if (!err) err = song_uq_apply(inst);
    if (q->op == SONG_UQ_REC) {                  /* a recording's rows, and its answer */
        song_sq_unhold(inst);
        song_sq_done(s, err);
    }
    if (q->op == SONG_UQ_COMBINE)
        for (int t = 0; t < SONG_TRACKS; t++) {
            for (int k = 0; k < s->cnp[t]; k++) {
                const int h = s->cprow[t][k];
                if (!s->cbuilt[t][k] || !((s->hold[t] >> h) & 1u)) continue;
                song_unhold(inst, t, h);         /* (applied, a composite names it: song_track_rows has it, it stays) */
            }
            s->cnp[t] = 0;
        }
    for (int t = 0; t < SONG_TRACKS; t++) {
        const uint8_t rows[4] = { q->row[t], q->row1[t], q->stage[t], q->row2[t] };
        if (!((q->want >> t) & 1u)) continue;
        for (int x = 0; x < 4; x++) {
            const int h = rows[x];
            if (h == SONG_RG_NONE) continue;
            song_unhold(inst, t, h);
        }
    }
    memset(q, 0, sizeof *q);
    song_recur(inst);
    song_refuse(s, err);                         /* the edit's one answer */
}

/* Make unique: every track of the linked region at `pos` gets its own copy. */
static int song_uq_make(seq8_instance_t *inst, uint32_t pos) {
    song_t *s = &inst->song;
    const int k = song_sr_at(s, pos);
    song_uq_plan_t p[SONG_UQ_PLAN];
    int n = 0;
    if (k < 0 || (s->sr[k].flags & SONG_SR_UNIQUE)) return SONG_JOB_OK;
    if (s->uq.op) return SONG_JOB_QUEUE;
    /* only with the transport stopped (Josh, 2026-11-30), as Combine: the UI
     * offers it so; a request that arrives while it runs is refused */
    if (inst->playing || s->run == SONG_RUNNING) return SONG_JOB_PLAYING;
    const song_sr_t w = s->sr[k];
    if (song_uq_full(s, 1, 1)) return SONG_JOB_UFULL;
    const int h = song_shared_row(inst, w.tracks, 0, 0);
    if (h < 0) return SONG_JOB_NOROW;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((w.tracks >> t) & 1u)) continue;
        const int i = song_rg_of(s, t, w.id);
        const song_rg_t *r = &s->rg[t][i];
        p[n] = song_uq_p(t, SONG_RG_SLOT(r), w.start, w.len, r->off, h, 0, SONG_UQR_MAIN);
        song_uq_chain(inst, t, i, &p[n]);
        /* its entry: where the clip was launched — a link carried straight
         * on from the one before it (a split's or an insert's second half)
         * was entered where that chain began (an Audio clip's sample runs
         * from there) */
        int c = i;
        while (song_link_cont(inst, t, c)) c--;
        p[n].lch = (uint8_t)(c == i && !song_edge_cont(inst, t, i, NULL, NULL));
        if (inst->tracks[t].pad_mode == PAD_MODE_AUDIO) song_au_entry(inst, t, i, &p[n].off, &p[n].foff);
        else p[n].foff = s->rg[t][c].off;
        n++;
    }
    {
        const int e = song_uq_room(inst, p, n);
        if (e) return e;
    }
    song_uq_open(s, SONG_UQ_MAKE, &w);
    for (int t = 0; t < SONG_TRACKS; t++)
        if ((w.tracks >> t) & 1u) s->uq.lnk[t] = s->rg[t][song_rg_of(s, t, w.id)].lnk;
    song_uq_queue(inst, p, n);
    return SONG_ANS_NONE;
}

/* A linked region split at `cut` (Josh, 2026-12-03: Split here keeps links,
 * as Insert does): both halves link the same slots, the second carrying on
 * with the phase it had (each entry's offset), a region of its own with the
 * first's color. SONG_ANS_PASS: not every track of it is a link (the
 * caller's split makes copies instead); otherwise its answer, done or refused. */
static int song_link_split(seq8_instance_t *inst, int k, uint32_t cut) {
    song_t *s = &inst->song;
    const song_sr_t w = s->sr[k];
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((w.tracks >> t) & 1u)) continue;
        const int i = song_rg_of(s, t, w.id);
        if (i < 0 || !SONG_RG_LINKED(&s->rg[t][i])) return SONG_ANS_PASS;
    }
    if (s->sr_n >= SONG_SR_MAX) return SONG_JOB_REGIONS;
    for (int t = 0; t < SONG_TRACKS; t++)
        if (((w.tracks >> t) & 1u) && s->rg_n[t] >= SONG_ROWS) return SONG_JOB_ROWS;
    song_sr_t first = s->sr[k];
    song_sr_t add = song_sr_split(&first, cut, cut);
    song_sr_set(s, k, &first);
    add.id = song_sr_take_id(s);
    /* playing past the cut: a track on this region's link plays on into the
     * second half (the same slot, its phase where it is) — no relaunch */
    uint8_t on = 0;
    if (s->run == SONG_RUNNING && song_pos(inst) >= cut)
        for (int t = 0; t < SONG_TRACKS; t++) {
            if (!((w.tracks >> t) & 1u) || song_cur(s, t) == SONG_RG_NONE) continue;
            const int i = song_rg_of(s, t, w.id);
            const song_rg_t *r = &s->rg[t][i];
            if (s->cur_lnk[t] && s->cur_lnk[t] == r->lnk && s->cur_start[t] == song_st(s, t, i)) on |= (uint8_t)(1u << t);
        }
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((w.tracks >> t) & 1u)) continue;
        const int i = song_rg_of(s, t, w.id);
        if (song_st(s, t, i) < cut && song_rg_end(s, t, i) > cut) (void)song_split_at(inst, t, i, cut);
        if ((on >> t) & 1u) s->cur_start[t] = cut;
        for (int j = 0; j < s->rg_n[t]; j++)    /* the second halves join it */
            if (s->rg[t][j].id == w.id && song_st(s, t, j) >= cut) {
                song_rg_t r = s->rg[t][j];
                r.id = add.id;
                song_rg_set(s, t, j, &r);
            }
    }
    song_sr_put(s, &add);
    song_recur(inst);
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}

/* Split the region at `pos` there (on the beat: rounded down to one): the
 * first half stays as it was. A linked region's second half stays linked
 * (song_link_split); a unique region's is unique. Every copy is written out to its own part's span, as it played
 * there — a linked track's whole region first (its Iter counts from the
 * region's start), then its second half from that — so either half made
 * longer later repeats only what it held. */
static int song_uq_split(seq8_instance_t *inst, uint32_t pos) {
    song_t *s = &inst->song;
    const int k = song_sr_at(s, pos);
    song_uq_plan_t p[SONG_UQ_PLAN];
    int n = 0;
    if (k < 0) return SONG_JOB_OK;
    const song_sr_t w = s->sr[k];
    const uint32_t cut = pos - pos % 4u, end = w.start + w.len, d = cut - w.start;
    if (cut <= w.start || cut >= end) return SONG_JOB_OK;
    if (s->uq.op) return SONG_JOB_QUEUE;
    if (!(w.flags & SONG_SR_UNIQUE)) {
        const int r = song_link_split(inst, k, cut);
        if (r != SONG_ANS_PASS) return r;
    }
    if (song_uq_full(s, 1, 1)) return SONG_JOB_UFULL;
    if (s->sr_n >= SONG_SR_MAX) return SONG_JOB_REGIONS;
    for (int t = 0; t < SONG_TRACKS; t++)
        if (((w.tracks >> t) & 1u) && s->rg_n[t] >= SONG_ROWS) return SONG_JOB_ROWS;
    /* the rows: the second half's, a rewritten first half's, a stage's —
     * each one index across the tracks that need it */
    uint8_t m1 = 0, mst = 0;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((w.tracks >> t) & 1u)) continue;
        const song_rg_t *r = &s->rg[t][song_rg_of(s, t, w.id)];
        if (SONG_RG_LINKED(r)) { if (song_uq_unrolls(inst, t, SONG_RG_SLOT(r))) mst |= (uint8_t)(1u << t); }
        else if (song_uq_unrolls(inst, t, CLIP_HID0 + r->row) || song_comp(inst, t, r)) m1 |= (uint8_t)(1u << t);
    }
    const int h2 = song_shared_row(inst, w.tracks, 0, 0);
    const int h1 = m1 ? song_shared_row(inst, m1, 0, h2 >= 0 ? 1ull << h2 : 0) : SONG_RG_NONE;
    const int hs = mst ? song_shared_row(inst, mst, 0, (h2 >= 0 ? 1ull << h2 : 0) | (m1 && h1 >= 0 ? 1ull << h1 : 0)) : SONG_RG_NONE;
    if (h2 < 0 || h1 < 0 || hs < 0) return SONG_JOB_NOROW;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((w.tracks >> t) & 1u)) continue;
        const song_rg_t *r = &s->rg[t][song_rg_of(s, t, w.id)];
        if (SONG_RG_LINKED(r)) {
            if ((mst >> t) & 1u) {
                p[n] = song_uq_p(t, SONG_RG_SLOT(r), w.start, w.len, r->off, hs, 2, SONG_UQR_STAGE);
                song_uq_chain(inst, t, song_rg_of(s, t, w.id), &p[n]);
                p[n++].foff = r->off;
                p[n] = song_uq_p(t, CLIP_HID0 + hs, cut, end - cut, d, h2, 2, SONG_UQR_MAIN);
                p[n].staged = 1; p[n].ssrc = (uint8_t)SONG_RG_SLOT(r); p[n].soff = r->off; p[n].slen = w.len;
                n++;
            } else                               /* (Audio, or an empty clip: copied, its phase carried on) */
            {
                p[n] = song_uq_p(t, SONG_RG_SLOT(r), cut, end - cut, r->off + d, h2, 1, SONG_UQR_MAIN);
                p[n].foff = r->off;
                if (inst->tracks[t].pad_mode == PAD_MODE_AUDIO) {
                    song_au_entry(inst, t, song_rg_of(s, t, w.id), &p[n].off, &p[n].foff);
                    p[n].off += d;
                }
                n++;
            }
        } else if ((m1 >> t) & 1u) {
            const int md = song_comp(inst, t, r) ? 1 : 2;   /* (a composite: copied, its window) */
            p[n++] = song_uq_p(t, CLIP_HID0 + r->row, cut, end - cut, r->off + d, h2, md, SONG_UQR_MAIN);
            p[n++] = song_uq_p(t, CLIP_HID0 + r->row, w.start, d, r->off, h1, md, SONG_UQR_FIRST);
        } else
            p[n++] = song_uq_p(t, CLIP_HID0 + r->row, cut, end - cut, r->off + d, h2, 1, SONG_UQR_MAIN);
    }
    {
        const int e = song_uq_room(inst, p, n);
        if (e) return e;
    }
    song_uq_open(s, SONG_UQ_SPLIT, &w);
    s->uq.at = cut;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((w.tracks >> t) & 1u)) continue;
        const song_rg_t *r = &s->rg[t][song_rg_of(s, t, w.id)];
        s->uq.lnk[t] = r->lnk;
        s->uq.srow[t] = r->row;
    }
    song_uq_queue(inst, p, n);
    return SONG_ANS_NONE;
}

/* Session slots slot[t] of the tracks in `mask` into the unique region k:
 * each gets a copy, written out to the region's length as Make unique does
 * (the clip from its top at the region's start, looping to fill), and the
 * region stays unique. A track with no copy there takes the region's row
 * index; one replacing its copy takes another while the old one plays on
 * (with none free: refused, NOROW — its own row cannot be rewritten while
 * it may be playing). */
/* blank: tracks that get a fresh empty clip, no source (song_blank) */
static int song_uq_assign(seq8_instance_t *inst, int k, uint8_t mask, const int *slot, uint8_t fit, uint8_t blank) {
    song_t *s = &inst->song;
    const song_sr_t w = s->sr[k];
    song_uq_plan_t p[SONG_UQ_PLAN];
    int n = 0, hreg = -1, alt = -1;
    uint8_t clash = 0, fresh = 0;
    if (s->uq.op) return SONG_JOB_QUEUE;
    for (int t = 0; t < SONG_TRACKS && hreg < 0; t++) {
        const int i = ((w.tracks >> t) & 1u) ? song_rg_of(s, t, w.id) : -1;
        if (i >= 0 && !SONG_RG_LINKED(&s->rg[t][i])) hreg = s->rg[t][i].row;
    }
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((mask >> t) & 1u)) continue;
        if (song_rg_of(s, t, w.id) < 0) fresh |= (uint8_t)(1u << t);
        if (hreg < 0 || ((song_track_busy(s, t) >> hreg) & 1u)) clash |= (uint8_t)(1u << t);
    }
    if (clash && song_uq_full(s, 0, 1)) return SONG_JOB_UFULL;   /* (another row index) */
    if (clash && (alt = song_shared_row(inst, clash, 0, 0)) < 0) return SONG_JOB_NOROW;
    for (int t = 0; t < SONG_TRACKS; t++)
        if (((fresh >> t) & 1u) && (s->rg_n[t] >= SONG_ROWS || !song_track_fits(s, t, w.start, w.start + w.len))) return SONG_JOB_ROWS;
    if (fresh) {
        const int e = song_split_err_m(inst, fresh, w.start, w.start + w.len);
        if (e) return e;
    }
    for (int t = 0; t < SONG_TRACKS; t++)
        if ((mask >> t) & 1u) {
            const int row = ((clash >> t) & 1u) ? alt : hreg, b = (blank >> t) & 1u;
            /* (a blank one costs what its row's fresh clip does) */
            p[n] = song_uq_p(t, b ? CLIP_HID0 + row : slot[t], w.start, w.len, 0, row, b ? 1 : 0, SONG_UQR_MAIN);
            p[n].fit = (uint8_t)((fit >> t) & 1u);
            p[n++].blank = (uint8_t)b;
        }
    {
        const int e = song_uq_room(inst, p, n);
        if (e) return e;
    }
    song_uq_open(s, SONG_UQ_ASSIGN, &w);
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((mask >> t) & 1u)) continue;
        const int i = song_rg_of(s, t, w.id);
        if (i >= 0) s->uq.srow[t] = s->rg[t][i].row;
    }
    song_uq_queue(inst, p, n);
    return SONG_ANS_NONE;
}
