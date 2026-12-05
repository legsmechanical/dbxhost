/* seq8_song.c — Song mode v2: a timeline of regions per track (seq8_song.h has
 * the model), their verbs, playback, readback and their part of the state file.
 * Part of the seq8.c single translation unit; never compiled on its own.
 *
 * Everything here runs on the SPI thread except song_parse (the load path) and
 * song_serialize (a save). No allocation, no file I/O, no logging. */

static void song_pa_rest(seq8_instance_t *inst, song_pa_lane_t *l);
static int  song_pa_has_data(const song_t *s);
static void song_pa_play(seq8_instance_t *inst, uint32_t pos);
static void song_pa_rest_check(seq8_instance_t *inst);
static void song_pa_serialize(const seq8_instance_t *inst, FILE *fp);
static void song_pa_shift(seq8_instance_t *inst, uint32_t at, int64_t by);
static void song_recur(seq8_instance_t *inst);
static void song_release_tracks(seq8_instance_t *inst);
static void song_ed_focus(seq8_instance_t *inst);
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
/* Is the transport running (the song, or the clips)? */
static int song_playing(const seq8_instance_t *inst) {
    return inst->playing || inst->song.run == SONG_RUNNING;
}

/* ---- the store: the only writers of the saved region tables ---------------
 *
 * rg[][], rg_n[], sr[] and sr_n are written only by the functions in this
 * section, and every one of them that changes them moves song_t.gen. So if
 * gen did not move, the tables did not change: what lets the undo layer
 * leave the tables unhashed while gen stands still (song_ud_same). Under the
 * tests, song_gen_verify proves it wherever gen is read. Elsewhere the
 * tables are only read; an entry is edited by writing it whole
 * (song_rg_set / song_rg_put / song_sr_set).
 *
 * THE SPANS: a region's start and length are its song-wide region's, and
 * only there: an entry reads them through its id (song_sp, by song_t.sri,
 * the index the functions here keep). An edit writes an entry placed
 * (song_pl_t: its span with it); when that span is not its region's yet —
 * the edit moves the entry before the region, or the region before the
 * entry — the store holds the entry's span apart (song_t.dt) until the two
 * meet again, so every read inside the edit sees what it always saw. Every
 * reconcile ends it (an entry its region does not match goes, as ever):
 * at rest every span is read from the regions. */
static void song_cur_lose(song_t *s, int t);
static int  song_sr_after(const song_t *s, uint32_t pos);
static void song_gen_bump(song_t *s) { s->gen++; }

/* THE span entry i of track t plays: its region's, or the one held apart for
 * it inside an edit. Bounded (a region index out of range reads as none):
 * the save worker reads it against a live song. */
static inline song_span_t song_sp(const song_t *s, int t, int i) {
    if (__builtin_expect((s->dt_m[t] >> (i & 63)) & 1u, 0)) return s->dt[t][i & 63];
    const unsigned k = s->sri[s->rg[t][i].id];
    song_span_t p = { 0, 0 };
    if (k - 1u < SONG_SR_MAX) { p.start = s->sr[k - 1].start; p.len = s->sr[k - 1].len; }
    return p;
}
static inline uint32_t song_st(const song_t *s, int t, int i) { return song_sp(s, t, i).start; }
static inline uint32_t song_ln(const song_t *s, int t, int i) { return song_sp(s, t, i).len; }
static inline uint32_t song_rg_end(const song_t *s, int t, int i) {
    const song_span_t p = song_sp(s, t, i);
    return p.start + p.len;
}
/* Entry i of track t placed: its span and the entry. */
static inline song_pl_t song_pl(const song_t *s, int t, int i) {
    song_pl_t p;
    const song_span_t q = song_sp(s, t, i);
    p.start = q.start;
    p.len = q.len;
    p.r = s->rg[t][i];
    return p;
}

/* Entry i of track t plays [start, start + len): from its region when that
 * is the region's span, else held apart until it is. */
static void song_dt_hold(song_t *s, int t, int i, uint32_t start, uint32_t len) {
    const unsigned k = s->sri[s->rg[t][i].id];
    if (k && s->sr[k - 1].start == start && s->sr[k - 1].len == len) { s->dt_m[t] &= ~(1ull << i); return; }
    s->dt[t][i].start = start;
    s->dt[t][i].len = len;
    s->dt_m[t] |= 1ull << i;
}
/* Before the regions with ids a and b change: each entry of theirs keeps the
 * span it plays now (an entry moves only when it is written)... */
static void song_dt_pin(song_t *s, uint8_t a, uint8_t b) {
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int i = 0; i < s->rg_n[t]; i++) {
            const uint8_t id = s->rg[t][i].id;
            if ((id != a && id != b) || ((s->dt_m[t] >> i) & 1u)) continue;
            s->dt[t][i] = song_sp(s, t, i);
            s->dt_m[t] |= 1ull << i;
        }
}
/* ...and after: each of theirs its region now matches reads it from there. */
static void song_dt_settle(song_t *s, uint8_t a, uint8_t b) {
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int i = 0; i < s->rg_n[t]; i++) {
            const uint8_t id = s->rg[t][i].id;
            if ((id == a || id == b) && ((s->dt_m[t] >> i) & 1u)) song_dt_hold(s, t, i, s->dt[t][i].start, s->dt[t][i].len);
        }
}
/* The region index (song_t.sri): the first region with each id. */
static void song_sri_build(song_t *s) {
    memset(s->sri, 0, sizeof s->sri);
    for (int k = s->sr_n - 1; k >= 0; k--) s->sri[s->sr[k].id] = (uint8_t)(k + 1);
}
/* Track t's entry index (song_t.rgx): its first entry with each id. */
static void song_rgx_build(song_t *s, int t) {
    memset(s->rgx[t], 0, sizeof s->rgx[t]);
    for (int i = s->rg_n[t] - 1; i >= 0; i--) s->rgx[t][s->rg[t][i].id] = (uint8_t)(i + 1);
}
/* Both indexes from the tables as they stand (a restore, a test's fixture). */
static void song_store_index(song_t *s) {
    song_sri_build(s);
    for (int t = 0; t < SONG_TRACKS; t++) song_rgx_build(s, t);
}
/* THE region track t plays: its entry's index, looked up by the region's id
 * (song_t.cur_id), or SONG_RG_NONE. */
static inline int song_cur(const song_t *s, int t) {
    const unsigned x = s->cur_id[t] ? s->rgx[t][s->cur_id[t]] : 0u;
    return x ? (int)x - 1 : SONG_RG_NONE;
}
/* ...becomes entry i's region (-1: none). */
static inline void song_cur_to(song_t *s, int t, int i) {
    s->cur_id[t] = i < 0 ? 0 : s->rg[t][i].id;
}
/* Entry i of track t takes id `id` (it had `was`): the region playing
 * follows it when it is that entry, and the entry index is kept. */
static void song_rg_idmoved(song_t *s, int t, int i, uint8_t was, uint8_t id, int cur) {
    if (id == was) return;
    if (cur == i) s->cur_id[t] = id;
    song_rgx_build(s, t);
}
/* Bit i of m opened up for an insert at i / closed for a removal at i. */
static uint64_t song_bit_ins(uint64_t m, int i) {
    const uint64_t lo = m & ((1ull << i) - 1);
    return i >= 63 ? lo : lo | (m >> i) << (i + 1);
}
static uint64_t song_bit_del(uint64_t m, int i) {
    const uint64_t lo = m & ((1ull << i) - 1);
    return i >= 63 ? lo : lo | (m >> (i + 1)) << i;
}

/* Entry i of track t becomes *v, where it is and on the span it plays (the
 * caller keeps the order). Unchanged (compared byte for byte, padding too: a
 * difference there only costs a move of gen for nothing), gen stands. */
static void song_rg_set(song_t *s, int t, int i, const song_rg_t *v) {
    if (!memcmp(&s->rg[t][i], v, sizeof *v)) return;
    const song_span_t p = song_sp(s, t, i);
    const uint8_t was = s->rg[t][i].id;
    const int cur = song_cur(s, t);
    s->rg[t][i] = *v;
    song_dt_hold(s, t, i, p.start, p.len);
    song_rg_idmoved(s, t, i, was, v->id, cur);
    song_gen_bump(s);
}
/* ...placed: *p, its span with it. */
static void song_rg_put(song_t *s, int t, int i, const song_pl_t *p) {
    const song_span_t o = song_sp(s, t, i);
    if (o.start == p->start && o.len == p->len && !memcmp(&s->rg[t][i], &p->r, sizeof p->r)) return;
    const uint8_t was = s->rg[t][i].id;
    const int cur = song_cur(s, t);
    s->rg[t][i] = p->r;
    song_dt_hold(s, t, i, p->start, p->len);
    song_rg_idmoved(s, t, i, was, p->r.id, cur);
    song_gen_bump(s);
}
/* A region of track t into the sorted store (the caller has made room). */
static int song_rg_insert(song_t *s, int t, const song_pl_t *p) {
    int i = 0;
    if (s->rg_n[t] >= SONG_ROWS) return -1;
    while (i < s->rg_n[t] && song_st(s, t, i) < p->start) i++;
    memmove(&s->rg[t][i + 1], &s->rg[t][i], (size_t)(s->rg_n[t] - i) * sizeof(song_rg_t));
    memmove(&s->dt[t][i + 1], &s->dt[t][i], (size_t)(s->rg_n[t] - i) * sizeof(song_span_t));
    s->dt_m[t] = song_bit_ins(s->dt_m[t], i);
    s->rg[t][i] = p->r;
    s->rg_n[t]++;
    song_dt_hold(s, t, i, p->start, p->len);
    song_rgx_build(s, t);                       /* (the region playing is found by its id: nothing to move) */
    song_gen_bump(s);
    return i;
}
static void song_rg_remove(seq8_instance_t *inst, int t, int i, int release) {
    song_t *s = &inst->song;
    const int row = s->rg[t][i].row;
    const int linked = SONG_RG_LINKED(&s->rg[t][i]);    /* a link owns no row: nothing to let go */
    const int lose = song_cur(s, t) == i;                /* the entry the track plays */
    memmove(&s->rg[t][i], &s->rg[t][i + 1], (size_t)(s->rg_n[t] - i - 1) * sizeof(song_rg_t));
    memmove(&s->dt[t][i], &s->dt[t][i + 1], (size_t)(s->rg_n[t] - i - 1) * sizeof(song_span_t));
    s->dt_m[t] = song_bit_del(s->dt_m[t], i);
    s->rg_n[t]--;
    song_rgx_build(s, t);
    song_gen_bump(s);
    if (lose) song_cur_lose(s, t);
    if (release && !linked) song_row_release(inst, t, row);
}
/* Song-wide region k becomes *w, where it is (as song_rg_set). */
static void song_sr_set(song_t *s, int k, const song_sr_t *w) {
    if (!memcmp(&s->sr[k], w, sizeof *w)) return;
    const uint8_t a = s->sr[k].id, b = w->id;
    const int moves = s->sr[k].start != w->start || s->sr[k].len != w->len || a != b;
    if (moves) song_dt_pin(s, a, b);
    s->sr[k] = *w;
    if (moves) { song_sri_build(s); song_dt_settle(s, a, b); }
    song_gen_bump(s);
}
/* A song-wide region into the sorted table (the caller has made room). */
static void song_sr_put(song_t *s, const song_sr_t *w) {
    const int k = song_sr_after(s, w->start);
    song_dt_pin(s, w->id, w->id);
    memmove(&s->sr[k + 1], &s->sr[k], (size_t)(s->sr_n - k) * sizeof(song_sr_t));
    s->sr[k] = *w;
    s->sr_n++;
    song_sri_build(s);
    song_dt_settle(s, w->id, w->id);
    song_gen_bump(s);
}
static void song_sr_remove(song_t *s, int k) {
    const uint8_t id = s->sr[k].id;
    song_dt_pin(s, id, id);
    memmove(&s->sr[k], &s->sr[k + 1], (size_t)(s->sr_n - k - 1) * sizeof(song_sr_t));
    s->sr_n--;
    memset(&s->sr[s->sr_n], 0, sizeof s->sr[0]);
    song_sri_build(s);
    song_dt_settle(s, id, id);
    song_gen_bump(s);
}
/* The whole tables back from an undo step (song_ud_apply): taken at rest,
 * every entry on its region. */
static void song_store_restore(song_t *s, const song_ud_t *u) {
    memcpy(s->rg, u->rg, sizeof s->rg); memcpy(s->rg_n, u->rg_n, sizeof s->rg_n);
    memcpy(s->sr, u->sr, sizeof s->sr); s->sr_n = u->sr_n;
    memset(s->dt_m, 0, sizeof s->dt_m);
    song_store_index(s);                         /* (the region playing: found again by song_recur) */
    song_gen_bump(s);
}
/* (song_reset clears the whole song_t, the tables with it: it carries gen
 * across and moves it, as it carries rev.) */

/* Under the tests: every field of every entry in use, hashed (the derived
 * ones too, and more than the undo hash reads), checked against the last look
 * whenever gen has not moved since it. A write that went around the store
 * stops the run here. */
#ifdef SEQ8_TESTING
static uint32_t song_store_hash_all(const song_t *s) {
    uint32_t h = SONG_FNV_SEED;
    for (int t = 0; t < SONG_TRACKS; t++) {
        h = song_fnv1a(h, s->rg_n[t]);
        for (int i = 0; i < s->rg_n[t] && i < SONG_ROWS; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const song_span_t p = song_sp(s, t, i);
            h = song_fnv1a(h, p.start); h = song_fnv1a(h, p.len); h = song_fnv1a(h, r->off);
            h = song_fnv1a(h, (uint32_t)r->row | (uint32_t)r->lnk << 8 | (uint32_t)r->id << 16 | (uint32_t)r->e.cin << 24);
            h = song_fnv1a(h, (uint32_t)r->e.cout | (uint32_t)r->e.cat << 8 | (uint32_t)r->e.bk << 16);
            h = song_fnv1a(h, r->e.cq); h = song_fnv1a(h, r->e.ca); h = song_fnv1a(h, r->e.cb);
            h = song_fnv1a(h, r->e.ce); h = song_fnv1a(h, r->e.c0);
        }
    }
    h = song_fnv1a(h, s->sr_n);
    for (int k = 0; k < s->sr_n && k < SONG_SR_MAX; k++) {
        const song_sr_t *w = &s->sr[k];
        h = song_fnv1a(h, w->start); h = song_fnv1a(h, w->len);
        h = song_fnv1a(h, (uint32_t)w->id | (uint32_t)w->flags << 8 | (uint32_t)w->tracks << 16 | (uint32_t)w->color << 24);
        for (int t = 0; t < SONG_TRACKS; t++) h = song_fnv1a(h, w->lnk[t]);
    }
    return h;
}
static void song_gen_verify(song_t *s, const char *where) {
    const uint32_t h = song_store_hash_all(s);
    if (s->tv_ok && s->tv_gen == s->gen && s->tv_hash != h) {
        fprintf(stderr, "SONG_GEN: the region tables changed with gen unmoved (%u), seen at %s\n", (unsigned)s->gen, where);
        abort();
    }
    s->tv_gen = s->gen; s->tv_hash = h; s->tv_ok = 1;
}
#define SONG_GEN_VERIFY(s, where) song_gen_verify((s), (where))
#else
#define SONG_GEN_VERIFY(s, where) ((void)0)
#endif

/* ---- composites: an Audio track's combined region --------------------------
 *
 * A combined region's clip on an Audio track is a COMPOSITE (au_clip_t
 * npart): the regions it was made of stay what plays — each a PART, a hidden
 * row of the track played from its own place — and between them silence. The
 * song plays the part under the playhead as a region of its own (song_view),
 * so each sounds exactly as its region did, its sample carried on where two
 * parts meet; made longer the composite repeats its span, as any copy does;
 * cut, each piece keeps only the parts in it (song_comp_window). */
static const au_clip_t *song_comp(const seq8_instance_t *inst, int t, const song_rg_t *r) {
    if (SONG_RG_LINKED(r) || r->row >= SONG_ROWS || inst->tracks[t].pad_mode != PAD_MODE_AUDIO) return NULL;
    const au_clip_t *a = &inst->au_store[t][CLIP_HID0 + r->row];
    return a->npart && a->pspan ? a : NULL;
}
/* What entry i of track t plays at step pos: the entry itself, or — a
 * composite — its part there as a region of its own (start, length, offset,
 * row). 0: silence, between two parts. */
static int song_view(const seq8_instance_t *inst, int t, int i, uint32_t pos, song_pl_t *v) {
    const song_rg_t *r = &inst->song.rg[t][i];
    const au_clip_t *a = song_comp(inst, t, r);
    *v = song_pl(&inst->song, t, i);
    if (!a) return 1;
    const uint32_t S = v->start, e = v->start + v->len;
    const uint32_t loc = (pos - S + r->off) % a->pspan;
    for (int k = 0; k < a->npart; k++) {
        if (loc < a->pst[k] || loc >= a->pst[k] + a->pln[k]) continue;
        const uint32_t in = loc - a->pst[k];
        v->start = pos - in;
        v->len = (pos + (a->pln[k] - in) < e ? pos + (a->pln[k] - in) : e) - v->start;
        v->r.off = a->poff[k]; v->r.row = a->prow[k]; v->r.lnk = 0;
        return 1;
    }
    return 0;
}
/* Has the part under the playhead changed (entry i at pos) since track t was
 * placed? Only a composite has parts. */
static int song_part_moved(const seq8_instance_t *inst, int t, int i, uint32_t pos) {
    const song_t *s = &inst->song;
    if (i < 0 || i >= s->rg_n[t] || !song_comp(inst, t, &s->rg[t][i])) return 0;
    song_pl_t v;
    if (!song_view(inst, t, i, pos, &v)) return s->cur_row[t] != SONG_RG_GAP;
    return s->cur_row[t] != v.r.row || s->cur_start[t] != v.start;
}
/* Composite a's parts over its window [o, o + L) of its loop, placed from
 * `base` steps: appended to the part arrays (n of them, at most max). -1:
 * more parts than that. */
static int song_comp_window(const au_clip_t *a, uint32_t o, uint32_t L, uint32_t base, uint8_t *row,
                            uint32_t *pst, uint32_t *pln, uint32_t *poff, int *n, int max) {
    uint32_t x = o % a->pspan, done = 0;
    while (done < L) {
        int k = -1;
        uint32_t nx = a->pspan, step;
        for (int q = 0; q < a->npart && k < 0; q++) {
            if (x >= a->pst[q] && x < a->pst[q] + a->pln[q]) k = q;
            else if (a->pst[q] > x && a->pst[q] < nx) nx = a->pst[q];
        }
        if (k >= 0) {
            step = a->pst[k] + a->pln[k] - x;
            if (step > L - done) step = L - done;
            if (*n >= max) return -1;
            row[*n] = a->prow[k]; pst[*n] = base + done; pln[*n] = step; poff[*n] = a->poff[k] + (x - a->pst[k]);
            (*n)++;
        } else {
            step = nx - x;                         /* silence to the next part (or the loop's end) */
            if (step > L - done) step = L - done;
        }
        done += step;
        x += step;
        if (x >= a->pspan) x = 0;
    }
    return 0;
}
/* Every composite's parts, track by track, into song_t.prows; a row no
 * composite names any more, and no region uses or edit holds, goes. Runs
 * with every song change (song_changed). */
static void song_parts_sync(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    for (int t = 0; t < SONG_TRACKS; t++) {
        uint64_t m = 0;
        for (int i = 0; i < s->rg_n[t]; i++) {
            const au_clip_t *a = song_comp(inst, t, &s->rg[t][i]);
            for (int k = 0; a && k < a->npart; k++) m |= 1ull << (a->prow[k] & (SONG_ROWS - 1));
        }
        const uint64_t gone = s->prows[t] & ~m;
        __atomic_store_n(&s->prows[t], m, __ATOMIC_RELAXED);
        for (int h = 0; gone && h < SONG_ROWS; h++)
            if (((gone >> h) & 1u) && !((song_track_busy(s, t) >> h) & 1u))
                song_row_release(inst, t, h);
    }
}

static void follow_request_start(seq8_instance_t *inst, uint8_t kind);
static void follow_request_stop(seq8_instance_t *inst);
static void transport_restart(seq8_instance_t *inst);
static void track_launch_at(seq8_instance_t *inst, int t, int clip, uint32_t elapsed);

/* A number of at most 9 digits; -1 for none, or for a longer one (all its
 * digits read: never split in two). */
static int song_parse_num(const char **pp) {
    int v = 0, n = 0;
    const char *p = *pp;
    while (*p >= '0' && *p <= '9') { if (n < 9) v = v * 10 + (*p - '0'); p++; n++; }
    *pp = p;
    return n && n <= 9 ? v : -1;
}

/* THE parse loop of a saved song's fields: n numbers joined by ':' into v.
 * 1 when all n were read (the pointer past the last); 0 at the first
 * missing number or separator (the pointer somewhere in the field: the
 * caller stops reading). */
static int song_parse_fields(const char **pp, int *v, int n) {
    const char *p = *pp;
    int k;
    for (k = 0; k < n; k++) {
        v[k] = song_parse_num(&p);
        if (v[k] < 0) break;
        if (k < n - 1 && *p++ != ':') { k = -1; break; }
    }
    *pp = p;
    return k == n;
}
/* One more number after `sep`: -1 when the separator is not there (nothing
 * read), or the number is not (song_parse_num). */
static int song_parse_next(const char **pp, char sep) {
    if (**pp != sep) return -1;
    (*pp)++;
    return song_parse_num(pp);
}

/* "a b c …" → up to n numbers; -1 for each missing one. Returns how many.
 * "-1" alone is -1 (every track); any other minus ("-12"), or a number too
 * long to read, makes the whole value malformed: every field -2, which no
 * verb takes for a position, so the edit does nothing. */
static int song_nums(const char *p, int *out, int n) {
    int k = 0;
    for (int i = 0; i < n; i++) out[i] = -1;
    while (k < n) {
        while (*p == ' ') p++;
        if (*p == '-') {
            if (p[1] == '1' && !(p[2] >= '0' && p[2] <= '9')) { out[k++] = -1; p += 2; continue; }
            goto bad;
        }
        if (*p < '0' || *p > '9') break;
        const int v = song_parse_num(&p);
        if (v < 0) goto bad;
        out[k++] = v;
    }
    return k;
bad:
    for (int i = 0; i < n; i++) out[i] = -2;
    return 0;
}

/* ---- song-wide regions: keeping the table and the per-track store true -- */

static uint8_t song_sr_new_id(const song_t *s);

/* THE region split, for a song-wide region: w's part from b to its end, a
 * copy of w (id, flags, color and all: a new region's caller gives it its own
 * id). An entry's is song_rg_from. */
static song_sr_t song_sr_from(const song_sr_t *w, uint32_t b) {
    song_sr_t x = *w;
    x.start = b;
    x.len = w->start + w->len - b;
    return x;
}
/* w split: it keeps [start, a), and its part from b is returned (song_sr_from).
 * a == b cuts it in two; a < b leaves the gap between out of both. */
static song_sr_t song_sr_split(song_sr_t *w, uint32_t a, uint32_t b) {
    const song_sr_t x = song_sr_from(w, b);
    w->len = a - w->start;
    return x;
}
/* ...and the second part made a region of its own (id): every track's entry
 * of region `old` starting at `start` (its second half) joins it. */
static void song_sr_rejoin(song_t *s, uint8_t old, uint32_t start, uint8_t id) {
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int i = 0; i < s->rg_n[t]; i++)
            if (s->rg[t][i].id == old && song_st(s, t, i) == start) {
                song_rg_t r = s->rg[t][i];
                r.id = id;
                song_rg_set(s, t, i, &r);
            }
}

/* An invariant of the song store. Under the tests a broken one stops the
 * run; on the device it costs nothing (the caller repairs what it can). */
#ifdef SEQ8_TESTING
#define SONG_ASSERT(c, ...) do { if (!(c)) { fprintf(stderr, "SONG_ASSERT: " __VA_ARGS__); fputc('\n', stderr); abort(); } } while (0)
#else
#define SONG_ASSERT(c, ...) ((void)0)
#endif

/* Each region's tracks and links, from its entries; one left with no entry
 * goes. Every entry belongs to a region: same start and length, the kind the
 * region says, one entry per track. After an edit (song_changed) that always
 * holds — every edit keeps it — and is asserted; an entry a loaded file gives
 * that joins none (load: the file cut short or made by hand) is removed.
 * No allocation; bounded by the store's size. */
static void song_sr_reconcile(seq8_instance_t *inst, int load) {
    song_t *s = &inst->song;
    uint8_t idx[256];
    /* each region's tracks and links as its entries give them, written to
     * the table only where they differ (song_sr_set: the same values leave
     * gen where it is) */
    uint8_t tracks[SONG_SR_MAX], lnk[SONG_SR_MAX][SONG_TRACKS];
    memset(idx, 0xFF, sizeof idx);
    for (int k = 0; k < s->sr_n; k++) {
        idx[s->sr[k].id] = (uint8_t)k;
        tracks[k] = 0;
        memset(lnk[k], 0, sizeof lnk[k]);
    }
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int i = 0; i < s->rg_n[t]; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const song_span_t p = song_sp(s, t, i);
            const int k = r->id ? idx[r->id] : 0xFF;
            const song_sr_t *w = k == 0xFF ? NULL : &s->sr[k];
 /* (an offset is the entry's own: a split's second half carries its phase) */
            const int ok = w && !((tracks[k] >> t) & 1u) && p.start == w->start && p.len == w->len
                           && ((w->flags & SONG_SR_UNIQUE) ? !SONG_RG_LINKED(r) : SONG_RG_LINKED(r));
            if (!ok) {
                SONG_ASSERT(load, "track %d entry %d (start %u len %u id %u) joins no region", t, i,
                            (unsigned)p.start, (unsigned)p.len, (unsigned)r->id);
                song_rg_remove(inst, t, i, !load);
                i--;
                continue;
            }
            tracks[k] |= (uint8_t)(1u << t);
            lnk[k][t] = r->lnk;
        }
    /* every entry left is on its region: none is held apart any more */
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int i = 0; s->dt_m[t] && i < s->rg_n[t]; i++)
            if ((s->dt_m[t] >> i) & 1u) song_dt_hold(s, t, i, s->dt[t][i].start, s->dt[t][i].len);
    for (int k = 0; k < s->sr_n; k++) {
        song_sr_t w = s->sr[k];
        w.tracks = tracks[k];
        memcpy(w.lnk, lnk[k], sizeof w.lnk);
        song_sr_set(s, k, &w);
    }
    for (int k = s->sr_n - 1; k >= 0; k--)   /* (a kept one stays empty: song_new — but not with no steps) */
        if (!s->sr[k].tracks && (!(s->sr[k].flags & SONG_SR_KEEP) || !s->sr[k].len)) song_sr_remove(s, k);
}
/* A kept region (song_new) does not go by losing its entries: a song-wide
 * clear of [a, b) cuts it as an overwrite cuts any region — inside it goes
 * (its entries are cleared with the range); one with no track across an edge
 * is cut, and across the whole range splits in two (one with tracks there is
 * cut by the clear itself, its copies' rows with it). */
static void song_sr_cut_kept(song_t *s, uint32_t a, uint32_t b) {
    for (int k = s->sr_n - 1; k >= 0; k--) {
        song_sr_t w = s->sr[k];
        if (!(w.flags & SONG_SR_KEEP)) continue;
        const uint32_t e = w.start + w.len;
        if (e <= a || w.start >= b) continue;
        if (w.start >= a && e <= b) { song_sr_remove(s, k); continue; }
        if (w.tracks) continue;
        if (w.start < a && e > b) {
            if (s->sr_n >= SONG_SR_MAX) { w.len = a - w.start; song_sr_set(s, k, &w); continue; }   /* (no room: the first part) */
            song_sr_t add = song_sr_split(&w, a, b);
            song_sr_set(s, k, &w);
            add.id = song_sr_new_id(s);
            song_sr_put(s, &add);
            continue;
        }
        if (w.start < a) w.len = a - w.start;
        else w = song_sr_from(&w, b);
        song_sr_set(s, k, &w);
    }
}

static void song_changed(seq8_instance_t *inst) {
    song_sr_reconcile(inst, 0);
    song_parts_sync(inst);
    inst->song.rev++;
    inst->state_dirty = 1;
    rui_touch(inst);
}

/* ---- regions: content and rows ---------------------------------------- */

/* How long a clip slot's content lasts, in master ticks (its loop window; a
 * drum clip's longest lane). */
static uint32_t song_content_ticks(const seq8_track_t *tr, int c) {
    const clip_t *cl = &tr->clips[c];
    uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    uint32_t best = (uint32_t)cl->length * tps;
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[c]) {
        best = 0;
        for (int l = 0; l < DRUM_LANES; l++) {
            const clip_t *lc = &dl_r(tr->drum_clips[c], l)->clip;
            uint32_t lt = lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP;
            uint32_t w = (uint32_t)lc->length * lt;
            if (w > best) best = w;
        }
    }
    return best ? best : (uint32_t)SEQ_STEPS_DEFAULT * TICKS_PER_STEP;
}

/* The same, in master steps, rounded up. */
static uint32_t song_content_steps(const seq8_track_t *tr, int c) {
    return (song_content_ticks(tr, c) + TICKS_PER_STEP - 1) / TICKS_PER_STEP;
}

/* Does a Session clip hold anything worth copying into the song? */
static int song_slot_has_content(const seq8_instance_t *inst, int t, int c) {
    const seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode == PAD_MODE_AUDIO) return au_slot((seq8_instance_t *)inst, t, c)->name[0] != 0;
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[c]) {
        for (int l = 0; l < DRUM_LANES; l++)
            if (dl_owned(tr->drum_clips[c], l) && dl_r(tr->drum_clips[c], l)->clip.note_count) return 1;
        return 0;
    }
    return tr->clips[c].note_count > 0 || tr->clips[c].active;
}

/* A drum row's lanes go back on the free stack: the blocks are never freed,
 * because the save worker may be reading one. */
static void song_dc_release(seq8_instance_t *inst, drum_clip_t *dc) {
    for (int l = 0; l < DRUM_LANES; l++) {
        drum_lane_t *dl;
        lane_blk_t *b;
        if (!dl_owned(dc, l)) continue;
        dl = dc->lane_p[l];
        lane_release(inst, dl);                /* a grown lane's block goes back first */
        dc->real_mask &= ~(1u << l);
        __atomic_store_n(&dc->lane_p[l], &g_drum_empty[l], __ATOMIC_RELEASE);
        b = lane_blk_of(dl);
        b->free_next = inst->lane_free;
        inst->lane_free = b;
    }
}

/* A clip Undo / Redo step that names clip c of track t (a region's copy)
 * goes when that copy is let go: the row no longer belongs to the region the
 * step was taken in, and the next region to take it must never have its copy
 * overwritten by another region's notes (Clear Song, any edit that
 * frees the row). Undo then answers "none", as for any step it cannot put
 * back. */
static void song_clip_undo_forget(seq8_instance_t *inst, int t, int c) {
    for (int i = 0; inst->undo_valid && i < (int)inst->undo_clip_count; i++)
        if (inst->undo_clip_tracks[i] == t && inst->undo_clip_indices[i] == c) inst->undo_valid = 0;
    for (int i = 0; inst->redo_valid && i < (int)inst->redo_clip_count; i++)
        if (inst->redo_clip_tracks[i] == t && inst->redo_clip_indices[i] == c) inst->redo_valid = 0;
    if (inst->drum_undo_valid && inst->drum_undo_track == t && inst->drum_undo_clip == c) inst->drum_undo_valid = 0;
    if (inst->drum_redo_valid && inst->drum_redo_track == t && inst->drum_redo_clip == c) inst->drum_redo_valid = 0;
}

/* Track t's row h back to an empty clip; what played it stops. */
static void song_row_release(seq8_instance_t *inst, int t, int h) {
    const int c = CLIP_HID0 + h;
    seq8_track_t *tr = &inst->tracks[t];
    if ((inst->song.prows[t] >> h) & 1u) return;   /* a composite's part: kept while one names it */
    const int keep = inst->cv[t].run;            /* converting: let go once a job ends after it (song_rel_after) */
    if (tr->active_clip == c) {
        song_carry_silence(inst, tr);
        silence_track_notes_v2(inst, tr);
        tr->clip_playing = 0;
        tr->will_relaunch = 0;
        tr->active_clip = 0;
    }
    if (tr->queued_clip == c) tr->queued_clip = -1;
    if (keep) {
        inst->song.hold[t] |= 1ull << h;
        inst->song.rel_after[t] |= 1ull << h;
        return;
    }
    if ((inst->song.ukeep[t] >> h) & 1u) return;   /* an undo step names it: stopped, its notes kept */
    song_clip_undo_forget(inst, t, c);
    pa_clear_track_clip(inst, t, c);
    clip_release_request(inst, t, c);            /* a grown region's block goes back */
    if (tr->drum_clips[c]) { song_dc_release(inst, tr->drum_clips[c]); drum_lanes_init(inst, tr->drum_clips[c]); }
    clip_init(&tr->clips[c]);
    at_clear(tr, c);
    au_clip_reset(inst, t, c);
}

/* A row in RAM that track t's regions do not use; -1: the feeder has not got
 * there yet. Rows waiting in the job queue count as used. */
static int song_free_row(const seq8_instance_t *inst, int t, uint64_t also) {
    const song_t *s = &inst->song;
    const uint64_t free_rows = __atomic_load_n(&inst->hid_locked, __ATOMIC_ACQUIRE)
                               & ~song_track_busy(s, t) & ~also;
    for (int h = 0; h < SONG_ROWS; h++) if ((free_rows >> h) & 1u) return h;
    return -1;
}

/* Row h of track t, held for an edit, held no more: let go unless a region
 * (or a composite, or an undo step) of the track uses it. */
static void song_unhold(seq8_instance_t *inst, int t, int h) {
    song_t *s = &inst->song;
    s->hold[t] &= ~(1ull << h);
    if (!((song_track_rows(s, t) >> h) & 1u)) song_row_release(inst, t, h);
}

/* Copy clip slot src of track t into row h of the same track. 0 = not yet (a
 * drum clip found too few spare lanes this block). */
/* Copy clip slot src of track t into row h. 1 = done; 0 = not yet (memory
 * on its way, or drum lanes): call again next block; -1 = the song's memory
 * refused it (nothing copied). A grown clip, or a lane past 512 points, needs
 * the destination grown first: asked of the feeder here, never taken on the
 * SPI thread. */
static int song_copy_slot(seq8_instance_t *inst, int t, int src, int h) {
    seq8_track_t *tr = &inst->tracks[t];
    const int c = CLIP_HID0 + h;
    if (src == c) return 1;
    hid_row_ensure(inst, h);
    {
        const clip_t *sc = &tr->clips[src];
        if (sc->ext && tr->clips[c].cap < sc->cap) {
            if (inst->cb_refused[t][c]) return -1;
            if (!inst->cb_pending[t][c]) clip_grow_request(inst, t, c, sc->cap);
            return 0;
        }
        const int pr = pa_copy_ready(inst, t, src, t, c);
        if (pr <= 0) return pr;
    }
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[src]) {
        drum_clip_t *sdc = tr->drum_clips[src], *dst = tr->drum_clips[c];
        uint32_t have = inst->lane_ring_head - inst->lane_ring_tail, want = 0;
        for (lane_blk_t *b = inst->lane_free; b && have < DRUM_LANES; b = b->free_next) have++;
        for (int l = 0; l < DRUM_LANES; l++) want += (uint32_t)(dl_owned(sdc, l) && !(dst && dl_owned(dst, l)));
        if (have < want) return 0;
        if (!dst) {
            if (!(dst = dc_ring_take(inst))) return 0;
            __atomic_store_n(&tr->drum_clips[c], dst, __ATOMIC_RELEASE);
        }
        {   /* a grown lane goes into a lane grown as far: asked of the
             * feeder first (never cut, never taken on this thread) */
            int wait = 0;
            for (int l = 0; l < DRUM_LANES; l++) {
                if (!dl_owned(sdc, l) || !sdc->lane_p[l]->clip.ext) continue;
                const uint32_t cap = sdc->lane_p[l]->clip.cap;
                drum_lane_t *dl = dl_w(inst, dst, l);
                if (!dl) return 0;
                if (dl->clip.ext && dl->clip.cap >= cap) continue;
                if (dl->cb_refused) {
                    /* the song's memory: refused, nothing half copied — and
                     * the lanes already grown for it let go (a split's half
                     * stays in the store empty, holding nothing) */
                    for (int q = 0; q < DRUM_LANES; q++)        /* (a lane still waiting: its answer is dropped) */
                        if (dl_owned(dst, q)) lane_release(inst, dst->lane_p[q]);
                    return -1;
                }
                if (!dl->cb_pending && !lane_grow_request(inst, t, c, l, cap)) return 0;
                wait = 1;
            }
            if (wait) return 0;
        }
        clip_copy(&tr->clips[c], &tr->clips[src]);
        for (int l = 0; l < DRUM_LANES; l++) {
            drum_lane_t *dl = drum_lane_copy_into(inst, dst, l, sdc, l, 1);
            if (dl) {
                dl->clip.loop_cycle = 0;
                /* the song's copy is the clip: it plays the lane on the clip's
                 * note (a Session copy keeps its own lane notes; a song row's
                 * are only the defaults) */
                dl->midi_note = dl_r(sdc, l)->midi_note;
            }
        }
    } else {
        /* a drum track copying a row it has no drum clip in (a row made for
         * another track after it became a drum track): nothing to copy, but
         * the copy is a drum track's row and has its drum clip, empty */
        if (tr->pad_mode == PAD_MODE_DRUM) {
            if (!tr->drum_clips[c]) {
                drum_clip_t *dst = dc_ring_take(inst);
                if (!dst) return 0;
                __atomic_store_n(&tr->drum_clips[c], dst, __ATOMIC_RELEASE);
            } else drum_lanes_init(inst, tr->drum_clips[c]);
        }
        clip_copy(&tr->clips[c], &tr->clips[src]);
    }
    tr->clips[c].loop_cycle = 0;
    at_put(inst, tr, c, at_r(tr, src));
    pa_copy_clip(inst, t, src, t, c);
    if (tr->pad_mode == PAD_MODE_AUDIO) au_copy_clip(inst, t, src, t, c, 0);
    return 1;
}

/* ---- regions: the store ---------------------------------------------- */

/* THE region split, for an entry: r's part from step `cut` to its end, its
 * offset carried on so it plays what r played there (r itself unchanged). */
static song_pl_t song_rg_from(const song_pl_t *r, uint32_t cut) {
    song_pl_t x = *r;
    x.r.off = r->r.off + (cut - r->start);
    x.len = r->start + r->len - cut;
    x.start = cut;
    return x;
}

/* The song's length: the latest region end on any track, or of a song-wide
 * region (an empty one, song_new, holds no entry but is part of the song). */
static uint32_t song_length(const song_t *s) {
    uint32_t e = s->sr_n ? s->sr[s->sr_n - 1].start + s->sr[s->sr_n - 1].len : 0;
    for (int t = 0; t < SONG_TRACKS; t++)
        if (s->rg_n[t]) {
            uint32_t x = song_rg_end(s, t, s->rg_n[t] - 1);
            if (x > e) e = x;
        }
    return e;
}

/* The region of track t playing at step pos, or -1. */
static int song_rg_at(const song_t *s, int t, uint32_t pos) {
    for (int i = 0; i < s->rg_n[t]; i++) {
        const song_span_t p = song_sp(s, t, i);
        if (pos < p.start) return -1;
        if (pos < p.start + p.len) return i;
    }
    return -1;
}

/* ---- a track's song playback state ------------------------------------ */

/* THE stop of what a track plays: no clip running, none waiting to relaunch
 * or queued. */
static void song_trk_stop(seq8_track_t *tr) {
    tr->clip_playing  = 0;
    tr->will_relaunch = 0;
    tr->queued_clip   = -1;
}
/* ...and silent where the song holds nothing for it (a gap, or between a
 * composite's parts): no page stop pending, nothing due to dispatch. */
static void song_trk_halt(seq8_track_t *tr) {
    song_trk_stop(tr);
    tr->pending_page_stop  = 0;
    tr->step_dispatch_mask = 0;
    tr->next_early_mask    = 0;
}
/* Track t no longer on the region it was playing (an edit moved or removed
 * it): placed again on the next step, even into a gap (song_t.replace). */
static void song_cur_lose(song_t *s, int t) {
    s->cur_id[t] = 0;
    s->replace |= (uint8_t)(1u << t);
}
/* What track t now plays: a copy's row (lnk 0) or a link's slot + 1 (row
 * SONG_RG_NONE), from the region starting at `start`; lnk_on says whether
 * the song put it on a Session clip. */
static void song_cur_mark(song_t *s, int t, uint8_t row, uint8_t lnk, uint32_t start) {
    s->cur_row[t] = row;
    s->cur_lnk[t] = lnk;
    s->cur_start[t] = start;
    if (lnk) s->lnk_on |= (uint8_t)(1u << t);
    else s->lnk_on &= (uint8_t)~(1u << t);
}
/* ...on region i, on the place it holds now (song_t.replace cleared). */
static void song_cur_on(song_t *s, int t, int i, uint8_t row, uint8_t lnk, uint32_t start) {
    song_cur_to(s, t, i);
    song_cur_mark(s, t, row, lnk, start);
    s->replace &= (uint8_t)~(1u << t);
}
/* No track's clip launch or page stop waiting (the song places every track
 * itself). */
static void song_unqueue_all(seq8_instance_t *inst) {
    for (int t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].queued_clip = -1;
        inst->tracks[t].pending_page_stop = 0;
    }
}
/* The song running no more: nothing entering, coming back, jumping, taken
 * off or re-placed, and no track on a region. */
static void song_run_clear(song_t *s) {
    s->run = SONG_OFF;
    s->enter = 0;
    s->back = 0;
    s->jump_on = 0;
    s->off = 0;
    s->replace = 0;
    memset(s->cur_id, 0, sizeof s->cur_id);
}

/* The copy of track t whose row is clip slot c (the first; a link has no
 * row), or -1. */
static int song_rg_on_clip(const song_t *s, int t, int c) {
    for (int i = 0; i < s->rg_n[t]; i++)
        if (!SONG_RG_LINKED(&s->rg[t][i]) && CLIP_HID0 + s->rg[t][i].row == c) return i;
    return -1;
}

/* Clear steps [a, b) of track t: regions inside go, regions across an edge are
 * trimmed, a link across the whole range is split (song_split_at). 0: the
 * split found no room. */
static int song_clear_range_track(seq8_instance_t *inst, int t, uint32_t a, uint32_t b) {
    song_t *s = &inst->song;
    if (b <= a) return 1;
    for (int i = 0; i < s->rg_n[t]; i++) {
        song_pl_t r = song_pl(s, t, i);
        const uint32_t e = r.start + r.len;
        if (e <= a || r.start >= b) continue;
        if (r.start >= a && e <= b) {               /* inside: gone */
            song_rg_remove(inst, t, i, 1);
            i--;
        } else if (r.start < a && e > b) {          /* across: split */
            if (!song_split_at(inst, t, i, b)) return 0;
            r = song_pl(s, t, i);
            r.len = a - r.start;
            song_rg_put(s, t, i, &r);
            return 1;
        } else if (r.start < a) {                   /* tail cut */
            r.len = a - r.start;
            song_rg_put(s, t, i, &r);
        } else {                                    /* head cut */
            r = song_rg_from(&r, b);
            song_rg_put(s, t, i, &r);
        }
    }
    return 1;
}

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

/* Region i of track t, a link, split at `cut` (start < cut < end): the right
 * half links the same slot, its phase carried on. A unique copy never gets
 * here: an edit that cuts into a unique region goes through the unique engine
 * (song_uq_edit, song_paste_do, SONG_UQ_SPLIT), which writes each part its own
 * copy, and every other split falls on a region's edge. 0: no room in the
 * store (callers check first). */
static int song_split_at(seq8_instance_t *inst, int t, int i, uint32_t cut) {
    song_t *s = &inst->song;
    if (!SONG_RG_LINKED(&s->rg[t][i]) || s->rg_n[t] >= SONG_ROWS) return 0;
    song_pl_t left = song_pl(s, t, i);
    const song_pl_t right = song_rg_from(&left, cut);
    left.len = cut - left.start;
    song_rg_put(s, t, i, &left);
    song_rg_insert(s, t, &right);
    return 1;
}

/* A position after bars [at, at + n) were removed (n > 0) or n bars inserted
 * at `at` (n < 0 means insert -n): inside a removed range it lands on `at`. */
static uint32_t song_pos_after(uint32_t x, uint32_t at, int64_t by) {
    if (x < at) return x;
    if (by < 0 && x < at + (uint32_t)(-by)) return at;
    return (uint32_t)((int64_t)x + by);
}

static uint8_t song_sr_new_id(const song_t *s);
static int song_sr_after(const song_t *s, uint32_t pos);

/* The song-wide regions after bars were inserted (by > 0) or removed (by < 0,
 * -by steps) at `at` on every track, the entries already moved: later regions
 * move with them, one cut by a removal shrinks (or goes, once empty). A region
 * across an insert splits at it into two, the second after the gap; one across
 * the whole removed range splits into two that meet at `at`. Either way the
 * second part is a region of its own, its entries carrying on with the phase
 * they had (each one's offset). It stays LINKED here: the design makes a
 * split's second half unique, which needs Make unique (a later slice). */
static void song_sr_shift(song_t *s, uint32_t at, int64_t by) {
    const uint32_t n = by < 0 ? (uint32_t)(-by) : 0;
    song_sr_t add;
    int have = 0;
    uint8_t old = 0;
    for (int k = 0; k < s->sr_n; k++) {
        song_sr_t w = s->sr[k];
        const uint32_t a = w.start, e = a + w.len;
        if (by > 0) {
            if (a >= at) w.start = a + (uint32_t)by;
            else if (e > at) {
                add = song_sr_split(&w, at, at);
                add.start += (uint32_t)by;       /* (the second part, after the gap) */
                have = 1; old = w.id;
            }
        } else if (a < at && e > at + n) {
            add = song_sr_split(&w, at, at + n);
            add.start = at;                      /* (the second part, meeting the first) */
            have = 1; old = w.id;
        } else {
            const uint32_t ns = song_pos_after(a, at, by), ne = song_pos_after(e, at, by);
            w.start = ns;
            w.len = ne - ns;                     /* 0: emptied, its entries gone (reconcile drops it) */
        }
        song_sr_set(s, k, &w);
    }
    if (!have || s->sr_n >= SONG_SR_MAX) return; /* (refused before: song_shift_err) */
    add.id = song_sr_new_id(s);
    song_sr_put(s, &add);
    song_sr_rejoin(s, old, add.start, add.id);
}

/* Shift everything on track t (or every track, t < 0) at or after `at` by
 * `by` steps; a region across `at` is split there (insert) or cut (remove).
 * Song-wide data moves too when t < 0. All or nothing: 0 = refused (a split
 * found no row), nothing changed. */
static int song_shift(seq8_instance_t *inst, int t, uint32_t at, int64_t by) {
    song_t *s = &inst->song;
    const int t0 = t < 0 ? 0 : t, t1 = t < 0 ? SONG_TRACKS : t + 1;
    const uint32_t n = by < 0 ? (uint32_t)(-by) : 0;
    if (!song_split_room(inst, t0, t1, at, by < 0 ? at + n : at)) return 0;
    for (int u = t0; u < t1; u++) {
        if (by < 0) (void)song_clear_range_track(inst, u, at, at + n);
        else
            for (int i = 0; i < s->rg_n[u]; i++)
                if (song_st(s, u, i) < at && song_rg_end(s, u, i) > at) { (void)song_split_at(inst, u, i, at); break; }
        /* then everything at or after `at` moves, once */
        for (int i = 0; i < s->rg_n[u]; i++)
            if (song_st(s, u, i) >= at) {
                song_pl_t r = song_pl(s, u, i);
                r.start = (uint32_t)((int64_t)r.start - (by < 0 ? (int64_t)n : 0) + (by > 0 ? by : 0));
                song_rg_put(s, u, i, &r);
            }
    }
    if (t >= 0) return 1;
    song_sr_shift(s, at, by);
    {
        /* events inside a removed range go; later ones move */
        int k = 0;
        for (int i = 0; i < s->ms_n; i++) {
            song_ms_ev_t ev = s->ms[i];
            if (by < 0 && ev.step >= at && ev.step < at + n) continue;
            ev.step = song_pos_after(ev.step, at, by);
            s->ms[k++] = ev;
        }
        s->ms_n = (uint16_t)k;
        s->ms_full = 0;
    }
    song_pa_shift(inst, at, by);
    if (s->loop_set) {
        s->loop_a = song_pos_after(s->loop_a, at, by);
        s->loop_b = song_pos_after(s->loop_b, at, by);
        if (s->loop_b <= s->loop_a) { s->loop_set = s->loop_on = 0; s->loop_a = s->loop_b = 0; }
    }
    return 1;
}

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

/* One job. 0 = not yet. */
static int song_job_run(seq8_instance_t *inst, song_job_t *j) {
    song_t *s = &inst->song;
    inst->note_epoch_t[j->t]++;      /* a job rewrites one of this track's hidden clips */
    if (j->kind == SONG_JOB_FLATTEN) return song_flatten_run(inst, j);
    if (j->kind == SONG_JOB_UQS) { song_uq_swap(inst); return 1; }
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

/* Every queued job now. 0: one could not finish this block. */
static int song_job_run_all(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    while (s->job_tail != s->job_head) {
        if (!song_job_run(inst, &s->job[s->job_tail % SONG_JOBS])) return 0;
        song_job_end(inst);
    }
    return 1;
}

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

/* ---- reset / load bookkeeping ---------------------------------------- */

static void song_reset(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    const uint32_t rev = s->rev;
    const uint32_t gen = s->gen;            /* (the store's: the tables are cleared below, so it moves) */
    const uint32_t udseq = s->ud_seq;       /* (the UI's cue counts on across a clear, as job_seq does) */
    s->ud_pend = 0;
    song_ud_drop(inst);                     /* (first: the rows below are then freed, not kept) */
    /* (the answer counter runs on across a clear: the UI tells an edit's
     * answer by it rising, and an edit sent before the clear is answered
     * after it) */
    const uint32_t jseq = s->job_seq;
    for (int t = 0; t < SONG_TRACKS; t++) {        /* a composite's parts go with the song */
        const uint64_t m = s->prows[t];
        __atomic_store_n(&s->prows[t], 0, __ATOMIC_RELAXED);
        for (int h = 0; h < SONG_ROWS; h++) if (((m >> h) & 1u) && hid_row_inited(inst, CLIP_HID0 + h)) song_row_release(inst, t, h);
    }
    if (s->lnk_on) song_release_tracks(inst);  /* a track a link left on a Session clip goes back */
    s->job_tail = s->job_head;                 /* the queue goes: nothing is copied for a song that is gone */
    for (int t = 0; t < SONG_TRACKS; t++) {
        for (int i = 0; i < s->rg_n[t]; i++)
            if (!SONG_RG_LINKED(&s->rg[t][i])) song_row_release(inst, t, s->rg[t][i].row);
        for (int h = 0; h < SONG_ROWS; h++)    /* ...and a row a job had taken holds what it put there */
            if (((s->hold[t] >> h) & 1u) && hid_row_inited(inst, CLIP_HID0 + h)) song_row_release(inst, t, h);
    }
    memset(s, 0, sizeof *s);                 /* (no region playing: cur_id 0) */
    s->rev = rev + 1;
    s->gen = gen + 1;
    s->job_seq = jseq;
    s->ud_seq = udseq;
}

static int song_has_data(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    return song_has_regions(s) || s->sr_n || s->loop_set || s->ms_n || song_pa_has_data(s);
}

/* ---- mute / solo events --------------------------------------------- */

static int song_ms_lower(const song_t *s, uint32_t step) {
    int lo = 0, hi = s->ms_n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (s->ms[mid].step < step) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* The song's step now. Unsigned wrap is the point: origin may be "before" 0. */
static uint32_t song_pos(const seq8_instance_t *inst) {
    return inst->global_tick - inst->song.origin;
}

static void song_ms_changed(seq8_instance_t *inst) {
    inst->song.ms_rev++;
    silence_muted_tracks(inst);
    rui_touch(inst);
}

/* Play what is due up to and including step pos. */
static void song_ms_fire(seq8_instance_t *inst, uint32_t pos) {
    song_t *s = &inst->song;
    int changed = 0;
    while (s->ms_cur < s->ms_n && s->ms[s->ms_cur].step <= pos) {
        uint8_t b = s->ms[s->ms_cur++].bits;
        int t = b >> 2, v = b & 1;
        uint8_t *to = (b & 2) ? &inst->solo[t] : &inst->mute[t];
        if (*to != v) { *to = (uint8_t)v; changed = 1; }
    }
    if (changed) song_ms_changed(inst);
}

/* Landing somewhere other than the next step in order: the state the recorded
 * events leave at pos (exclusive). */
static void song_ms_chase(seq8_instance_t *inst, uint32_t pos) {
    song_t *s = &inst->song;
    uint8_t m = s->ms_base_mute, so = s->ms_base_solo;
    int i, idx, t, changed = 0;
    if (!s->ms_n) { s->ms_cur = 0; return; }
    idx = song_ms_lower(s, pos);
    for (i = 0; i < idx; i++) {
        uint8_t b = s->ms[i].bits, bit = (uint8_t)(1u << (b >> 2));
        uint8_t *to = (b & 2) ? &so : &m;
        *to = (b & 1) ? (uint8_t)(*to | bit) : (uint8_t)(*to & ~bit);
    }
    for (t = 0; t < NUM_TRACKS; t++) {
        uint8_t wm = (m >> t) & 1, ws = (so >> t) & 1;
        if (inst->mute[t] != wm) { inst->mute[t] = wm; changed = 1; }
        if (inst->solo[t] != ws) { inst->solo[t] = ws; changed = 1; }
    }
    s->ms_cur = (uint16_t)idx;
    if (changed) song_ms_changed(inst);
}

/* A hand is about to set this mute or solo. Call BEFORE the change: the first
 * event keeps the state it found. Lands on the nearest step. */
static void song_ms_note(seq8_instance_t *inst, int t, int kind, int val) {
    song_t *s = &inst->song;
    uint32_t step;
    uint8_t bits;
    int i, armed = s->rec;
    if (s->run != SONG_RUNNING || s->enter || !inst->playing) return;
    if ((kind ? inst->solo[t] : inst->mute[t]) == (val ? 1 : 0)) return;
    for (i = 0; i < NUM_TRACKS && !armed; i++) armed = inst->tracks[i].recording;
    if (!armed) return;
    step = song_pos(inst) + (inst->master_tick_in_step >= TICKS_PER_STEP / 2 ? 1u : 0u);
    bits = (uint8_t)(t << 2 | kind << 1 | (val ? 1 : 0));
    for (i = song_ms_lower(s, step); i < s->ms_n && s->ms[i].step == step; i++) {
        if ((s->ms[i].bits >> 1) == (bits >> 1)) {  /* the same track and kind: replaced */
            s->ms[i].bits = bits;
            inst->state_dirty = 1;
            return;
        }
    }
    if (s->ms_n >= SONG_MS_MAX) { s->ms_full = 1; return; }
    if (!s->ms_n) {
        int o;
        s->ms_base_mute = s->ms_base_solo = 0;
        for (o = 0; o < NUM_TRACKS; o++) {
            if (inst->mute[o]) s->ms_base_mute |= (uint8_t)(1u << o);
            if (inst->solo[o]) s->ms_base_solo |= (uint8_t)(1u << o);
        }
    }
    memmove(&s->ms[i + 1], &s->ms[i], (size_t)(s->ms_n - i) * sizeof(s->ms[0]));
    memset(&s->ms[i], 0, sizeof s->ms[i]);
    s->ms[i].step = step;
    s->ms[i].bits = bits;
    s->ms_n++;
    s->ms_cur = (uint16_t)song_ms_lower(s, song_pos(inst) + 1);
    inst->state_dirty = 1;
}

/* ---- playback ---------------------------------------------------------- */

/* Do ticks x and y into slot c's clip land on the same place (step,
 * direction, tick in step), for the clip and each owned drum lane? */
static int song_same_place(const seq8_track_t *tr, int c, uint32_t x, uint32_t y) {
    uint16_t s1, t1, s2, t2; int8_t p1, p2;
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[c]) {
        const drum_clip_t *dc = tr->drum_clips[c];
        for (int l = 0; l < DRUM_LANES; l++) {
            if (!dl_owned(dc, l)) continue;
            clip_anchor_pos(&dl_r(dc, l)->clip, x, &s1, &p1, &t1);
            clip_anchor_pos(&dl_r(dc, l)->clip, y, &s2, &p2, &t2);
            if (s1 != s2 || p1 != p2 || t1 != t2) return 0;
        }
        return 1;
    }
    clip_anchor_pos(&tr->clips[c], x, &s1, &p1, &t1);
    clip_anchor_pos(&tr->clips[c], y, &s2, &p2, &t2);
    return s1 == s2 && p1 == p2 && t1 == t2;
}

/* Does region i of track t carry straight on from the one playing? Two
 * adjacent links to the SAME Session slot, the second starting exactly where
 * the first ends, and the second's phase (its offset) landing where the clip
 * already is: the clip plays on through the boundary with no relaunch (a
 * relaunch resends its program change and restarts its Iter and lanes).
 * When the phase would jump (the first region is not a whole number of
 * passes, or the second starts elsewhere in the clip, as a copied piece
 * may), it relaunches at the second's own phase, so playing through and
 * starting inside the second region always sound the same. */
static int song_continues_part(const seq8_instance_t *inst, int t, int i);
static int song_continues(const seq8_instance_t *inst, int t, int i) {
    const song_t *s = &inst->song;
    const int c = song_cur(s, t);
    if (song_continues_part(inst, t, i)) return 1;
    if (i < 0 || c == SONG_RG_NONE || i != c + 1 || i >= s->rg_n[t]) return 0;
    const song_rg_t *a = &s->rg[t][c], *b = &s->rg[t][i];
    const song_span_t ap = song_sp(s, t, c);
    if (!(SONG_RG_LINKED(a) && SONG_RG_LINKED(b) && a->lnk == b->lnk && s->cur_lnk[t] == a->lnk
          && s->cur_start[t] == ap.start && ap.start + ap.len == song_st(s, t, i))) return 0;
    return song_same_place(&inst->tracks[t], SONG_RG_SLOT(b), (a->off + ap.len) * (uint32_t)TICKS_PER_STEP,
                           b->off * (uint32_t)TICKS_PER_STEP);
}

/* ...or a composite's part carrying straight on into the next piece of the
 * same part (a combined region split inside one of its parts: both pieces
 * name its row): the same row, end to start, at the same place in it — it
 * plays on, as the part did before the cut. */
static int song_continues_part(const seq8_instance_t *inst, int t, int i) {
    const song_t *s = &inst->song;
    if (i < 0 || i >= s->rg_n[t] || s->cur_lnk[t] || s->cur_row[t] >= SONG_ROWS || song_cur(s, t) == SONG_RG_NONE) return 0;
    const song_rg_t *r = &s->rg[t][i];
    if (!song_comp(inst, t, r) && !(song_cur(s, t) < s->rg_n[t] && song_comp(inst, t, &s->rg[t][song_cur(s, t)]))) return 0;
    song_pl_t b;
    const uint32_t pos = song_st(s, t, i);          /* (only at its start: where the last piece ended) */
    if (song_pos(inst) != pos || !song_view(inst, t, i, pos, &b) || b.r.row != s->cur_row[t] || b.start != pos) return 0;
    if (song_cur(s, t) >= s->rg_n[t] || song_rg_end(s, t, song_cur(s, t)) != pos) return 0;
    song_pl_t a;
    if (!song_view(inst, t, song_cur(s, t), pos - 1, &a) || a.r.row != b.r.row || a.start != s->cur_start[t]) return 0;
    return song_same_place(&inst->tracks[t], CLIP_HID0 + b.r.row, (a.r.off + (pos - a.start)) * (uint32_t)TICKS_PER_STEP,
                           b.r.off * (uint32_t)TICKS_PER_STEP);
}

/* Does linked region k of track t carry its clip straight on from region
 * k - 1 (the same Session slot, end to start, its phase where the clip
 * already is)? The song's own rule (song_continues), without asking what
 * plays now: a Combine's walk reads it too. */
static int song_link_cont(const seq8_instance_t *inst, int t, int k) {
    const song_t *s = &inst->song;
    if (t < 0 || t >= SONG_TRACKS || k < 1 || k >= s->rg_n[t]) return 0;
    const song_rg_t *a = &s->rg[t][k - 1], *b = &s->rg[t][k];
    if (!(SONG_RG_LINKED(a) && SONG_RG_LINKED(b) && a->lnk == b->lnk)) return 0;
    const song_span_t ap = song_sp(s, t, k - 1);
    return ap.start + ap.len == song_st(s, t, k)
        && song_same_place(&inst->tracks[t], SONG_RG_SLOT(b), (a->off + ap.len) * (uint32_t)TICKS_PER_STEP,
                           b->off * (uint32_t)TICKS_PER_STEP);
}

/* (a combined copy's edges: their own section, below) */
static int song_edge_cont(const seq8_instance_t *inst, int t, int i, uint32_t *el, uint32_t *e0);
static void song_chain_pos(const seq8_instance_t *inst, int t, int k, uint32_t *el, uint32_t *e0);
static int song_edge_cont_now(const seq8_instance_t *inst, int t, int i);
static void song_edge_go_on(seq8_instance_t *inst, int t, int i);
static void song_at_hold(seq8_instance_t *inst, int t, int c);

/* An Audio track's sample, kept playing over a clip change: the launch
 * marked the clip as just started (its voice would start again), so what the
 * engine knew is put back and every place it keys on the clip names the new
 * one. Only for a clip that holds the same audio, at the same place. */
/* An Audio track's unique copy, row c just copied from slot src for the
 * span `len` steps long that starts `off` steps into it, made that span: its
 * clip as long (at the coarsest resolution that holds it — grown when none
 * does), its counter from 0, and its ORIGIN (au_clip_t): what the region it
 * came from played over the span, as runs of its Session clip's time — from
 * that clip when src is one (its region entered `foff` steps in), else
 * through src's own runs, round src's own loop as many times as the span
 * goes round it (a copy of a copy made longer). So made longer later it
 * repeats only its span, and each part of an edit only itself (Josh's
 * ruling: as every other track type). 1 done, 0 not yet (its clip growing),
 * -1 refused (the song's memory, or more runs than a copy holds). */
static int song_au_origin(seq8_instance_t *inst, int t, int src, int c, uint32_t off, uint32_t len, uint32_t foff) {
    seq8_track_t *tr = &inst->tracks[t];
    const clip_t *sc = &tr->clips[src];
    clip_t *dc = &tr->clips[c];
    const au_clip_t *sa = au_slot(inst, t, src);
    au_clip_t *da = au_slot(inst, t, c);
    const uint32_t stps = sc->ticks_per_step ? sc->ticks_per_step : TICKS_PER_STEP;
    const uint32_t Ls = (uint32_t)sc->length * stps, span = len * (uint32_t)TICKS_PER_STEP;
    uint32_t tps = 0;
    if (sa->npart && sa->pspan && src != c) {
        /* a composite: the parts its window holds, a composite of its own */
        uint8_t row[AU_PARTS]; uint32_t pst[AU_PARTS], pln[AU_PARTS], poff[AU_PARTS];
        int n = 0;
        if (song_comp_window(sa, off, len, 0, row, pst, pln, poff, &n, AU_PARTS) < 0) return -1;
        da->pspan = len;
        for (int k = 0; k < AU_PARTS; k++) {
            da->prow[k] = k < n ? row[k] : 0; da->pst[k] = k < n ? pst[k] : 0;
            da->pln[k] = k < n ? pln[k] : 0; da->poff[k] = k < n ? poff[k] : 0;
        }
        __atomic_store_n(&da->npart, (uint8_t)n, __ATOMIC_RELEASE);   /* the count last (au_save_state acquires it) */
        return 1;
    }
    if (!da->name[0] || !Ls || !span || src == c) return 1;
    for (int k = 5; k >= 0 && !tps; k--)
        if (span % TPS_VALUES[k] == 0 && span / TPS_VALUES[k] <= dc->cap) tps = TPS_VALUES[k];
    if (!tps) {                                   /* longer than its clip holds: grown first */
        const uint32_t need = (span / (uint32_t)TICKS_PER_STEP + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
        if (need > CLIP_CAP_MAX || inst->cb_refused[t][c]) return -1;
        if (!inst->cb_pending[t][c]) (void)clip_grow_request(inst, t, c, need);
        return 0;
    }
    {
        uint32_t sat[AU_SEGS], slen[AU_SEGS];
        int n = 0;
        if (!au_org_on(sa)) {
            /* a Session clip: its own time, from where the span starts */
            sat[0] = off * (uint32_t)TICKS_PER_STEP; slen[0] = span; n = 1;
            da->olen = Ls; da->ols = (uint32_t)sc->loop_start * stps;
            da->fbase = foff * (uint32_t)TICKS_PER_STEP;
        } else {
            /* a copy: its runs from its counter at the span's start, round
             * its own loop (Ls) as often as the span goes */
            uint32_t x = (uint32_t)(((uint64_t)off * TICKS_PER_STEP) % Ls), left = span;
            while (left) {
                uint32_t rl;
                const uint32_t at = au_seg_at(sa, x, &rl);
                uint32_t part = Ls - x;
                if (rl && rl < part) part = rl;
                if (part > left) part = left;
                if (!part) part = left;
                if (n && sat[n - 1] + slen[n - 1] == at) slen[n - 1] += part;   /* (one run carrying on) */
                else {
                    if (n == AU_SEGS) return -1;
                    sat[n] = at; slen[n] = part; n++;
                }
                left -= part;
                x += part;
                if (x >= Ls) x = 0;
            }
            da->olen = sa->olen; da->ols = sa->ols; da->fbase = sa->fbase;
        }
        da->nseg = (uint8_t)n;
        for (int k = 0; k < AU_SEGS; k++) { da->osat[k] = k < n ? sat[k] : 0; da->osln[k] = k < n ? slen[k] : 0; }
    }
    dc->ticks_per_step = (uint16_t)tps;
    dc->loop_start = 0;
    dc->length = (uint16_t)(span / tps);
    dc->playback_dir = 0;                         /* (its audio plays forwards in time: Dir is the sample's) */
    return 1;
}

static uint32_t song_au_len(const seq8_track_t *tr, int c);
/* The ticks left of the song region track t plays now, when it is a copy
 * whose end is not its own loop coming round: past it, what its linked
 * region would read — its source playing on — is what the stretcher reads
 * (cend: what a region carrying on plays, what a stretcher's look ahead and
 * the frames held over into another clip's anchor heard from the linked
 * region). -1: none — a link, or this same copy again from its top right
 * there (a region after it, or the song's loop turning back onto it): then
 * it comes round by itself. */
/* The loop playback wraps at: the region clip editor's while it is open,
 * else the song loop while it is on. 0: none. */
static int song_lp(const song_t *s, uint32_t *a, uint32_t *b) {
    if (s->aud) { *a = s->aud_a; *b = s->aud_b; return 1; }
    if (s->loop_set && s->loop_on) { *a = s->loop_a; *b = s->loop_b; return 1; }
    return 0;
}

static double song_au_rest(seq8_instance_t *inst, int t) {
    const song_t *s = &inst->song;
    if (s->run != SONG_RUNNING || song_cur(s, t) == SONG_RG_NONE || song_cur(s, t) >= s->rg_n[t]) return -1.0;
    song_pl_t rv, nv;                            /* (a composite: its parts) */
    if (!song_view(inst, t, song_cur(s, t), song_pos(inst), &rv)) return -1.0;
    if (SONG_RG_LINKED(&rv.r)) return -1.0;
    {
        const uint32_t end = rv.start + rv.len;
        uint32_t la, lb;
        const uint32_t at = song_lp(s, &la, &lb) && lb == end ? la : end;
        const int i = song_rg_at(s, t, at);
        if (i >= 0 && song_view(inst, t, i, at, &nv) && !SONG_RG_LINKED(&nv.r) && nv.r.row == rv.r.row) {
            const uint32_t nl = song_au_len(&inst->tracks[t], CLIP_HID0 + nv.r.row);
            if (!nl || ((uint64_t)(at - nv.start + nv.r.off) * TICKS_PER_STEP) % nl == 0) return -1.0;
        }
    }
    const double now = (double)song_pos(inst) * TICKS_PER_STEP + (double)inst->master_tick_in_step;
    return (double)(rv.start + rv.len) * TICKS_PER_STEP - now;
}

/* Where track t's clip c is in its audio at counter `tick`, `pass` passes
 * since it was launched: the tick of its CYCLE (a ping-pong's two passes; a
 * song copy's through its origin, au_org_map), that cycle's length, and its
 * pass's loop start (*cyc, *ols). */
static uint32_t song_au_at(seq8_instance_t *inst, int t, int c, int64_t tick, uint32_t pass, uint32_t *cyc, uint32_t *ols) {
    const clip_t *lc = &inst->tracks[t].clips[c];
    const au_clip_t *ac = au_slot(inst, t, c);
    const uint32_t tps = lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP, L = (uint32_t)lc->length * tps;
    if (au_org_on(ac)) { *cyc = au_org_cyc(ac); *ols = ac->ols; return au_org_map(ac, tick, L); }
    *cyc = au_pp(ac) ? 2u * L : L; *ols = (uint32_t)lc->loop_start * tps;
    if (!L) return 0;
    {
        const int64_t w = ((tick % (int64_t)L) + L) % L;
        return (uint32_t)(au_pp(ac) && (pass & 1u) ? w + L : w);
    }
}
static uint32_t song_au_len(const seq8_track_t *tr, int c) {
    const clip_t *lc = &tr->clips[c];
    return (uint32_t)lc->length * (lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP);
}
/* Track t's Audio engine goes on from clip oldc in clip c, which plays the
 * same audio from here: its counter was old_now, the new clip's is new_now
 * (a copy's own counter starts at its span, not where its source was), so
 * what it last saw is taken over into the new clip's count, and the Warp
 * clock with it. */
static void song_au_carry(seq8_instance_t *inst, int t, int oldc, int c, int32_t last_tick, uint8_t free_on,
                          int32_t old_now, int32_t new_now) {
    au_track_t *at = &inst->au_trk[t];
    const uint32_t Lo = song_au_len(&inst->tracks[t], oldc), Ln = song_au_len(&inst->tracks[t], c);
    if (last_tick >= 0) {
        const int32_t d = Lo ? (int32_t)((((int64_t)old_now - last_tick) % (int64_t)Lo + Lo) % Lo) : 0;
        last_tick = new_now - d;
        if (last_tick < 0) last_tick = 0;
    }
    at->last_tick = last_tick;
    at->ownwrap = 0;                             /* (entered, not come round) */
    at->free_lt = -1;                            /* (Free: its count starts again in the new clip) */
    at->free_on = free_on;
    if (at->loop_clip == oldc) at->loop_clip = (uint8_t)c;
    if (at->pass_clip == oldc) at->pass_clip = (uint8_t)c;
    if (at->rmx_clip == oldc) at->rmx_clip = (uint8_t)c;
    if (at->w.clip == oldc) {
        at->w.clip = (uint8_t)c;
        au_warp_carry(inst, t, oldc, c, old_now, new_now, Ln);
    }
    for (int i = 0; i < AU_VOICES; i++) if (at->v[i].active && at->v[i].clip == oldc) at->v[i].clip = (uint8_t)c;
}
/* Do two Audio clips play the same audio the same way (a copy and its
 * source, or two copies of one source)? Where in it each starts is the
 * caller's (song_au_at). Gain is not asked: it moves no audio, and a voice
 * follows its clip's (a Gain lane on a copy — written into its own clip —
 * is not a different sound to carry over from). */
static int song_au_same(seq8_instance_t *inst, int t, int a, int b) {
    const au_clip_t *x = au_slot(inst, t, a), *y = au_slot(inst, t, b);
    return x->name[0] && !strcmp(x->name, y->name) && x->mode == y->mode && x->sync == y->sync
        && x->rstart == y->rstart && x->rend == y->rend && x->rspan == y->rspan && x->pitch == y->pitch
        && x->detune == y->detune && x->dir == y->dir && x->shot == y->shot
        && x->freerun == y->freerun && x->speed_pm == y->speed_pm && x->nudge_ms == y->nudge_ms
        && x->rot == y->rot && x->bpm10 == y->bpm10;
}
/* ...and does clip c at counter new_now carry straight on from clip oldc,
 * whose counter is old_now (one past the tick it just played)? */
static int song_au_continues(seq8_instance_t *inst, int t, int oldc, int c, int32_t old_now, int32_t new_now) {
    uint32_t lo, so, ln, sn;
    const au_track_t *at = &inst->au_trk[t];
    if (!song_au_same(inst, t, oldc, c)) return 0;
    const uint32_t pass = at->pass_clip == (uint8_t)oldc ? at->pass : 0;
    const uint32_t a = song_au_at(inst, t, oldc, (int64_t)old_now - 1, pass, &lo, &so);
    const uint32_t b = song_au_at(inst, t, c, new_now, 0, &ln, &sn);
    /* (Free too: a copy's Free time runs from its linked region's entry, so
     * carrying on there its voice is what the linked region plays on with —
     * through a tempo change as well, which a fresh start would not be) */
    return lo && lo == ln && so == sn && (a + 1) % lo == b;
}
/* Where track t is in its clip, in ticks from the loop's start (the Audio engine's tick). */
static int32_t song_clip_tick(const seq8_track_t *tr) {
    const clip_t *lc = &tr->clips[tr->active_clip];
    const uint32_t tps = lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP;
    return ((int32_t)tr->current_step - (int32_t)lc->loop_start) * (int32_t)tps + (int32_t)tr->tick_in_step;
}

/* Clip c of track t launched at el, its passes (Iter) counted from e0, where
 * what plays it launched: each lane's own on a drum track. */
static void song_set_passes(seq8_track_t *tr, int c, uint32_t el, uint32_t e0) {
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[c]) {
        drum_clip_t *dc = tr->drum_clips[c];
        for (int l = 0; l < DRUM_LANES; l++) {
            if (!dl_owned(dc, l)) continue;
            clip_t *lc = &dl_rt(dc, l)->clip;
            const uint32_t cyc = (uint32_t)playback_cycle_steps(lc->playback_dir, lc->playback_audio_reverse, lc->length)
                                 * (lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP);
            if (cyc) lc->loop_cycle = (uint16_t)(el / cyc - e0 / cyc);
        }
    } else if (tr->pad_mode != PAD_MODE_DRUM) {
        clip_t *nc = &tr->clips[c];
        const uint32_t cyc = (uint32_t)playback_cycle_steps(nc->playback_dir, nc->playback_audio_reverse, nc->length)
                             * (nc->ticks_per_step ? nc->ticks_per_step : TICKS_PER_STEP);
        if (cyc) nc->loop_cycle = (uint16_t)(el / cyc - e0 / cyc);
    }
}

/* Track t crossing on by itself, at pos, out of the region it plays: a
 * written-in copy ending there hands its tail on (song_tail_out). */
static void song_tail_out(seq8_instance_t *inst, int t, const clip_t *cl);
static void song_tail_at_end(seq8_instance_t *inst, int t, uint32_t pos) {
    const song_t *s = &inst->song;
    const seq8_track_t *tr = &inst->tracks[t];
    const int c = song_cur(s, t);
    if (c == SONG_RG_NONE || c >= s->rg_n[t] || !tr->clip_playing) return;
    const song_rg_t *r = &s->rg[t][c];
    if (SONG_RG_LINKED(r) || s->cur_lnk[t] || song_rg_end(s, t, c) != pos || tr->active_clip != CLIP_HID0 + r->row) return;
    /* only where its content ends (a split's first half ends inside it: its
     * tail is the second's) */
    {
        const clip_t *cl = &tr->clips[tr->active_clip];
        if (tr->pad_mode == PAD_MODE_DRUM) {
            const drum_clip_t *dc = tr->drum_clips[tr->active_clip];
            cl = NULL;
            for (int l = 0; dc && l < DRUM_LANES && !cl; l++) if (dl_owned(dc, l)) cl = &dl_r(dc, l)->clip;
            if (!cl) return;
        }
        const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
        const uint32_t ce = (uint32_t)cl->length * tps;
        const uint32_t rem = ce ? ((r->off + song_ln(s, t, c)) * (uint32_t)TICKS_PER_STEP) % ce : 0;
        if (!ce || (rem && ce - rem >= tps)) return;   /* (within its last step: its end, the span rounded up to a step) */
    }
    song_tail_out(inst, t, &tr->clips[tr->active_clip]);
}

/* ---- a take stays inside its region ------------------------------------
 *
 * A take (Record, a punch-in, the editor's overdub) records into the clip the
 * track plays where it was taken: one region's copy, or a link's Session clip
 * where that is allowed (song_rec_arm). The song moving the track anywhere
 * else — the next region (linked or a copy), a gap, a loop wrap or a jump that
 * lands elsewhere, song_back putting a track that was off the song back on it
 * — ends the take there, before the new clip is launched, so not one note of
 * it is written past its region; the take's undo step (its clip) is then
 * exactly the take. A loop wrap or jump back onto the same region carries on
 * (the editor's overdub loops its region). Ended so, rec_err reads
 * SONG_JOB_TAKE_END (rec_seq moves): the UI's Record is off. */
static int song_take_on(const seq8_track_t *tr) {
    return tr->recording || tr->record_armed || tr->recording_pending_page;
}
/* Every master step the song runs, before anything moves: a take not yet
 * seen takes the region its track is on now (at the song's start, the one it
 * starts in). */
static void song_rec_note(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    for (int t = 0; t < SONG_TRACKS; t++) {
        const uint8_t b = (uint8_t)(1u << t);
        if (!song_take_on(&inst->tracks[t])) { s->rec_have &= (uint8_t)~b; continue; }
        if (s->rec_have & b) continue;
        s->rec_have |= b;
        /* (the song starting: the region it starts the track in — a take on
         * as the song starts is taken there) */
        const int c = s->enter ? song_rg_at(s, t, s->from) : song_cur(s, t);
        if (c < 0 || c == SONG_RG_NONE || c >= s->rg_n[t] || ((s->off >> t) & 1u)) s->rec_none |= b;
        else { s->rec_none &= (uint8_t)~b; s->rec_rg[t] = song_pl(s, t, c); }
    }
}
/* The take on track t ends where it is, as Record off ends it. */
static void song_rec_end(seq8_instance_t *inst, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    clip_t *cl = &tr->clips[tr->active_clip];
    if (tr->recording) {
        finalize_pending_notes(cl, tr);
        inst->state_dirty = 1;                   /* (the take: record-time edits defer their mark) */
    }
    tr->fx_pending_count = 0;
    clip_clear_suppress(cl);
    tr->recording              = 0;
    tr->record_armed           = 0;
    tr->recording_pending_page = 0;
    tr->recording_adaptive_arm = 0;
    inst->song.rec_have &= (uint8_t)~(1u << t);
    inst->song.rec_err = SONG_JOB_TAKE_END;
    inst->song.rec_seq++;
}
/* Track t is about to go to region i (-1 none) at pos: its take, if any, ends
 * unless that is the region it was taken in. */
static void song_rec_hold(seq8_instance_t *inst, int t, int i) {
    song_t *s = &inst->song;
    const uint8_t b = (uint8_t)(1u << t);
    if (!song_take_on(&inst->tracks[t]) || !(s->rec_have & b)) return;
    if ((s->rec_none & b) && (i < 0 || i >= s->rg_n[t])) return;   /* (on no region, and still on none) */
    if (i >= 0 && i < s->rg_n[t] && !(s->rec_none & b)) {
        const song_rg_t *r = &s->rg[t][i];
        const song_pl_t *k = &s->rec_rg[t];
        const song_span_t p = song_sp(s, t, i);
        if (p.start == k->start && p.len == k->len && r->id == k->r.id && r->lnk == k->r.lnk
            && (SONG_RG_LINKED(r) || r->row == k->r.row)) return;
    }
    song_rec_end(inst, t);
}

/* Track t to what the song holds at pos, from this tick. ring_over: the song
 * got here by itself, so what is sounding finishes its gate. */
static void song_place_track(seq8_instance_t *inst, int t, uint32_t pos, int ring_over) {
    song_t *s = &inst->song;
    seq8_track_t *tr = &inst->tracks[t];
    const int i = song_rg_at(s, t, pos);
    song_rec_hold(inst, t, i);
    if (tr->recording) {
        clip_clear_suppress(&tr->clips[tr->active_clip]);
        memset(tr->drum_last_rec_step, 0xFF, sizeof(tr->drum_last_rec_step));
    }
    if (ring_over) song_tail_at_end(inst, t, pos);
    song_carry_hand_off(inst, tr);
    if (!ring_over) song_carry_silence(inst, tr);
    /* an Audio track crossing into a part of the same audio (a split's
     * halves): its sample plays on (song_au_carry) */
    const int au_oldc = tr->active_clip, au_on = ring_over && tr->pad_mode == PAD_MODE_AUDIO && tr->clip_playing;
    const int32_t au_tick = au_on ? song_clip_tick(tr) : 0;
    const int32_t au_lt = inst->au_trk[t].last_tick;
    const uint8_t au_fo = inst->au_trk[t].free_on;
    song_cur_to(s, t, i);
    s->replace &= (uint8_t)~(1u << t);
    if (i < 0) {
        song_trk_halt(tr);
        return;
    }
    song_pl_t vv;
    if (!song_view(inst, t, i, pos, &vv)) {
        /* between a composite's parts: silence, as a gap */
        /* (lnk_on left as it was: unlike song_cur_mark, a gap never touched it) */
        s->cur_row[t] = SONG_RG_GAP;
        s->cur_lnk[t] = 0;
        s->cur_start[t] = 0;
        song_trk_halt(tr);
        return;
    }
    if (SONG_RG_LINKED(&s->rg[t][i])) {
        /* a link plays the Session clip itself, looping to fill the region,
         * its phase counted from the region's start (Iter, direction and
         * lanes restart there). Played from inside it (not got to by the
         * song), it is where it would be had the song played to here: its
         * phase and passes from where it launched — the region's start, or
         * the start of the chain carrying the clip straight on into it */
        const song_rg_t *r = &s->rg[t][i];
        const uint32_t S = vv.start;             /* (a link is no composite: its view is itself) */
        uint32_t el = (r->off + (pos - S)) * (uint32_t)TICKS_PER_STEP, e0 = r->off * (uint32_t)TICKS_PER_STEP;
        /* (got to inside it — a start, a loop's wrap, a jump — its passes as
         * playing through to here would have them: only a crossing onto its
         * start launches it fresh) */
        const int inside = !ring_over || pos != S;
        if (inside) { song_chain_pos(inst, t, i, &el, &e0); el += (pos - S) * (uint32_t)TICKS_PER_STEP; }
        song_cur_mark(s, t, SONG_RG_NONE, r->lnk, S);
        track_launch_at(inst, t, SONG_RG_SLOT(r), el);
        if (inside && el != e0) song_set_passes(tr, SONG_RG_SLOT(r), el, e0);
        song_at_hold(inst, t, SONG_RG_SLOT(r));
        return;
    }
    {
        const song_rg_t *r = &vv.r;                /* (a composite: its part there) */
        const int c = CLIP_HID0 + r->row;
        const uint32_t el = (r->off + (pos - vv.start)) * (uint32_t)TICKS_PER_STEP;
        song_cur_mark(s, t, r->row, 0, vv.start);
        track_launch_at(inst, t, c, el);
        if (au_on && au_oldc != c && song_au_continues(inst, t, au_oldc, c, au_tick, song_clip_tick(tr)))
            song_au_carry(inst, t, au_oldc, c, au_lt, au_fo, au_tick, song_clip_tick(tr));
    }
}

/* Every track still on the song to pos. */
static void song_place_all(seq8_instance_t *inst, uint32_t pos, int ring_over) {
    for (int t = 0; t < NUM_TRACKS; t++)
        if (!((inst->song.off >> t) & 1u)) song_place_track(inst, t, pos, ring_over);
}

/* After an edit: each track keeps playing the region it was on, found by its
 * row, when that region still starts where it did and still covers the
 * playhead. Anything else is re-placed on the next step. No relaunch for a
 * track the edit did not touch (a relaunch resends its program change). */
static void song_recur(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    const uint32_t pos = song_pos(inst);
    if (s->run != SONG_RUNNING) return;
    for (int t = 0; t < SONG_TRACKS; t++) {
        int found = -1;
        if (!s->cur_id[t]) continue;             /* (on a region before the edit, found or not) */
        for (int i = 0; i < s->rg_n[t] && found < 0; i++) {
            /* a composite by the part it was playing (or its silence) */
            const song_rg_t *r = &s->rg[t][i];
            song_pl_t v;
            if (s->cur_lnk[t] || !song_comp(inst, t, r) || pos < song_st(s, t, i) || pos >= song_rg_end(s, t, i)) continue;
            const int on = song_view(inst, t, i, pos, &v);
            if (on ? (v.r.row == s->cur_row[t] && v.start == s->cur_start[t]) : s->cur_row[t] == SONG_RG_GAP) {
                song_cur_to(s, t, i);
                found = -2;
            }
        }
        if (found == -2) continue;
        for (int i = 0; i < s->rg_n[t]; i++) {
            /* a copy is known by its row, a link by its slot (with its start:
             * one slot may be linked by many regions) */
            const song_rg_t *r = &s->rg[t][i];
            if (s->cur_lnk[t] ? (r->lnk == s->cur_lnk[t] && song_st(s, t, i) == s->cur_start[t])
                              : (!SONG_RG_LINKED(r) && r->row == s->cur_row[t])) { found = i; break; }
        }
        if (found >= 0 && song_st(s, t, found) == s->cur_start[t]
            && pos >= song_st(s, t, found) && pos < song_rg_end(s, t, found))
            song_cur_to(s, t, found);
        else song_cur_lose(s, t);                /* a gap now, maybe: the next step decides */
    }
}

/* The song lets go of the tracks: any still on a region's clip goes back to
 * the Session clip it was on before the song took it, stopped, so Play in the
 * clip world plays clips, not the song's copies. */
static void song_release_tracks(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    s->jump_on = 0;                            /* (a jump still waiting goes with the stop) */
    for (int t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        /* on a region's copy, or on the Session clip a link put it on */
        if (tr->active_clip < CLIP_HID0 && !((s->lnk_on >> t) & 1u)) continue;
        pa_switch_track(inst, t, (int)tr->active_clip, s->prev_clip[t] < NUM_CLIPS ? s->prev_clip[t] : 0);
        tr->active_clip = s->prev_clip[t] < NUM_CLIPS ? s->prev_clip[t] : 0;
        song_trk_stop(tr);
        tr->song_origin = 0;
    }
    s->lnk_on = 0;
    song_ed_focus(inst);                       /* the region clip editor keeps its clip */
    if (!s->ed_id) s->ed_mask = 0;             /* (closed while the song ran: handed back just now) */
}

/* The song stops without running out (a place in one clip is not a place in
 * the song): every track it holds goes back, as at its end. */
static void song_off(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (s->run != SONG_OFF || s->lnk_on) song_release_tracks(inst);
    song_run_clear(s);
}

/* The end of the song stops the transport. Following Move's clock the stop has
 * to travel through Move, so the tracks go quiet now and the transport edge
 * arrives when Move answers. */
static void song_end(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_run_clear(s);
    if (!inst->clock_follow_on) { ext_transport_stop(inst); song_release_tracks(inst); return; }
    if (inst->ext_transport_running) {
        for (int t = 0; t < NUM_TRACKS; t++) {
            seq8_track_t *tr = &inst->tracks[t];
            silence_track_notes_v2(inst, tr);
            if (tr->clip_playing) { tr->clip_playing = 0; tr->will_relaunch = 1; }
        }
    }
    song_release_tracks(inst);
    follow_request_stop(inst);
}

/* A hand launched or stopped these tracks' clips: they leave the song, the
 * rest play on. */
static void song_take_tracks(seq8_instance_t *inst, uint8_t mask) {
    song_t *s = &inst->song;
    if (s->run == SONG_OFF) return;
    s->off |= mask;
    for (int t = 0; t < NUM_TRACKS; t++)
        if ((mask >> t) & 1u) { s->cur_id[t] = 0; s->replace &= (uint8_t)~(1u << t); s->lnk_on &= (uint8_t)~(1u << t); }
}

/* Should the song run on past its end? While recording, or while a track is
 * off it (Live). */
static int song_runs_on(const seq8_instance_t *inst) {
    if (inst->song.off) return 1;
    for (int t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].recording || inst->tracks[t].record_armed) return 1;
    return 0;
}

/* Does track t, playing on by itself, leave what it plays at step pos (region
 * i there, -1 none)? Another region (or none), an edit took it off its own,
 * or a composite's part changes under it. */
static int song_trk_moves(const seq8_instance_t *inst, int t, int i, uint32_t pos) {
    const song_t *s = &inst->song;
    return (i < 0 ? SONG_RG_NONE : (uint8_t)i) != song_cur(s, t) || ((s->replace >> t) & 1u) || song_part_moved(inst, t, i, pos);
}
/* ...it does: the same clip carrying straight on (no relaunch), a combined
 * copy's edge gone on through unlaunched, or else placed there. */
static void song_trk_cross(seq8_instance_t *inst, int t, int i, uint32_t pos) {
    song_t *s = &inst->song;
    if (song_continues(inst, t, i)) {            /* the same clip plays on: no relaunch */
        song_cur_to(s, t, i);
        s->cur_start[t] = song_st(s, t, i);
    } else if (song_edge_cont_now(inst, t, i))   /* a combined copy's edge: on, unlaunched */
        song_edge_go_on(inst, t, i);
    else
        song_place_track(inst, t, pos, 1);
}

/* Once per master step while the song runs, before the tracks play it. */
static void song_tick(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    uint32_t pos;
    if (s->run != SONG_RUNNING) return;
    song_rec_note(inst);                                     /* (before anything moves: where each take is) */
    if (s->enter || inst->global_tick < s->last_gt) {       /* a start, or the clock went back */
        s->origin = inst->global_tick - s->from;
        s->enter = 0;
        pos = song_pos(inst);
        s->prev_pos = pos;
        song_place_all(inst, pos, 0);
        song_ms_chase(inst, pos);
    } else {
        pos = song_pos(inst);
        uint32_t la, lb;
        if (s->jump_on && inst->global_tick % QUANT_STEPS[inst->launch_quant] == 0) {
            /* a queued jump, on the launch grid: the song moves under the
             * clock, as the loop turns back (the clock's bars stay put);
             * every track back on the song, as a jump now does */
            s->jump_on = 0;
            s->off = 0;
            s->back = 0;
            song_unqueue_all(inst);
            s->origin = inst->global_tick - s->jump_to;
            pos = song_pos(inst);
            song_place_all(inst, pos, 1);
            song_ms_chase(inst, pos);
        } else if (song_lp(s, &la, &lb) && pos >= lb && s->prev_pos < lb) {
            s->origin += lb - la;
            pos = song_pos(inst);
            song_place_all(inst, pos, 1);
            song_ms_chase(inst, pos);
        } else if (s->back) {
            s->back = 0;
            s->off = 0;
            song_unqueue_all(inst);
            song_place_all(inst, pos, 0);
        } else {
            for (int t = 0; t < NUM_TRACKS; t++) {
                const int i = song_rg_at(s, t, pos);
                if ((s->off >> t) & 1u) continue;
                if (song_trk_moves(inst, t, i, pos)) {
                    song_rec_hold(inst, t, i);          /* (a take ends at its region's edge, however it is crossed) */
                    song_trk_cross(inst, t, i, pos);
                }
            }
        }
    }
    s->last_gt = inst->global_tick;
    s->prev_pos = pos;
    {   /* the song's end stops it — unless a loop still lies ahead of the
         * playhead (one past the end, or in the empty tail): the silence
         * plays on to its end, and it turns back there */
        uint32_t la, lb;
        const int loop_ahead = song_lp(s, &la, &lb) && pos < lb;
        if (pos >= song_length(s) && !song_runs_on(inst) && !loop_ahead) { song_end(inst); return; }
    }
    song_pa_play(inst, pos);
    song_ms_fire(inst, pos);
}

/* Play from step `from`. Playing already: back to bar 1 of the clock, so bars
 * stay on the master grid. */
/* The song's own start at `from`, the transport left as it is (song_play
 * starts or restarts it; a count-in that has just started it calls this). */
static void song_start_at(seq8_instance_t *inst, uint32_t from) {
    song_t *s = &inst->song;
    s->run = SONG_RUNNING;
    s->from = from;
    s->enter = 1;
    s->back = 0;
    s->jump_on = 0;
    s->off = 0;
    s->origin = 0;
    s->last_gt = 0;
    memset(s->cur_id, 0, sizeof s->cur_id);
    s->replace = 0;
    for (int t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].song_origin = 0;
        /* (a track a link already put on a Session clip keeps the clip it came from) */
        if (inst->tracks[t].active_clip < NUM_CLIPS && !((s->lnk_on >> t) & 1u) && !((s->ed_mask >> t) & 1u))
            s->prev_clip[t] = inst->tracks[t].active_clip;     /* (one the editor moved keeps where it came from) */
    }
}
static void song_play(seq8_instance_t *inst, uint32_t from) {
    song_start_at(inst, from);
    if (!inst->playing) song_unqueue_all(inst);
    if (inst->playing) transport_restart(inst);
    else if (inst->clock_follow_on) follow_request_start(inst, 1);
    else ext_transport_start(inst);
}

/* A count-in has just started the transport: with the region clip editor open
 * (its loop set), the song starts its region now, so the take records into
 * the region's clip while the region loops — never past it (Overdub, Josh
 * 2026-12-01: only inside a region). */
/* Returns 1 when it started the song: the region's tracks are placed already
 * (each sent its program), before the take arms — a note played on the first
 * tick is not struck again by a placement a step later. A Live Merge count-in
 * is not the editor's (it captures clips). */
static int song_count_in_done(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (!s->ed_id || !s->aud || s->run != SONG_OFF || inst->count_in_merge) return 0;
    song_start_at(inst, s->aud_a);
    s->origin = inst->global_tick - s->from;
    s->enter = 0;
    {
        const uint32_t pos = song_pos(inst);
        s->prev_pos = pos;
        song_place_all(inst, pos, 0);
        song_ms_chase(inst, pos);
    }
    s->last_gt = inst->global_tick;
    return 1;
}
/* May track t record from a count-in? With the region clip editor open, only
 * its own track, only where that track has a clip in the region, and not an
 * Audio track on the region's own copy (an input take goes into Session
 * clips only). Without the editor: as ever. */
static int song_count_in_ok(seq8_instance_t *inst, int t) {
    const song_t *s = &inst->song;
    if (!s->ed_id || !s->aud) return 1;
    if (t != s->ed_t) return 0;
    const int i = song_rg_of(s, t, s->ed_id);
    return i >= 0 && !(inst->tracks[t].pad_mode == PAD_MODE_AUDIO && !SONG_RG_LINKED(&s->rg[t][i]));
}

/* Record armed while the song plays: the take goes into whatever the track
 * plays (a region's own clip, or its Session clip off the song). Recording
 * INTO the song as new regions comes with the recording slice. */
/* A track on a LINKED region refuses: its take would write through the link
 * into the Session clip every region linking it plays (overdub, which makes
 * the region unique first, comes later). Answered through rec_err / rec_seq
 * (the song_ms readback) as SONG_JOB_LINKED. 0 = refused. */
static int song_rec_arm(seq8_instance_t *inst, int t) {
    song_t *s = &inst->song;
    if (t < 0 || t >= NUM_TRACKS || s->run != SONG_RUNNING || ((s->off >> t) & 1u)) return 1;
    {
        const int i = song_rg_at(s, t, s->enter ? s->from : song_pos(inst));
        const int on_link = s->enter ? (i >= 0 && SONG_RG_LINKED(&s->rg[t][i]))
                                     : (((s->lnk_on >> t) & 1u) && inst->tracks[t].active_clip < NUM_CLIPS
                                        && song_cur(s, t) != SONG_RG_NONE) || (i >= 0 && SONG_RG_LINKED(&s->rg[t][i]));
        if (!on_link) return 1;
        /* the region clip editor on this track, opened on its linked clip
         * (Edit linked clip: the Session clip, every region with it) */
        if (s->ed_id && s->aud && s->ed_t == t) return 1;
    }
    s->rec_err = SONG_JOB_LINKED;
    s->rec_seq++;
    return 0;
}

/* May a Capture on track t land in clip c (tN_capture_commit,
 * tN_pa_capture_commit)? As Record there (song_rec_arm): a region's copy only
 * while the song plays it on that track — the take overdubs the copy, its
 * length kept; a linked region's Session clip, refused as Record is
 * (SONG_JOB_LINKED), never written through the link; a hidden row the song
 * is not playing on the track now, refused (SONG_JOB_COPY_IDLE). Refusals
 * answer through rec_err / rec_seq. 1 = yes. */
static int song_capture_ok(seq8_instance_t *inst, int t, int c) {
    song_t *s = &inst->song;
    if (t < 0 || t >= NUM_TRACKS || c < 0 || c >= CLIP_SLOTS) return 0;
    if (c >= NUM_CLIPS) {
        const int i = song_cur(s, t);
        if (s->run == SONG_RUNNING && inst->playing && !((s->off >> t) & 1u) && i != SONG_RG_NONE && i < s->rg_n[t]
            && !SONG_RG_LINKED(&s->rg[t][i]) && inst->tracks[t].active_clip == c)
            return 1;
        s->rec_err = SONG_JOB_COPY_IDLE;
        s->rec_seq++;
        return 0;
    }
    if (c != inst->tracks[t].active_clip) return 1;   /* (another Session clip: as any edit of it) */
    return song_rec_arm(inst, t);
}

/* The clip a track opens for editing: that region's row. Stopped, it becomes
 * the active clip. */
static void song_focus_now(seq8_instance_t *inst, int t, int i);
static void song_focus(seq8_instance_t *inst, int t, int i) {
    if (inst->playing) return;
    song_focus_now(inst, t, i);
}
/* The region clip editor's track onto its region's clip: when it opens with
 * the song off, and whenever the song lets go of the tracks (every stop and
 * end comes through song_release_tracks, the transport perhaps still winding
 * down — the song no longer plays it either way). */
static void song_ed_focus(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    const int t = s->ed_t;
    if (!s->ed_id || t >= NUM_TRACKS) return;
    const int i = song_rg_of(s, t, s->ed_id);
    if (i < 0) return;
    /* the first time the editor moves this track: the Session clip it
     * was on, to go back to when the editor closes */
    if (!((s->ed_mask >> t) & 1u)) {
        if (inst->tracks[t].active_clip < NUM_CLIPS && !((s->lnk_on >> t) & 1u))
            s->prev_clip[t] = inst->tracks[t].active_clip;
        s->ed_mask |= (uint8_t)(1u << t);
    }
    song_focus_now(inst, t, i);
}
/* The editor closed, the song off: every track it moved goes back to the
 * Session clip it was on, stopped (as song_release_tracks hands back). */
static void song_ed_close(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    s->ed_id = 0;
    /* a take still counting in was the editor's: it ends with it */
    if (inst->count_in_ticks > 0 && !inst->count_in_merge) { inst->count_in_ticks = 0; ar_cancel(inst); }
    if (s->run != SONG_OFF || inst->playing) return;      /* (the song's stop hands them back) */
    for (int t = 0; t < NUM_TRACKS; t++) {
        if (!((s->ed_mask >> t) & 1u)) continue;
        seq8_track_t *tr = &inst->tracks[t];
        const int to = s->prev_clip[t] < NUM_CLIPS ? s->prev_clip[t] : 0;
        if (tr->active_clip != to) {
            pa_switch_request(inst, t, (int)tr->active_clip, to);
            tr->active_clip = (uint8_t)to;
            pfx_sync_from_clip(tr);
        }
        song_trk_stop(tr);
    }
    s->ed_mask = 0;
    rui_touch(inst);
}
/* ---- the song's own take: a combined Audio region as ONE file ----------
 *
 * (Josh, 2026-12-02: a region clip that points at several samples cannot be
 * edited as one clip — "yes" to rendering it; "Real time, with progress"
 * where the fast render cannot run.) A composite (song_comp) is played as the
 * song plays it and recorded, then loaded as the region's own sample at its
 * exact length; its parts' rows then go (song_parts_sync).
 *
 * song_take "T a b |path": track T over steps [a, b), the song looping that
 * span in place of its loop (or the editor's), no other track placed, the
 * track's slot before its effects (Pre: they stay on the track and go on
 * sounding), muted or not. Refusals as resample_clip's (resample_err); faster
 * than real time where the host can (rs_offline_try_ex: the copy runs this
 * same key), else as it plays — the UI reads the same states either way. */
#define SONG_TAKE_MAX_STEPS ((uint32_t)RS_EXPORT_CAP_BARS * 16u)
/* The resolution a clip exactly `span` steps long plays at (the finest that
 * holds it), 0 = none can. */
static uint16_t song_bake_tps(uint32_t span) {
    const uint32_t ticks = span * (uint32_t)TICKS_PER_STEP;
    for (int k = 0; k < 6; k++)
        if (TPS_VALUES[k] >= TICKS_PER_STEP && ticks % TPS_VALUES[k] == 0 && ticks / TPS_VALUES[k] <= SEQ_STEPS)
            return TPS_VALUES[k];
    return 0;
}
/* Has every sample track t plays over [a, b) loaded? A clip still loading, or
 * whose file failed, would render as silence. */
static int song_span_loaded(const seq8_instance_t *inst, int t, uint32_t a, uint32_t b) {
    const song_t *s = &inst->song;
    for (int i = 0; i < s->rg_n[t]; i++) {
        const song_rg_t *r = &s->rg[t][i];
        if (song_rg_end(s, t, i) <= a || song_st(s, t, i) >= b) continue;
        const au_clip_t *ca = song_comp(inst, t, r);
        int cs[AU_PARTS], n = 0;
        if (ca) for (int k = 0; k < ca->npart; k++) cs[n++] = CLIP_HID0 + ca->prow[k];
        else cs[n++] = SONG_RG_LINKED(r) ? SONG_RG_SLOT(r) : CLIP_HID0 + r->row;
        for (int k = 0; k < n; k++) {
            const au_clip_t *x = &inst->au_store[t][cs[k]];
            if (x->name[0] && x->state != 2) return 0;
        }
    }
    return 1;
}
static void song_take_launch(seq8_instance_t *inst, const char *val, int offline_ok) {
    song_t *s = &inst->song;
    int tr_i = -1, t;
    unsigned a = 0, b = 0;
    const char *path = strchr(val, '|');
    midi_dest_t dst;
    sscanf(val, "%d %u %u", &tr_i, &a, &b);
    if (tr_i < 0 || tr_i >= NUM_TRACKS || b <= a || b - a > SONG_TAKE_MAX_STEPS || b > song_length(s)) {
        inst->resample_err = RS_ERR_ARGS; inst->resample_state = RS_FAILED; return;
    }
    if (rs_refuse(inst, 0, 1, 0, path)) return;
    if (s->run != SONG_OFF || s->uq.op || s->job_head != s->job_tail) {
        inst->resample_err = RS_ERR_BUSY; inst->resample_state = RS_FAILED; return;
    }
    {
        const play_fx_t *fx = &inst->tracks[tr_i].pfx;
        dst = midi_dest_resolve(fx->route, fx->slot, fx->midi_to);
    }
    if (inst->tracks[tr_i].pad_mode != PAD_MODE_AUDIO || !dst.emit || dst.route != ROUTE_SCHWUNG
            || !g_ext->capture_start_src) {
        inst->resample_err = RS_ERR_ROUTE; inst->resample_state = RS_FAILED; return;
    }
    if (!song_bake_tps(b - a)) { inst->resample_err = RS_ERR_SPAN; inst->resample_state = RS_FAILED; return; }
    /* (the host's copy loads its samples by hand before its first tick:
     * au_offline_pump; the live engine is the one that knows) */
    if (!inst->offline && !song_span_loaded(inst, tr_i, a, b)) { inst->resample_err = RS_ERR_LOADING; inst->resample_state = RS_FAILED; return; }
    const uint32_t ticks = (b - a) * (uint32_t)TICKS_PER_STEP;
    inst->resample_rt_why = RS_RT_NONE;
    if (offline_ok && rs_offline_try_ex(inst, rs_ticks_to_frames(inst, ticks), RS_SRC_PRE, tr_i, dst.slot,
                                        "song_take", val, path))
        return;
    rs_remember_armed(inst);
    inst->resample_src  = RS_SRC_PRE;
    inst->resample_move = 0;
    inst->resample_slot = dst.slot;
    for (t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].queued_clip       = -1;
        inst->tracks[t].will_relaunch     = 0;
        inst->tracks[t].pending_page_stop = 0;
    }
    inst->resample_hear   = (uint8_t)(tr_i + 1);
    inst->resample_tracks = (uint16_t)(1u << tr_i);
    /* the span loops (never the song's end, which would stop the transport
     * and cancel the take before its last block is captured) */
    if (!s->tk) { s->tk_aud = s->aud; s->tk_a = s->aud_a; s->tk_b = s->aud_b; }
    s->tk = 1;
    s->aud = 1; s->aud_a = a; s->aud_b = b;
    song_start_at(inst, a);
    s->off = (uint8_t)(((1u << NUM_TRACKS) - 1) & ~(1u << tr_i));
    rs_launch_ticks(inst, ticks, 0, 0, path);
}
/* At the transport's stop (after a take's clips come back): the loop the
 * take replaced is back. */
static void song_take_end(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (!s->tk) return;
    s->tk = 0;
    s->aud = s->tk_aud; s->aud_a = s->tk_a; s->aud_b = s->tk_b;
}

/* song_au_bake "T id span |path": track T's composite in region id — its span
 * `span` steps, played from its start (the take song_take made of it) —
 * becomes ONE clip: path (in the project's samples folder) as a Loop clip
 * exactly `span` steps long at the tempo it was taken at, its other settings
 * at their defaults. The file is loaded first; the composite (and its parts'
 * rows) goes only once it is in (song_bake_land), so a file that does not
 * load leaves the region as it was. Refused (nothing changes) unless that
 * region is still that composite and the transport is stopped. 1 = asked. */
static int song_au_bake(seq8_instance_t *inst, const char *val) {
    song_t *s = &inst->song;
    int t = -1, id = -1;
    unsigned span = 0;
    const char *path = strchr(val, '|');
    s->bk_on = 0;
    sscanf(val, "%d %d %u", &t, &id, &span);
    if (t < 0 || t >= NUM_TRACKS || id <= 0 || !span || !path || path[1] != '/') return 0;
    if (inst->playing || s->run != SONG_OFF || inst->tracks[t].pad_mode != PAD_MODE_AUDIO) return 0;
    int i = -1;
    for (int k = 0; k < s->rg_n[t]; k++) if (s->rg[t][k].id == id && !SONG_RG_LINKED(&s->rg[t][k])) i = k;
    if (i < 0) return 0;
    const song_rg_t *r = &s->rg[t][i];
    const au_clip_t *ca = song_comp(inst, t, r);
    if (!ca || ca->pspan != span || r->off || song_ln(s, t, i) < span) return 0;
    const uint16_t tps = song_bake_tps(span);
    if (!tps) return 0;
    char dir[256];
    au_samples_dir(inst, dir, sizeof dir);
    if (!dir[0]) return 0;
    const int c = CLIP_HID0 + r->row;
    au_clip_t *ac = au_slot(inst, t, c);
    au_req_t q;
    memset(&q, 0, sizeof q);
    q.kind = AU_REQ_PICK;
    q.track = (uint8_t)t; q.clip = (uint8_t)c;
    q.keep = 1;                                    /* its length as set here, not the sample's in bars */
    {
        const double bpm = inst->tracks[t].pfx.cached_bpm > 0 ? inst->tracks[t].pfx.cached_bpm : 120.0;
        q.bpm10 = (uint16_t)(bpm * 10.0 + 0.5);
    }
    snprintf(q.path, sizeof q.path, "%s", path + 1);
    snprintf(q.dir, sizeof q.dir, "%s", dir);
    q.gen = ++ac->gen;
    if (!au_req_push(inst, &q)) return 0;
    s->bk_on = 1; s->bk_t = (uint8_t)t; s->bk_c = (uint8_t)c; s->bk_gen = q.gen;
    s->bk_tps = tps; s->bk_len = (uint16_t)(span * (uint32_t)TICKS_PER_STEP / tps);
    return 1;
}
/* The loader's answer for a bake (au_apply_results, before it applies it):
 * the file is in — the composite goes, the clip is the span's length, and the
 * result is applied to it as a pick (returns 1); or it did not load, or the
 * region is no longer the composite — nothing changes (returns 0, the result
 * dropped). */
static int song_bake_land(seq8_instance_t *inst, const au_res_t *r) {
    song_t *s = &inst->song;
    const int t = r->track, c = r->clip;
    au_clip_t *ac = au_slot(inst, t, c);
    s->bk_on = 0;
    s->bake_seq++;
    if (!r->smp || !ac->npart) { s->bake_ok = 3; return 0; }
    const uint32_t gen = ac->gen;
    /* the count first, released: the save worker reads it (acquire) before the parts */
    __atomic_store_n(&ac->npart, 0, __ATOMIC_RELEASE);
    au_clip_reset(inst, t, c);                     /* (no sample of its own to let go) */
    ac->gen = gen;                                 /* (the result is this gen's) */
    clip_t *cl = &inst->tracks[t].clips[c];
    inst->note_epoch_t[t]++;
    cl->loop_start = 0;
    cl->ticks_per_step = s->bk_tps;
    cl->length = s->bk_len;
    s->bake_ok = 2;
    song_changed(inst);                            /* its parts' rows go */
    return 1;
}

static void song_focus_now(seq8_instance_t *inst, int t, int i) {
    const song_t *s = &inst->song;
    seq8_track_t *tr;
    int clip;
    if (t < 0 || t >= NUM_TRACKS || i < 0 || i >= s->rg_n[t]) return;
    /* a link opens the Session clip it plays: that IS its content */
    clip = SONG_RG_LINKED(&s->rg[t][i]) ? SONG_RG_SLOT(&s->rg[t][i]) : CLIP_HID0 + s->rg[t][i].row;
    {   /* a composite (an Audio track's combined region): what plays — its first
         * part's clip, a copy as any unique region's is */
        const au_clip_t *ca = song_comp(inst, t, &s->rg[t][i]);
        if (ca) clip = CLIP_HID0 + ca->prow[0];
    }
    tr = &inst->tracks[t];
    pa_switch_request(inst, t, (int)tr->active_clip, clip);
    tr->active_clip = (uint8_t)clip;
    tr->queued_clip = -1;
    pfx_sync_from_clip(tr);
    rui_touch(inst);
}

/* ---- song lanes -----------------------------------------------------------
 *
 * Automation of targets no track owns (master / send FX, a global macro's bus
 * legs), owned by the song and played only while it runs. Played once per
 * master step on the audio thread, through the same door as clip lanes; the
 * target goes back to its resting value when the song is not playing. */

static int song_pa_holds(const seq8_instance_t *inst, int target) {
    if (target < 0) return 0;
    for (int i = 0; i < SONG_PA_LANES; i++)
        if (inst->song.pa[i].used && inst->song.pa[i].count && inst->song.pa[i].target == target) return 1;
    return 0;
}

static song_pa_lane_t *song_pa_find(song_t *s, int target) {
    for (int i = 0; i < SONG_PA_LANES; i++)
        if (s->pa[i].used && s->pa[i].target == target) return &s->pa[i];
    return NULL;
}

static int song_pa_lower(const song_pa_lane_t *l, uint32_t k) {
    int lo = 0, hi = l->count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (l->pts[mid].tick < k) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* The lane's value at a tick: linear between points, held after the last,
 * nothing before the first (*defined = 0). */
static uint16_t song_pa_eval(const song_pa_lane_t *l, uint32_t tick, int *defined) {
    const int i = song_pa_lower(l, tick + 1);
    *defined = 0;
    if (i == 0) return 0;
    const song_pa_pt_t *a = &l->pts[i - 1];
    *defined = 1;
    if (i >= l->count) return a->val;
    const song_pa_pt_t *b = &l->pts[i];
    if (b->tick <= a->tick) return a->val;
    return (uint16_t)(a->val + ((int32_t)b->val - (int32_t)a->val) * (int64_t)(tick - a->tick)
                                / (int64_t)(b->tick - a->tick));
}

static uint32_t song_pa_tick_now(const seq8_instance_t *inst) {
    return song_pos(inst) * (TICKS_PER_STEP / SONG_PA_TICK) + inst->master_tick_in_step / SONG_PA_TICK;
}

static void song_pa_play(seq8_instance_t *inst, uint32_t pos) {
    song_t *s = &inst->song;
    const uint32_t now = pos * (TICKS_PER_STEP / SONG_PA_TICK);
    for (int i = 0; i < SONG_PA_LANES; i++) {
        song_pa_lane_t *l = &s->pa[i];
        int def;
        if (!l->used || !l->count) continue;
        const uint16_t v = song_pa_eval(l, now, &def);
        if (!def || (l->last_valid && l->last_sent == v)) continue;
        pa_emit_chain(inst, l->target, v);
        l->last_sent = v;
        l->last_valid = 1;
    }
}

static void song_pa_rest(seq8_instance_t *inst, song_pa_lane_t *l) {
    if (!l->last_valid) return;
    l->last_valid = 0;
    if (l->target < PA_MAX_TARGETS && ((inst->pa_knob_valid >> l->target) & 1u))
        pa_emit_chain(inst, l->target, inst->pa_knob[l->target]);
}

static void song_pa_rest_check(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (s->run == SONG_RUNNING && inst->playing) return;
    for (int i = 0; i < SONG_PA_LANES; i++) song_pa_rest(inst, &s->pa[i]);
}

static void song_pa_free(seq8_instance_t *inst, song_pa_lane_t *l) {
    song_pa_rest(inst, l);
    memset(l, 0, sizeof *l);
}

static int song_pa_put(seq8_instance_t *inst, int target, uint32_t tick, uint16_t val) {
    song_t *s = &inst->song;
    song_pa_lane_t *l;
    int i;
    if (target < 0) return 0;
    if (pa_owner_of(inst, target) >= 0) {
        inst->pa_owner_conflict = (uint8_t)(pa_owner_of(inst, target) + 1);
        return 0;
    }
    if (val > PA_VAL_MAX) val = PA_VAL_MAX;
    if (!(l = song_pa_find(s, target))) {
        for (i = 0; i < SONG_PA_LANES && s->pa[i].used; i++) {}
        if (i == SONG_PA_LANES) { inst->pa_store_full = PA_FULL_ENTRIES; return 0; }
        l = &s->pa[i];
        memset(l, 0, sizeof *l);
        l->target = (uint16_t)target;
        l->used = 1;
    }
    i = song_pa_lower(l, tick);
    if (i < l->count && l->pts[i].tick == tick) {
        l->pts[i].val = val;
    } else {
        if (l->count >= SONG_PA_POINTS) { inst->pa_store_full = PA_FULL_POINTS; return 0; }
        memmove(&l->pts[i + 1], &l->pts[i], (size_t)(l->count - i) * sizeof l->pts[0]);
        l->pts[i].tick = tick;
        l->pts[i].val = val;
        l->pts[i].pad = 0;
        __atomic_store_n(&l->count, (uint16_t)(l->count + 1), __ATOMIC_RELEASE);
    }
    inst->state_dirty = 1;
    return 1;
}

/* Bars inserted or removed at step `at`: points move with the song. */
static void song_pa_shift(seq8_instance_t *inst, uint32_t at, int64_t by) {
    song_t *s = &inst->song;
    const uint32_t k = at * (TICKS_PER_STEP / SONG_PA_TICK);
    const int64_t kb = by * (TICKS_PER_STEP / SONG_PA_TICK);
    for (int li = 0; li < SONG_PA_LANES; li++) {
        song_pa_lane_t *l = &s->pa[li];
        int n = 0;
        if (!l->used) continue;
        for (int i = 0; i < l->count; i++) {
            song_pa_pt_t p = l->pts[i];
            if (kb < 0 && p.tick >= k && p.tick < k + (uint32_t)(-kb)) continue;
            if (p.tick >= k) p.tick = (uint32_t)((int64_t)p.tick + kb);
            l->pts[n++] = p;
        }
        l->count = (uint16_t)n;
        if (!n) song_pa_free(inst, l);
    }
}

static int song_pa_has_data(const song_t *s) {
    for (int i = 0; i < SONG_PA_LANES; i++) if (s->pa[i].used && s->pa[i].count) return 1;
    return 0;
}

/* `"sga":"<target>|tick:val;…~<target>|…"`. Read once and bounded: the save
 * worker runs this against a live song. (Saved as "sgp" before, the key a
 * composite's part rows also use: song_sgp_find tells an older file's two
 * apart by their text.) */
static void song_pa_serialize(const seq8_instance_t *inst, FILE *fp) {
    const song_t *s = &inst->song;
    int first = 1;
    if (!song_pa_has_data(s)) return;
    fputs(",\"sga\":\"", fp);
    for (int li = 0; li < SONG_PA_LANES; li++) {
        const song_pa_lane_t *l = &s->pa[li];
        const int n = __atomic_load_n(&l->count, __ATOMIC_ACQUIRE);
        if (!l->used || n <= 0 || l->target >= PA_MAX_TARGETS) continue;
        fprintf(fp, "%s%.*s|", first ? "" : "~", PA_TARGET_LEN - 1, inst->pa_targets[l->target]);
        first = 0;
        for (int i = 0; i < n && i < SONG_PA_POINTS; i++)
            fprintf(fp, "%u:%d;", (unsigned)l->pts[i].tick, l->pts[i].val);
    }
    fputc('"', fp);
}

/* "sgp" in a file: a composite's part rows ("n.n.…", digits and dots), or
 * — written by a build before "sga" — the song lanes (they hold a '|'). A
 * file may hold both under that one key. The value of the first "sgp" of
 * that kind, or NULL. */
static const char *song_sgp_find(const char *buf, int lanes) {
    static const char K[] = "\"sgp\":\"";
    for (const char *p = strstr(buf, K); p; p = strstr(p + 1, K)) {
        const char *v = p + sizeof K - 1, *e = v;
        int bar = 0;
        while (*e && *e != '"') bar |= *e++ == '|';
        if (bar == lanes) return v;
    }
    return NULL;
}
static void song_pa_parse(seq8_instance_t *inst, const char *buf) {
    song_t *s = &inst->song;
    const char *p;
    char name[PA_TARGET_LEN];
    const uint8_t dirty = inst->state_dirty;     /* a load is not an edit */
    for (int i = 0; i < SONG_PA_LANES; i++) memset(&s->pa[i], 0, sizeof s->pa[i]);
    if (!json_str_value(buf, "sga", &p) && !(p = song_sgp_find(buf, 1))) return;
    while (*p && *p != '"') {
        int n = 0, target;
        while (*p && *p != '|' && *p != '"' && n < PA_TARGET_LEN - 1) name[n++] = *p++;
        name[n] = '\0';
        if (*p != '|') break;
        p++;
        target = pa_target_id(inst, name);
        while (*p && *p != '~' && *p != '"') {
            int tick = song_parse_num(&p);
            const int val = song_parse_next(&p, ':');
            if (*p == ';') p++;
            if (target >= 0 && tick >= 0 && val >= 0) song_pa_put(inst, target, (uint32_t)tick, (uint16_t)val);
            else if (tick < 0) break;
        }
        if (*p == '~') p++;
    }
    inst->state_dirty = dirty;
}

/* ---- verbs ------------------------------------------------------------- */

/* ---- song-wide linked regions ------------------------------------------
 *
 * Keys (all positions in master steps, 16 to a bar; an edge may be any step):
 *   song_link      "start t c"   track t's Session clip c into the song-wide
 *                                region covering step `start`, replacing what
 *                                track t had there; with no region at that
 *                                step, a new one starts there.
 *                  "start t c 1" the same, and an empty clip c is linked too
 *                                when the region exists (the region clip
 *                                editor: its length is fixed, so an empty
 *                                clip is one to fill there); the empty clip
 *                                (a unique region: its copy) takes the
 *                                region's length (song_fit_empty).
 *   song_link_row  "start row"   every track's clip in Session row `row` (a
 *                                scene) the same way; tracks with an empty
 *                                slot are left as they are.
 *   song_link_done ""            the gesture that made a region is over (the
 *                                step released): its length is fixed from here.
 *   song_len       "start len"   the region covering step `start` resized (its
 *                                entries with it); never past the next region.
 *   song_out       "pos t"       track t out of the region covering `pos`: silent
 *                                there; a new region keeps growing and fits its
 *                                longest clip left.
 * A new region lasts its longest clip (song_content_steps: a drum clip's
 * longest lane), and keeps growing to the longest clip assigned while it is
 * new — until song_link_done or any other song edit (song_out excepted). After that its length is
 * fixed: later clip-length edits never move it. A region never overlaps the
 * next one: it is clamped to the next region's start. An empty Session slot
 * adds nothing (refused SONG_JOB_EMPTY, nothing changed) — except by
 * "start t c 1" into a region that exists. A full table (SONG_JOB_REGIONS)
 * or a track with no room left (SONG_JOB_ROWS) refuses, nothing changed. A link is
 * written straight into the per-track store: no copy, no hidden row, no job.
 * Answered at once through job_err / job_seq, as a finished job is. */

/* The song-wide region covering step pos, or -1. */
static int song_sr_at(const song_t *s, uint32_t pos) {
    for (int k = 0; k < s->sr_n; k++) {
        if (pos < s->sr[k].start) return -1;
        if (pos < s->sr[k].start + s->sr[k].len) return k;
    }
    return -1;
}

/* The first song-wide region starting after pos (s->sr_n: none). */
static int song_sr_after(const song_t *s, uint32_t pos) {
    int k = 0;
    while (k < s->sr_n && s->sr[k].start <= pos) k++;
    return k;
}

static uint8_t song_sr_new_id(const song_t *s) {
    uint8_t used[256] = {0};
    for (int k = 0; k < s->sr_n; k++) used[s->sr[k].id] = 1;
    for (int id = 1; id < 256; id++) if (!used[id]) return (uint8_t)id;
    return 0;                                       /* (SONG_SR_MAX < 255: never) */
}

/* Would track t hold one more region over [a, b), after what is inside goes
 * and what spans it is split? */
static int song_track_fits(const song_t *s, int t, uint32_t a, uint32_t b) {
    int n = s->rg_n[t];
    for (int i = 0; i < s->rg_n[t]; i++) {
        const song_span_t p = song_sp(s, t, i);
        const uint32_t e = p.start + p.len;
        if (e <= a || p.start >= b) continue;
        if (p.start >= a && e <= b) n--;
        else if (p.start < a && e > b) n++;
    }
    return n + 1 <= SONG_ROWS;
}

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
    for (int k = 0; k < s->sr_n; k++) if (s->sr[k].id == id) return k;
    return -1;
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
/* What one copy takes from the song's memory. */
static size_t song_uq_cost(const seq8_instance_t *inst, int t, int src, uint32_t len, int unroll) {
    if (!unroll) return song_slot_cost(inst, t, src);
    const uint32_t cap = (len + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;   /* (as song_unroll_run sizes it) */
    size_t cost = 0;
    if (cap > SEQ_STEPS) for (int k = 0; k < CB_N; k++) cost += cb_have(k, cap > CLIP_CAP_MAX ? CLIP_CAP_MAX : cap);
    return cost;
}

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
} song_uq_plan_t;
#define SONG_UQ_PLAN (SONG_TRACKS * 2)
static song_uq_plan_t song_uq_p(int t, int src, uint32_t start, uint32_t len, uint32_t off, int row, int mode, int role) {
    song_uq_plan_t p;
    memset(&p, 0, sizeof p);
    p.t = (uint8_t)t; p.src = (uint8_t)src; p.start = start; p.len = len; p.off = off;
    p.row = (uint8_t)row; p.mode = (uint8_t)mode; p.role = (uint8_t)role;
    return p;
}
static int song_uq_plan_unrolls(const seq8_instance_t *inst, const song_uq_plan_t *p) {
    return p->mode == 2 || (p->mode == 0 && song_uq_unrolls(inst, p->t, p->src));
}
/* The planned copies: queue room and the song's memory, or why not. */
static int song_uq_room(const seq8_instance_t *inst, const song_uq_plan_t *p, int n) {
    size_t cost = 0;
    if (n + 1 > song_queue_room(&inst->song)) return SONG_JOB_QUEUE;
    for (int i = 0; i < n; i++) cost += song_uq_cost(inst, p[i].t, p[i].src, p[i].len, song_uq_plan_unrolls(inst, &p[i]));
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
    j->quiet = 1;
    j->cost = (uint32_t)song_uq_cost(inst, t, p->src, p->len, un);
    s->promised += j->cost;
    s->hold[t] |= 1ull << p->row;
    s->uq.want |= (uint8_t)(1u << t);
    s->uq.need[t]++;
    if (p->role == SONG_UQR_FIRST) s->uq.row1[t] = p->row;
    else if (p->role == SONG_UQR_STAGE) s->uq.stage[t] = p->row;
    else if (p->role == SONG_UQR_SECOND) s->uq.row2[t] = p->row;
    else s->uq.row[t] = p->row;
    s->job_head++;
}
/* A copy built: what its entry will play (a written-out copy: from its top,
 * looping, being exactly its span). */
static void song_uq_got(song_t *s, int t, int role, uint32_t off) {
    s->uq.done[t]++;
    if (role == SONG_UQR_MAIN) s->uq.off[t] = off;
    else if (role == SONG_UQR_FIRST) s->uq.off1[t] = off;
    else if (role == SONG_UQR_SECOND) s->uq.off2[t] = off;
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

/* ---- combined copies' edges ---------------------------------------------
 *
 * A Combine walks its span as the song played it, so a linked clip that
 * carried straight on across one of the span's edges, never launched there,
 * is kept on the copy (song_edge_t, song_rg_t.e): the copy goes on from that
 * clip at its start (cin), and the clip from the copy at its end (cout), with
 * no launch between them, as they did. Everything about those edges is here:
 *   whether a track goes on across one (song_edge_cont, song_edge_cont_now)
 *   and where a link's chain is (song_chain_pos), crossing one playing
 *   through (song_edge_go_on, song_edge_hits), the pad pressure held into the
 *   clip the span's last launch put on (cat: song_at_hold, song_at_onto),
 *   what a Combine keeps (song_comb_edge, song_edge_keep), a Session cut
 *   moving the clip an edge names (song_edge_moved), and the save's edge
 *   suffix (song_edge_save, song_edge_load). */

/* A combined copy's edge (song_edge_t.cin / cout): before the Combine, a
 * linked region's clip carried straight on across it, never launched there.
 * Does region i of track t go on so from region i - 1? The copy at i from the
 * Session clip the link before it plays (cin: the link still that slot, its
 * clip still where the span began, the copy still from its start), or the
 * link at i from the copy before it (cout: the copy still ending where the
 * span did, the clip at the place the chain had reached). A cout edge gives
 * *el and *e0 (ticks): where the chain is in the clip there, and where it was
 * launched — its Iter counts from that launch. Not an Audio track (its
 * sample carries itself: song_au_continues). */
static int song_edge_cont(const seq8_instance_t *inst, int t, int i, uint32_t *el, uint32_t *e0) {
    const song_t *s = &inst->song;
    if (t < 0 || t >= SONG_TRACKS || i < 1 || i >= s->rg_n[t]) return 0;
    const seq8_track_t *tr = &inst->tracks[t];
    const song_rg_t *a = &s->rg[t][i - 1], *b = &s->rg[t][i];
    if (tr->pad_mode == PAD_MODE_AUDIO) return 0;
    const song_span_t ap = song_sp(s, t, i - 1);
    if (ap.start + ap.len != song_st(s, t, i)) return 0;
    if (!SONG_RG_LINKED(b) && b->e.cin && SONG_RG_LINKED(a) && a->lnk == b->e.cin && b->off == b->e.ca)
        return song_same_place(tr, SONG_RG_SLOT(a), (a->off + ap.len) * (uint32_t)TICKS_PER_STEP,
                               b->e.cq * (uint32_t)TICKS_PER_STEP);
    if (SONG_RG_LINKED(b) && !SONG_RG_LINKED(a) && a->e.cout && a->e.cout == b->lnk && a->off + ap.len == a->e.cb
        && song_same_place(tr, SONG_RG_SLOT(b), a->e.ce * (uint32_t)TICKS_PER_STEP, b->off * (uint32_t)TICKS_PER_STEP)) {
        if (el) *el = a->e.ce * (uint32_t)TICKS_PER_STEP;
        if (e0) *e0 = a->e.c0 * (uint32_t)TICKS_PER_STEP;
        return 1;
    }
    return 0;
}

/* Where linked region k of track t's clip is at the region's start, and
 * where the chain it is part of launched it (ticks): its own offset when it
 * launches, else counted on from the chain's launch — through links carrying
 * on, and through a combined copy's edge. Its passes (Iter) count from the
 * launch. */
static void song_chain_pos(const seq8_instance_t *inst, int t, int k, uint32_t *el, uint32_t *e0) {
    const song_t *s = &inst->song;
    uint32_t acc = 0, cel, c0;
    for (;;) {
        if (song_link_cont(inst, t, k)) { acc += song_ln(s, t, k - 1) * (uint32_t)TICKS_PER_STEP; k--; continue; }
        if (SONG_RG_LINKED(&s->rg[t][k]) && song_edge_cont(inst, t, k, &cel, &c0)) { *el = cel + acc; *e0 = c0; return; }
        *e0 = s->rg[t][k].off * (uint32_t)TICKS_PER_STEP;
        *el = *e0 + acc;
        return;
    }
}

/* ...and is track t, playing region i - 1 through to region i, on such an
 * edge now? */
static int song_edge_cont_now(const seq8_instance_t *inst, int t, int i) {
    const song_t *s = &inst->song;
    if (i < 1 || i >= s->rg_n[t] || song_cur(s, t) != (uint8_t)(i - 1) || ((s->replace >> t) & 1u)
        || !inst->tracks[t].clip_playing) return 0;
    const song_rg_t *a = &s->rg[t][i - 1];
    if (s->cur_start[t] != song_st(s, t, i - 1) || (SONG_RG_LINKED(a) ? s->cur_lnk[t] != a->lnk : (s->cur_lnk[t] || s->cur_row[t] != a->row)))
        return 0;
    return song_edge_cont(inst, t, i, NULL, NULL);
}

/* The pad pressure track t last sent is not given back at a launch of clip
 * c (at_auto_release): each of c's lanes takes what the lane of its key
 * last sent, as if c had been on all along. */
static void song_at_onto(seq8_track_t *tr, int c) {
    uint8_t ls[AT_MAX_LANES];
    memset(ls, 0xFF, sizeof ls);
    if (tr->at_last_clip < CLIP_SLOTS) {
        const at_auto_t *oa = at_r(tr, tr->at_last_clip), *na = at_r(tr, c);
        for (int l = 0; l < AT_MAX_LANES; l++) {
            if (na->pitch[l] == AT_LANE_FREE) continue;
            for (int m = 0; m < AT_MAX_LANES; m++)
                if (oa->pitch[m] == na->pitch[l]) { ls[l] = tr->at_last_sent[m]; break; }
        }
    }
    memcpy(tr->at_last_sent, ls, sizeof ls);
    tr->at_last_clip = (uint8_t)c;
}

/* Track t's pressure was last sent by a combined copy whose span's last
 * launch put Session clip c on (song_edge_t.cat), and c launches again: live
 * the same clip launched again held its pressure, so the copy's goes on. */
static void song_at_hold(seq8_instance_t *inst, int t, int c) {
    const song_t *s = &inst->song;
    seq8_track_t *tr = &inst->tracks[t];
    if (t >= SONG_TRACKS || tr->at_last_clip < CLIP_HID0 || tr->at_last_clip >= CLIP_SLOTS || c >= NUM_CLIPS) return;
    const int i = song_rg_on_clip(s, t, tr->at_last_clip);
    if (i < 0) return;
    const song_rg_t *r = &s->rg[t][i];
    if (r->e.cat == c + 1 && r->off + song_ln(s, t, i) == r->e.cb) song_at_onto(tr, c);
}

/* The ratchet hits clip cl (a drum lane's: lane l, else 0xFF) still had to
 * play when the chain reached el (ticks from its top; e0 its launch's): the
 * notes it fired in the step before, as playback fires them, each hit due
 * from here queued (ratchet_pending) — a BAKED copy before could not hold
 * them past its end. pp is put back. */
static void song_edge_hits(seq8_instance_t *inst, seq8_track_t *tr, clip_t *cl, uint8_t l, int q, uint32_t el, uint32_t e0) {
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t cyc = (uint32_t)playback_cycle_steps(cl->playback_dir, cl->playback_audio_reverse, cl->length) * tps;
    const int8_t keep_pp = cl->pp_dir_state;
    for (uint32_t d = tps; d >= 1; d--) {
        if (d > el - e0) continue;                /* (before the chain's launch: nothing fired) */
        uint16_t st, tis; int8_t pp;
        clip_anchor_pos(cl, el - d, &st, &pp, &tis);
        cl->pp_dir_state = pp;
        const uint32_t cct = playback_audible_cct(cl, st, tis);
        const uint32_t cycle = cyc ? (el - d) / cyc - e0 / cyc : 0;
        for (uint16_t ni = 0; ni < cl->note_count; ni++) {
            const note_t *n = &cl->notes[ni];
            if (!n->active || note_audio_reverse_cmp_tick(n, cl, q) != cct) continue;
            const uint16_t sidx = note_step(n->tick, cl->cap, (uint16_t)tps);
            const uint32_t r = cl->step_ratchet[sidx];
            if (r < 2) continue;
            uint32_t rng = 0;
            if (cl->step_iter[sidx] && !step_trig_pass(cl, sidx, cycle, &rng)) continue;
            const uint32_t sub = tps / r ? tps / r : 1;
            for (uint32_t k = 1; k < r && tr->ratchet_pending_count < 24; k++) {
                if (k * sub < d) continue;        /* (played before the edge) */
                const int ri = (int)tr->ratchet_pending_count++;
                memset(&tr->ratchet_pending[ri], 0, sizeof tr->ratchet_pending[ri]);
                tr->ratchet_pending[ri].pitch = n->pitch;
                tr->ratchet_pending[ri].vel = n->vel;
                tr->ratchet_pending[ri].ticks_until_fire = (uint16_t)(k * sub - d + 1u);   /* (counted down from the next tick) */
                tr->ratchet_pending[ri].gate = (uint16_t)sub;
                tr->ratchet_pending[ri].lane_idx = l;
                tr->ratchet_pending[ri].xvg = 100;
                if (tr->pad_mode == PAD_MODE_SLICER && n->pitch >= AU_NOTE_BASE && n->pitch - AU_NOTE_BASE < AU_MAX_SLICES) {
                    tr->ratchet_pending[ri].xon = 1;
                    tr->ratchet_pending[ri].xrev = (uint8_t)(cl->step_xrev[sidx] <= AU_SDIR_REV ? cl->step_xrev[sidx] : AU_SDIR_SLICE);
                    tr->ratchet_pending[ri].xsemi = (int8_t)cl->step_xsemi[sidx];
                    tr->ratchet_pending[ri].xstart = cl->step_xstart[sidx]; tr->ratchet_pending[ri].xlen = cl->step_xlen[sidx];
                }
            }
        }
    }
    cl->pp_dir_state = keep_pp;
}

/* Track t crosses a combined copy's edge (song_edge_cont) playing through:
 * it goes on into region i's clip as the clip carried on before the
 * Combine — a live copy: nothing the track has under way is touched (it
 * plays the regions' effects live); a BAKED copy (song_edge_t.bk) hands over
 * as any written-in copy does, what sounds ringing on and the ratchet hits
 * the copy before could not hold queued. A table groove's early claims hold,
 * its Program is not sent, the pressure it holds is not sent back to 0, and
 * a link's Iter counts from the chain's launch. */
static void song_edge_go_on(seq8_instance_t *inst, int t, int i) {
    song_t *s = &inst->song;
    seq8_track_t *tr = &inst->tracks[t];
    const song_rg_t *r = &s->rg[t][i];
    const int was = song_cur(s, t);
    const int baked = r->e.bk || (was != SONG_RG_NONE && was < s->rg_n[t] && s->rg[t][was].e.bk);
    uint32_t el, e0;
    int c;
    if (baked) song_tail_at_end(inst, t, song_st(s, t, i));
    if (SONG_RG_LINKED(r)) { song_chain_pos(inst, t, i, &el, &e0); c = SONG_RG_SLOT(r); }
    else { c = CLIP_HID0 + r->row; el = e0 = r->off * (uint32_t)TICKS_PER_STEP; }
    clip_t *nc = &tr->clips[c];
    const int16_t p = nc->program, bm = nc->bank_msb, bl = nc->bank_lsb;
    const int oldc = tr->active_clip;
    const uint8_t ntok = tr->early_tok_n;
    memcpy(inst->song_tok_keep, tr->early_tok, sizeof inst->song_tok_keep);
    /* a live copy hands nothing off: it holds what the regions played, so
     * what the track has under way — notes, ratchet hits, echoes, what an
     * arpeggiator holds — goes on as it did across the span's edge */
    /* a drum copy baked only in some lanes: the lanes kept live go on as
     * live, their ratchet hits still due kept (the hand-off would drop them) */
    uint64_t bkn[2] = { 0, 0 };                   /* the notes whose lanes were baked (a drum copy) */
    int nkeep = 0;
    static __typeof__(tr->ratchet_pending[0]) keep[24];
    if (baked && tr->pad_mode == PAD_MODE_DRUM) {
        const song_rg_t *cp = !SONG_RG_LINKED(r) ? r : (was != SONG_RG_NONE && was < s->rg_n[t]) ? &s->rg[t][was] : NULL;
        const drum_clip_t *cd = cp && !SONG_RG_LINKED(cp) ? tr->drum_clips[CLIP_HID0 + cp->row] : NULL;
        for (int l = 0; cd && l < DRUM_LANES; l++) {
            if (!dl_owned(cd, l)) continue;
            const clip_t *lc = &dl_r(cd, l)->clip;
            for (uint16_t k = 0; k < lc->note_count; k++)
                if (lc->notes[k].active && (lc->notes[k].pad[1] & (FL_PAD_KEY | FL_PAD_OWN))) {
                    const uint8_t mn = dl_r(cd, l)->midi_note & 0x7F;
                    bkn[mn >> 6] |= 1ull << (mn & 63);
                    break;
                }
        }
        for (int k = 0; k < (int)tr->ratchet_pending_count; k++) {
            const uint8_t pn = tr->ratchet_pending[k].pitch & 0x7F;
            if (!((bkn[pn >> 6] >> (pn & 63)) & 1u)) keep[nkeep++] = tr->ratchet_pending[k];
        }
    }
    if (baked) song_carry_hand_off(inst, tr);    /* (a baked one: what sounds rings on, as at any edge) */
    nc->program = nc->bank_msb = nc->bank_lsb = -1;
    track_launch_at(inst, t, c, el);
    nc->program = p; nc->bank_msb = bm; nc->bank_lsb = bl;
    song_uq_claims(inst, t, oldc, c, el, ntok);
    song_at_onto(tr, c);
    if (el != e0) song_set_passes(tr, c, el, e0);   /* its passes since the chain launched it */
    if (baked && SONG_RG_LINKED(r) && el > e0) { /* the hits the baked copy before could not hold */
        if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[c]) {
            drum_clip_t *dc = tr->drum_clips[c];
            for (int l = 0; l < DRUM_LANES; l++)
                if (dl_owned(dc, l)) song_edge_hits(inst, tr, &dl_rt(dc, l)->clip, (uint8_t)l, dl_r(dc, l)->pfx_params.quantize, el, e0);
        } else if (tr->pad_mode != PAD_MODE_DRUM && !(tr->pad_mode == PAD_MODE_SLICER && nc->pfx_params.rmx_on))
            song_edge_hits(inst, tr, nc, 0xFF, tr->pfx.quantize, el, e0);
    }
    if (baked && tr->pad_mode == PAD_MODE_DRUM) {
        /* a lane kept live: its own hits still due, not those worked out for
         * a baked one */
        int n = 0;
        for (int k = 0; k < (int)tr->ratchet_pending_count; k++) {
            const uint8_t pn = tr->ratchet_pending[k].pitch & 0x7F;
            if ((bkn[pn >> 6] >> (pn & 63)) & 1u) tr->ratchet_pending[n++] = tr->ratchet_pending[k];
        }
        for (int k = 0; k < nkeep && n < 24; k++) tr->ratchet_pending[n++] = keep[k];
        tr->ratchet_pending_count = (uint8_t)n;
    }
    song_cur_on(s, t, i, SONG_RG_LINKED(r) ? SONG_RG_NONE : r->row, r->lnk, song_st(s, t, i));
}


/* The edges a Combine of [a, b) keeps on track t's copy (song_comb_apply,
 * before the regions go): where the region at a carried on from a link
 * before it (cin), the clip the span's last launch put on (cat), and where
 * the last region's clip carried on into a link after b (cout) — each
 * through a combined copy's own edge, combined again, too. *e all zero when
 * none; cb is the span either way. */
static void song_comb_edge(const seq8_instance_t *inst, int t, uint32_t a, uint32_t b, song_edge_t *e) {
    const song_t *s = &inst->song;
    int f = -1, l = -1;
    memset(e, 0, sizeof *e);
    for (int i = 0; i < s->rg_n[t]; i++) {
        if (song_rg_end(s, t, i) <= a || song_st(s, t, i) >= b) continue;
        if (f < 0) f = i;
        l = i;
    }
    if (f < 0) return;
    e->cb = b - a;
    if (song_st(s, t, f) == a && song_link_cont(inst, t, f)) {
        e->cin = s->rg[t][f].lnk;
        e->cq = s->rg[t][f].off;
    } else if (song_st(s, t, f) == a && !SONG_RG_LINKED(&s->rg[t][f]) && song_edge_cont(inst, t, f, NULL, NULL)) {
        e->cin = s->rg[t][f].e.cin;                /* a combined copy's own edge, combined again */
        e->cq = s->rg[t][f].e.cq;
    }
    /* the clip the span's last launch put on */
    if (SONG_RG_LINKED(&s->rg[t][l])) e->cat = s->rg[t][l].lnk;
    if (song_rg_end(s, t, l) == b && SONG_RG_LINKED(&s->rg[t][l]) && song_link_cont(inst, t, l + 1)) {
        uint32_t el, e0;
        song_chain_pos(inst, t, l, &el, &e0);
        e->cout = s->rg[t][l].lnk;
        e->ce = el / (uint32_t)TICKS_PER_STEP + song_ln(s, t, l);
        e->c0 = e0 / (uint32_t)TICKS_PER_STEP;
    } else if (song_rg_end(s, t, l) == b && !SONG_RG_LINKED(&s->rg[t][l]) && song_edge_cont(inst, t, l + 1, NULL, NULL)) {
        e->cout = s->rg[t][l].e.cout;              /* a combined copy's own edge, combined again */
        e->ce = s->rg[t][l].e.ce;
        e->c0 = s->rg[t][l].e.c0;
    }
}

/* The combined copy's edges: those song_comb_edge kept (only when it kept
 * one — else none, not even the span), and whether it was baked. */
static void song_edge_keep(song_edge_t *e, const song_edge_t *kept, int baked) {
    if (kept->cin || kept->cout || kept->cat) {
        e->cin = kept->cin; e->cq = kept->cq; e->ca = 0; e->cb = kept->cb;
        e->cout = kept->cout; e->ce = kept->ce; e->c0 = kept->c0; e->cat = kept->cat;
    }
    e->bk = (uint8_t)baked;
}

/* A Session cut from slot `from` to `to` (song_lnk_move): an edge into or
 * out of that clip follows it. Did one? (cat stays: it names the clip as
 * the span's last launch put it on.) */
static int song_edge_moved(song_edge_t *e, int from, int to) {
    int hit = 0;
    if (e->cin == from + 1)  { e->cin = (uint8_t)(to + 1); hit = 1; }
    if (e->cout == from + 1) { e->cout = (uint8_t)(to + 1); hit = 1; }
    return hit;
}

/* The save: an entry's edge suffix, ":cin:cq:ca:cb:cout:ce:c0:cat" (cat's
 * top bit: baked), written only for a combined copy with an edge, pressure
 * held past its end, or baked (song_serialize). */
static void song_edge_save(FILE *fp, const song_edge_t *e) {
    if (e->cin || e->cout || e->cat || e->bk)
        fprintf(fp, ":%d:%u:%u:%u:%d:%u:%u:%d", e->cin, (unsigned)e->cq, (unsigned)e->ca, (unsigned)e->cb,
                e->cout, (unsigned)e->ce, (unsigned)e->c0, e->cat | (e->bk ? 0x80 : 0));   /* (baked: cat's top bit) */
}

/* ...and loaded (song_parse: a copy's, the suffix's eight fields, zero when
 * absent): kept only when the slots it names can be (a build before baking
 * keeps the region, not its edges). */
static void song_edge_load(song_edge_t *e, const int ce[8]) {
    const int bk = (ce[7] & 0x80) != 0, cat = ce[7] & 0x7F;
    if (ce[0] <= NUM_CLIPS && ce[4] <= NUM_CLIPS && cat <= NUM_CLIPS) {
        e->cin = (uint8_t)ce[0]; e->cq = (uint32_t)ce[1]; e->ca = (uint32_t)ce[2]; e->cb = (uint32_t)ce[3];
        e->cout = (uint8_t)ce[4]; e->ce = (uint32_t)ce[5]; e->c0 = (uint32_t)ce[6]; e->cat = (uint8_t)cat;
        e->bk = bk != 0;
    }
}

/* ---- (end of combined copies' edges) ------------------------------------ */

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

/* Clear [a, b) song-wide, as an overwrite does: regions inside go, regions
 * across an edge are cut, a region across the whole range splits in two, the
 * second a region of its own (a unique one's halves share a new row index). */
static void song_sr_clear(seq8_instance_t *inst, uint32_t a, uint32_t b) {
    song_t *s = &inst->song;
    song_sr_t add;
    int have = 0;
    uint8_t old = 0;
    song_sr_cut_kept(s, a, b);                   /* (a kept region: it does not go by losing entries) */
    for (int k = 0; k < s->sr_n; k++) {
        song_sr_t w = s->sr[k];
        const uint32_t e = w.start + w.len;
        if (w.start < a && e > b) {
            add = song_sr_split(&w, a, b);
            have = 1; old = w.id;
        } else if (w.start < a && e > a) {
            w.len = a - w.start;
        } else if (w.start >= a && w.start < b && e > b) {
            w = song_sr_from(&w, b);
        }                                        /* inside: its entries go, reconcile drops it */
        song_sr_set(s, k, &w);
    }
    for (int t = 0; t < SONG_TRACKS; t++) (void)song_clear_range_track(inst, t, a, b);
    if (!have) return;
    add.id = song_sr_new_id(s);
    song_sr_put(s, &add);
    song_sr_rejoin(s, old, b, add.id);
}

/* Can region k be pasted at `at` (mode 0 overwrite, 1 extend), the source
 * going (cut) or not? Everything a paste needs, checked before anything
 * changes. */
static int song_paste_err(const seq8_instance_t *inst, int k, uint32_t at, int mode, int cut) {
    const song_t *s = &inst->song;
    const song_sr_t *w = &s->sr[k];
    const uint32_t L = w->len;
    int newu = (w->flags & SONG_SR_UNIQUE) && !cut;
    if ((uint64_t)at + L > SONG_MAX_STEPS) return SONG_JOB_BARS;
    if (mode == 1 && (uint64_t)song_length(s) + L > SONG_MAX_STEPS) return SONG_JOB_BARS;
    for (int x = 0; x < s->sr_n; x++) {
        if (cut && x == k) continue;
        const uint32_t a = s->sr[x].start, e = a + s->sr[x].len;
        const int across = mode == 1 ? (a < at && e > at) : (a < at && e > at + L);
        if (across && (s->sr[x].flags & SONG_SR_UNIQUE)) newu++;
    }
    if (song_uq_full(s, newu, newu)) return SONG_JOB_UFULL;
    if (s->sr_n + 2 > SONG_SR_MAX) return SONG_JOB_REGIONS;
    {
        const int e = mode == 1 ? song_shift_err(inst, -1, at, (int64_t)L) : song_split_err_m(inst, 0xFF, at, at + L);
        if (e) return e;
    }
    for (int t = 0; t < SONG_TRACKS; t++) if (s->rg_n[t] + 2 > SONG_ROWS) return SONG_JOB_ROWS;
    return SONG_JOB_OK;
}

/* Paste the song-wide region `id` (as asked: start a, len L) at `at`: mode 0
 * overwrites [at, at + L) (a region it lands partway into is cut or split),
 * 1 extends — everything from `at` moves right by L first (ripple; a region
 * across `at` splits). The pasted region links what the source links (the
 * same slots, the same phase); a unique one's copies are rows[t], built for
 * it. cut: the source goes, its gap left, and its entries — rows and all —
 * are what lands. Checked first (song_paste_err). */
/* The source of a paste as it is now: the region and each track's entry. */
static int song_paste_capture(const song_t *s, uint8_t id, uint32_t a, uint32_t L, song_sr_t *w, song_pl_t *e) {
    const int k = song_sr_id(s, id);
    if (k < 0 || s->sr[k].start != a || s->sr[k].len != L) return SONG_JOB_MOVED;
    *w = s->sr[k];
    memset(e, 0, sizeof(song_pl_t) * SONG_TRACKS);
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((w->tracks >> t) & 1u)) continue;
        const int i = song_rg_of(s, t, id);
        if (i < 0) return SONG_JOB_MOVED;
        e[t] = song_pl(s, t, i);
    }
    return SONG_JOB_OK;
}
/* ...and it, placed (song_paste_apply). */
static void song_paste_place(seq8_instance_t *inst, const song_sr_t *w, const song_pl_t *e, uint32_t at, int mode,
                             int cut, const uint8_t *rows) {
    song_t *s = &inst->song;
    const uint32_t L = w->len;
    if (cut) {                                   /* out of the store, its rows kept for the paste */
        for (int t = 0; t < SONG_TRACKS; t++) {
            if (!((w->tracks >> t) & 1u)) continue;
            const int i = song_rg_of(s, t, w->id);
            if (i < 0) continue;
            if (!SONG_RG_LINKED(&e[t].r)) s->hold[t] |= 1ull << e[t].r.row;
            song_rg_remove(inst, t, i, 0);
        }
        { const int k = song_sr_id(s, w->id); if (k >= 0) song_sr_remove(s, k); }
    }
    if (mode == 1) (void)song_shift(inst, -1, at, (int64_t)L);
    else song_sr_clear(inst, at, at + L);
    {
        song_sr_t nw = *w;
        nw.start = at;
        nw.id = song_sr_new_id(s);
        song_sr_put(s, &nw);
        for (int t = 0; t < SONG_TRACKS; t++) {
            if (!((w->tracks >> t) & 1u)) continue;
            song_pl_t r = e[t];
            if (cut && !SONG_RG_LINKED(&r.r)) s->hold[t] &= ~(1ull << r.r.row);
            if (rows && !SONG_RG_LINKED(&r.r)) r.r.row = rows[t];
            r.start = at;
            r.r.id = nw.id;
            song_rg_insert(s, t, &r);
        }
    }
}

/* Paste the song-wide region `id` (as asked: start a, len L) at `at`: mode 0
 * overwrites [at, at + L) (a region it lands partway into is cut or split),
 * 1 extends — everything from `at` moves right by L first (ripple; a region
 * across `at` splits). The pasted region links what the source links (the
 * same slots, the same phase); a unique one's copies are rows[t], built for
 * it. cut: the source goes, its gap left, and its entries — rows and all —
 * are what lands. Checked first (song_paste_err). */
static int song_paste_apply(seq8_instance_t *inst, uint8_t id, uint32_t a, uint32_t L, uint32_t at, int mode,
                            int cut, const uint8_t *rows) {
    song_sr_t w;
    song_pl_t e[SONG_TRACKS];
    const int err = song_paste_capture(&inst->song, id, a, L, &w, e);
    if (err) return err;
    song_paste_place(inst, &w, e, at, mode, cut, rows);
    return SONG_JOB_OK;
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
    y.id = song_sr_new_id(s);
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
/* The edit under way, applied (its copies all built): SONG_JOB_OK, or why
 * not — nothing changed then. */
static int song_uq_apply(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_uq_t *q = &s->uq;
    if (q->op == SONG_UQ_COMBINE) return song_comb_apply(inst);   /* (no one region to find: a range) */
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
        nw.id = song_sr_new_id(s);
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
        if (q->ekind == SONG_UQE_INS && (uint64_t)song_length(s) + q->at > SONG_MAX_STEPS) return SONG_JOB_BARS;
        song_uq_shape(inst, old, &yid);
        if (q->ekind == SONG_UQE_CLR) {
            for (int t = 0; t < SONG_TRACKS; t++) (void)song_clear_range_track(inst, t, q->xa, q->xb);
            song_sr_cut_kept(s, q->xa, q->xb);
        }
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
        /* its entry: where the clip was launched — a link carried straight
         * on from the one before it (a split's or an insert's second half)
         * was entered where that chain began (an Audio clip's sample runs
         * from there) */
        int c = i;
        while (song_link_cont(inst, t, c)) c--;
        p[n++].foff = s->rg[t][c].off;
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
    add.id = song_sr_new_id(s);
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
                p[n++].foff = r->off;
                p[n++] = song_uq_p(t, CLIP_HID0 + hs, cut, end - cut, d, h2, 2, SONG_UQR_MAIN);
            } else                               /* (Audio, or an empty clip: copied, its phase carried on) */
            {
                p[n] = song_uq_p(t, SONG_RG_SLOT(r), cut, end - cut, r->off + d, h2, 1, SONG_UQR_MAIN);
                p[n++].foff = r->off;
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

/* ---- Combine ---------------------------------------------------------------
 *
 * Two held regions, and everything between them, made ONE unique region
 * from the first one's start to the last one's end: every track a copy of
 * its own in one hidden row index, gaps between the regions silent, and
 * every play effect (NOTE FX, HARMONY, DELAY, SEQ ARP) written into the
 * notes — BAKED. A linked region is walked from its Session clip, read and
 * never written; a unique one from its row. Each track's copy is Flatten's
 * range form (seq8_flatten.c), a song job of its own built into rows held
 * for it; then one swap puts the region in on every track at once, or — any
 * copy refused, the range changed meanwhile, or the transport started — lets
 * every row go and changes nothing. Only with the transport stopped (Josh,
 * 2026-11-30): the UI takes no input while it runs. */

/* A clip as the bake reads it, folded into h: its notes, steps, play
 * effects, Program, its drum lanes, its cc lanes' and pressure's points (an
 * Audio clip: its settings). Never what playback moves (its pass counters). */
#define CBH(v) (h = song_fnv1a(h, (uint32_t)(v)))
static uint32_t song_clip_sig1(const clip_t *c, uint32_t h) {
    CBH(c->length); CBH(c->loop_start); CBH(c->ticks_per_step);
    CBH((uint32_t)c->playback_dir << 8 | c->playback_audio_reverse); CBH(c->note_count);
    CBH((uint32_t)(uint16_t)c->program | (uint32_t)(uint16_t)c->bank_msb << 16); CBH((uint16_t)c->bank_lsb);
    for (int i = 0; i < c->note_count; i++) {
        const note_t *n = &c->notes[i];
        CBH(n->tick); CBH((uint32_t)n->gate | (uint32_t)n->pitch << 16 | (uint32_t)n->vel << 24); CBH(n->active);
    }
    const uint32_t ns = (uint32_t)c->loop_start + c->length < c->cap ? (uint32_t)c->loop_start + c->length : c->cap;
    for (uint32_t k = 0; k < ns; k++) {
        CBH((uint32_t)c->step_iter[k] | (uint32_t)c->step_random[k] << 8 | (uint32_t)c->step_ratchet[k] << 16);
        CBH((uint32_t)c->step_xrev[k] | (uint32_t)c->step_xsemi[k] << 8 | (uint32_t)c->step_xstart[k] << 16
            | (uint32_t)c->step_xlen[k] << 24);
    }
    const uint8_t *p = (const uint8_t *)&c->pfx_params;
    for (size_t k = 0; k < sizeof c->pfx_params; k++) CBH(p[k]);
    for (int k = 0; k < NUM_TRACKS; k++) CBH((uint32_t)c->cond_resp[k] | (uint32_t)(uint8_t)c->cond_oct[k] << 8 | (uint32_t)c->cond_when[k] << 16);
    CBH(c->cond_lock);
    return h;
}
/* An empty clip made for a region by the region clip editor's switch takes
 * the region's length, as far as the clip holds (Josh, 2026-12-02: "default
 * length for newly created clip should be region length"); from there it is
 * any clip's length to change. Only a clip that is new to the song: a unique
 * region's copy always; a linked Session clip only while it is still as a
 * fresh clip is (its default length, no region linking it) — one the user
 * sized, or another region plays, keeps its length. A drum clip's every lane,
 * all or none. An Audio or Slicer clip's length is its recording: left alone.
 * Lengths in each clip's own steps (its resolution), so it spans the region. */
static int song_fit_wants(const seq8_instance_t *inst, int t, int c, int session) {
    const seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode == PAD_MODE_AUDIO || tr->pad_mode == PAD_MODE_SLICER) return 0;
    if (song_slot_has_content(inst, t, c)) return 0;
    if (!session) return 1;
    const clip_t *cl = &tr->clips[c];
    if (cl->length != SEQ_STEPS_DEFAULT || cl->ticks_per_step != TICKS_PER_STEP || cl->loop_start) return 0;
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[c])
        for (int l = 0; l < DRUM_LANES; l++) {
            const clip_t *lc = &dl_r(tr->drum_clips[c], l)->clip;
            if (lc->length != SEQ_STEPS_DEFAULT || lc->ticks_per_step != TICKS_PER_STEP || lc->loop_start) return 0;
        }
    for (int i = 0; i < inst->song.rg_n[t]; i++)
        if (SONG_RG_LINKED(&inst->song.rg[t][i]) && SONG_RG_SLOT(&inst->song.rg[t][i]) == c) return 0;
    return 1;
}
/* What the fit needs to be had at once: a drum clip's lanes (and a drum clip,
 * if the slot has none). */
static int song_fit_ready(const seq8_instance_t *inst, int t, int c) {
    const seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode != PAD_MODE_DRUM) return 1;
    const drum_clip_t *dc = tr->drum_clips[c];
    uint32_t have = inst->lane_ring_head - inst->lane_ring_tail, want = 0;
    for (const lane_blk_t *b = inst->lane_free; b && have < DRUM_LANES; b = b->free_next) have++;
    for (int l = 0; l < DRUM_LANES; l++) want += (uint32_t)!(dc && dl_owned(dc, l));
    if (have < want) return 0;
    return dc || inst->dc_ring_tail != __atomic_load_n(&inst->dc_ring_head, __ATOMIC_ACQUIRE);
}
static uint16_t song_fit_steps(const clip_t *cl, uint32_t len) {
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t m = cl->cap > cl->loop_start ? cl->cap - cl->loop_start : 1u;
    uint32_t n = (len * TICKS_PER_STEP + tps - 1) / tps;
    if (n < 1) n = 1;
    return (uint16_t)(n < m ? n : m);
}
/* (song_fit_wants and song_fit_ready said yes) */
static void song_fit_empty(seq8_instance_t *inst, int t, int c, uint32_t len) {
    seq8_track_t *tr = &inst->tracks[t];
    const int live = c == (int)tr->active_clip;
    if (!len) return;
    if (tr->pad_mode == PAD_MODE_DRUM) {
        drum_clip_t *dc = tr->drum_clips[c];
        if (!dc) {
            if (!(dc = dc_ring_take(inst))) return;      /* (song_fit_ready: never) */
            __atomic_store_n(&tr->drum_clips[c], dc, __ATOMIC_RELEASE);
        }
        for (int l = 0; l < DRUM_LANES; l++) {
            drum_lane_t *dl = dl_w(inst, dc, l);
            if (!dl) continue;                            /* (song_fit_ready: never) */
            dl->clip.length = song_fit_steps(&dl->clip, len);
            if (!live) continue;                          /* (the lane playheads are the playing clip's) */
            const uint16_t le = (uint16_t)(dl->clip.loop_start + dl->clip.length);
            if (tr->drum_current_step[l] < dl->clip.loop_start || tr->drum_current_step[l] >= le)
                tr->drum_current_step[l] = dl->clip.loop_start;
            if (inst->playing) drum_lane_anchor_dc(inst, tr, dc, l);
        }
    }
    {
        clip_t *cl = &tr->clips[c];
        cl->length = song_fit_steps(cl, len);
        if (live) {                                       /* as the length key does */
            const uint16_t le = (uint16_t)(cl->loop_start + cl->length);
            if (tr->current_step < cl->loop_start || tr->current_step >= le) tr->current_step = cl->loop_start;
            if (inst->playing) {
                const uint16_t mtps = cl->ticks_per_step > 0 ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
                const uint32_t el = (uint32_t)inst->global_tick * (uint32_t)TICKS_PER_STEP + (uint32_t)inst->master_tick_in_step;
                tr->current_step = (uint16_t)(cl->loop_start + ((el / mtps) % cl->length));
                tr->tick_in_step = (uint16_t)(el % mtps);
            }
        }
    }
    rui_mark(inst, t, c);
    inst->state_dirty = 1;
}
static uint32_t song_clip_sig(const seq8_instance_t *inst, int t, int sc, uint32_t h) {
    const seq8_track_t *tr = &inst->tracks[t];
    CBH(sc);
    if (tr->pad_mode == PAD_MODE_AUDIO || tr->pad_mode == PAD_MODE_SLICER) {
        const au_clip_t *a = &inst->au_store[t][sc];
        CBH(a->gen); CBH(a->rstart); CBH(a->rend); CBH(a->rspan); CBH(a->rot);
        CBH((uint32_t)(uint8_t)a->pitch | (uint32_t)(uint8_t)a->detune << 8 | (uint32_t)(uint8_t)a->gain_db << 16 | (uint32_t)a->dir << 24);
        CBH((uint32_t)a->sync | (uint32_t)a->shot << 8 | (uint32_t)a->freerun << 16); CBH(a->bpm10); CBH(a->speed_pm);
        CBH((uint32_t)(uint16_t)a->nudge_ms);
    }
    h = song_clip_sig1(&tr->clips[sc], h);
    const drum_clip_t *dc = tr->pad_mode == PAD_MODE_DRUM ? tr->drum_clips[sc] : NULL;
    for (int l = 0; dc && l < DRUM_LANES; l++) {
        if (!dl_owned(dc, l)) continue;
        const drum_lane_t *dl = dl_r(dc, l);
        CBH(l); CBH(dl->midi_note);
        const uint8_t *p = (const uint8_t *)&dl->pfx_params;
        for (size_t k = 0; k < sizeof dl->pfx_params; k++) CBH(p[k]);
        h = song_clip_sig1(&dl->clip, h);
    }
    for (int e = 0; e < PA_MAX_ENTRIES; e++) {
        const pa_entry_t *pe = &inst->pa_entries[e];
        if (!pe->used || pe->track != t || pe->clip != sc) continue;
        CBH(pe->target); CBH(pe->count); CBH(pe->flags); CBH(pe->rest1); CBH(pe->loop_len); CBH(pe->loop_off);
        for (uint32_t k = 0; k < pe->count; k++) { CBH(pe->points[k].tick); CBH(pe->points[k].val); }
    }
    const at_auto_t *at = at_r(tr, sc);
    for (int l = 0; l < AT_MAX_LANES; l++) {
        CBH(at->pitch[l]); CBH(at->count[l]);
        for (int k = 0; k < at->count[l] && k < AT_MAX_POINTS; k++) { CBH(at->ticks[l][k]); CBH(at->vals[l][k]); }
    }
    CBH(at->loop_len);
    return h;
}

/* What a Combine of [a, b) is made from, folded into one number (taken when
 * it is asked for, and again at its swap: any difference, and it changes
 * nothing — REGION CHANGED). The regions in the range and every track's
 * entries there; on each track with any, every entry before the range too
 * (a chain carried on into it, and the lanes and pressure it inherits, are
 * read back from there) and the clips all of those play, as the bake reads
 * them. 0 when anything crosses an edge (the range is not regions). */
static uint32_t song_comb_sig(const seq8_instance_t *inst, uint32_t a, uint32_t b) {
    const song_t *s = &inst->song;
    uint32_t h = SONG_FNV_SEED;
    int any = 0;
    for (int k = 0; k < s->sr_n; k++) {
        const song_sr_t *w = &s->sr[k];
        const uint32_t e = w->start + w->len;
        if (e <= a || w->start >= b) continue;
        if (w->start < a || e > b) return 0;
        CBH(w->id); CBH(w->start); CBH(w->len); CBH(w->flags); CBH(w->tracks);
        any = 1;
    }
    for (int t = 0; t < SONG_TRACKS; t++) {
        int in = 0;
        for (int i = 0; i < s->rg_n[t]; i++) {
            const song_span_t sp = song_sp(s, t, i);
            const uint32_t e = sp.start + sp.len;
            if (e <= a || sp.start >= b) continue;
            if (sp.start < a || e > b) return 0;
            in = 1;
        }
        if (!in) continue;
        uint8_t seen[CLIP_SLOTS] = { 0 };
        for (int i = 0; i < s->rg_n[t] && song_st(s, t, i) < b; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const song_span_t sp = song_sp(s, t, i);
            CBH(t); CBH(sp.start); CBH(sp.len); CBH(r->off);
            CBH((uint32_t)r->row | (uint32_t)r->lnk << 8 | (uint32_t)r->id << 24);
            CBH((uint32_t)r->e.cin | (uint32_t)r->e.cout << 8 | (uint32_t)r->e.cat << 16); CBH(r->e.cq); CBH(r->e.ce); CBH(r->e.c0);
            const int sc = SONG_RG_LINKED(r) ? SONG_RG_SLOT(r) : CLIP_HID0 + r->row;
            if (sc < 0 || sc >= CLIP_SLOTS || seen[sc]++) continue;
            h = song_clip_sig(inst, t, sc, h);
        }
    }
    return any ? (h | 1u) : 0;
}
#undef CBH

/* What one track's copy may take from the song's memory: its two rows grown
 * to the span (a drum track's: a lane each per note its lanes play). */
static size_t song_comb_cost(const seq8_instance_t *inst, int t, uint32_t a, uint32_t b) {
    const song_t *s = &inst->song;
    const seq8_track_t *tr = &inst->tracks[t];
    const uint32_t cap = (b - a + 1 + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
    size_t one = 0;
    if (cap > SEQ_STEPS) for (int k = 0; k < CB_N; k++) one += cb_have(k, cap > CLIP_CAP_MAX ? CLIP_CAP_MAX : cap);
    if (tr->pad_mode != PAD_MODE_DRUM) return 2 * one;
    uint8_t seen[128] = { 0 };
    int units = 0;
    for (int i = 0; i < s->rg_n[t]; i++) {
        const song_rg_t *r = &s->rg[t][i];
        const song_span_t sp = song_sp(s, t, i);
        if (sp.start + sp.len <= a || sp.start >= b) continue;
        const int sc = SONG_RG_LINKED(r) ? SONG_RG_SLOT(r) : CLIP_HID0 + r->row;
        const drum_clip_t *dc = tr->drum_clips[sc];
        for (int l = 0; dc && l < DRUM_LANES; l++)
            if (dl_owned(dc, l) && !seen[dl_r(dc, l)->midi_note & 0x7F]++) units++;
    }
    return 2 * (size_t)(units ? units : 1) * one;
}

/* Is track t playing a BAKED region's copy (its play effects in its notes)?
 * A carried note across such a region's edge is matched by what it sounds
 * (song_carry_end_out); a drum note there without its lane (FL_PAD_KEY) by
 * its note. A Combine's baked drum copy is not one: its baked lanes' notes
 * all carry their lane, and a lane kept live is played as live. */
static int song_track_baked(const seq8_instance_t *inst, int t) {
    const song_t *s = &inst->song;
    const int c = inst->tracks[t].active_clip;
    if (c < CLIP_HID0 || t < 0 || t >= SONG_TRACKS) return 0;
    const int i = song_rg_on_clip(s, t, c);
    if (i < 0) return 0;
    const song_rg_t *r = &s->rg[t][i];
    if (r->e.bk) return inst->tracks[t].pad_mode != PAD_MODE_DRUM;
    const int k = song_sr_id(s, r->id);
    return k >= 0 && (s->sr[k].flags & SONG_SR_BAKED);   /* (a Combine saved before the mark was per track) */
}

/* Combine the regions over steps pa and pb (two different regions, either
 * order) and all between: queued, answered once by its swap. */
static int song_combine(seq8_instance_t *inst, uint32_t pa, uint32_t pb) {
    song_t *s = &inst->song;
    const int ka = song_sr_at(s, pa), kb = song_sr_at(s, pb);
    if (ka < 0 || kb < 0 || ka == kb) return SONG_JOB_MOVED;
    if (s->uq.op) return SONG_JOB_QUEUE;
    /* only with the transport stopped (Josh, 2026-11-30): the UI offers it so;
     * a request that arrives while it runs is refused */
    if (inst->playing || s->run == SONG_RUNNING) return SONG_JOB_PLAYING;
    const int k0 = ka < kb ? ka : kb, k1 = ka < kb ? kb : ka;
    const uint32_t a = s->sr[k0].start, b = s->sr[k1].start + s->sr[k1].len;
    uint8_t mask = 0;
    int nu = 0;
    for (int k = k0; k <= k1; k++) {
        mask |= s->sr[k].tracks;
        nu += (s->sr[k].flags & SONG_SR_UNIQUE) != 0;
    }
    const uint32_t sig = song_comb_sig(inst, a, b);
    if (!sig || !mask) return SONG_JOB_MOVED;
    if (song_uq_count(s) - nu + 1 > SONG_UQ_MAX) return SONG_JOB_UFULL;
    /* the row indices it frees: the unique rows only its range used (an
     * Audio track keeps a plain unique region's row, a part of its
     * composite, as it was: only a composite's own row goes there). What it
     * takes is counted once the rows are chosen, below. */
    uint64_t gone = 0;
    {
        uint64_t inr = 0, out = 0;
        for (int t = 0; t < SONG_TRACKS; t++) {
            const int au = inst->tracks[t].pad_mode == PAD_MODE_AUDIO;
            out |= s->prows[t] | s->hold[t];
            for (int i = 0; i < s->rg_n[t]; i++) {
                const song_rg_t *r = &s->rg[t][i];
                const int in = !(song_rg_end(s, t, i) <= a || song_st(s, t, i) >= b);
                if (SONG_RG_LINKED(r)) continue;
                if (in && !(au && !song_comp(inst, t, r))) inr |= 1ull << r->row;
                else out |= 1ull << r->row;
            }
        }
        gone = inr & ~out;
    }
    /* the copy's row and the row it is walked through: one index each across the tracks */
    const int h = song_shared_row(inst, mask, 0, 0);
    const int h2 = h >= 0 ? song_shared_row(inst, mask, 0, 1ull << h) : -1;
    if (h < 0 || h2 < 0) return SONG_JOB_NOROW;
    int n = 0;
    size_t cost = 0;
    /* an Audio track: a COMPOSITE, its parts the regions in the range as they
     * play — a unique one's row named as it is, a linked one copied (its
     * span, from its Session clip: never written) into a row of its own */
    uint8_t cnp[SONG_TRACKS] = { 0 }, cprow[SONG_TRACKS][AU_PARTS], cbuilt[SONG_TRACKS][AU_PARTS];
    uint32_t cpst[SONG_TRACKS][AU_PARTS], cpln[SONG_TRACKS][AU_PARTS], cpoff[SONG_TRACKS][AU_PARTS];
    song_uq_plan_t pp[SONG_TRACKS * AU_PARTS];     /* (each Audio track's own AU_PARTS at most) */
    int npp = 0;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((mask >> t) & 1u)) continue;
        if (inst->tracks[t].pad_mode != PAD_MODE_AUDIO) {
            n++;
            cost += song_comb_cost(inst, t, a, b);
            continue;
        }
        int np = 0;
        uint64_t taken = (1ull << h) | (1ull << h2);
        for (int i = 0; i < s->rg_n[t]; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const song_span_t sp = song_sp(s, t, i);
            if (sp.start + sp.len <= a || sp.start >= b) continue;
            const au_clip_t *ca = song_comp(inst, t, r);
            if (ca) {
                int got = np;
                if (song_comp_window(ca, r->off, sp.len, sp.start - a, cprow[t], cpst[t], cpln[t], cpoff[t], &got, AU_PARTS) < 0)
                    return SONG_JOB_PARTS;
                for (int k = np; k < got; k++) cbuilt[t][k] = 0;
                np = got;
                continue;
            }
            if (np >= AU_PARTS || npp >= SONG_TRACKS * AU_PARTS) return SONG_JOB_PARTS;
            cpst[t][np] = sp.start - a; cpln[t][np] = sp.len; cbuilt[t][np] = 0;
            if (SONG_RG_LINKED(r)) {
                const int rr = song_shared_row(inst, (uint8_t)(1u << t), 0, taken);
                if (rr < 0)                      /* every index busy on this track: past the cap, SONG FULL */
                    return song_uq_rows(s) - __builtin_popcountll(gone) + 2 > SONG_UQ_MAX ? SONG_JOB_UFULL : SONG_JOB_NOROW;
                taken |= 1ull << rr;
                pp[npp] = song_uq_p(t, SONG_RG_SLOT(r), sp.start, sp.len, r->off, rr, 0, 0xFF);
                pp[npp++].foff = r->off;
                cprow[t][np] = (uint8_t)rr; cpoff[t][np] = 0; cbuilt[t][np] = 1;
            } else {
                cprow[t][np] = r->row; cpoff[t][np] = r->off;
            }
            np++;
        }
        cnp[t] = (uint8_t)np;
    }
    {   /* the row indices in use once it is in, exactly: those in use now
         * (every track's, one index counted once), less what it frees, and
         * the copy's row and each linked Audio part's copy row (an index
         * another track already uses costs nothing). The walk's row (h2) is
         * held only while the copies are built. */
        uint64_t use = song_rows_in_use(s);
        use = (use & ~gone) | (1ull << h);
        for (int x = 0; x < npp; x++) use |= 1ull << pp[x].row;
        if (__builtin_popcountll(use) > SONG_UQ_MAX) return SONG_JOB_UFULL;
    }
    if (n + npp + 1 > song_queue_room(s)) return SONG_JOB_QUEUE;
    for (int x = 0; x < npp; x++) cost += song_uq_cost(inst, pp[x].t, pp[x].src, pp[x].len, song_uq_plan_unrolls(inst, &pp[x]));
    if (!song_affords(inst, cost)) return SONG_JOB_FULL;
    {
        song_sr_t w;
        memset(&w, 0, sizeof w);
        w.start = a; w.len = b - a;
        song_uq_open(s, SONG_UQ_COMBINE, &w);
    }
    s->uq.csig = sig;
    s->uq.ccolor = s->sr[ka].color;                 /* the held anchor's; 0: the unique default */
    memcpy(s->cnp, cnp, sizeof cnp);
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int k = 0; k < cnp[t]; k++) {
            s->cprow[t][k] = cprow[t][k]; s->cbuilt[t][k] = cbuilt[t][k];
            s->cpst[t][k] = cpst[t][k]; s->cpln[t][k] = cpln[t][k]; s->cpoff[t][k] = cpoff[t][k];
        }
    for (int x = 0; x < npp; x++) {
        /* a linked Audio region's copy: built as Make unique builds one (its
         * row held; its part of no row bookkeeping but its own) */
        const song_uq_plan_t *q = &pp[x];
        song_job_t *j = &s->job[s->job_head % SONG_JOBS];
        const int un = song_uq_plan_unrolls(inst, q);
        memset(j, 0, sizeof *j);
        j->t = q->t; j->kind = SONG_JOB_UQB; j->src = q->src;
        j->start = q->start; j->len = q->len; j->off = q->off;
        j->row = q->row; j->asis = (uint8_t)!un; j->role = 0xFF; j->foff = q->foff;
        j->quiet = 1;
        j->cost = (uint32_t)song_uq_cost(inst, q->t, q->src, q->len, un);
        s->promised += j->cost;
        s->hold[q->t] |= 1ull << q->row;
        s->uq.need[q->t]++;
        s->job_head++;
    }
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((mask >> t) & 1u)) continue;
        if (inst->tracks[t].pad_mode == PAD_MODE_AUDIO) {
            s->hold[t] |= 1ull << h;                 /* its composite's row */
            s->uq.want |= (uint8_t)(1u << t);
            s->uq.row[t] = (uint8_t)h;
            continue;
        }
        song_job_t *j = &s->job[s->job_head % SONG_JOBS];
        memset(j, 0, sizeof *j);
        j->t = (uint8_t)t; j->kind = SONG_JOB_FLATTEN;
        j->start = a; j->len = b - a;
        j->row = (uint8_t)h; j->fscr = (uint8_t)h2;
        j->quiet = 1;
        j->cost = (uint32_t)song_comb_cost(inst, t, a, b);
        s->promised += j->cost;
        s->hold[t] |= (1ull << h) | (1ull << h2);
        s->uq.want |= (uint8_t)(1u << t);
        s->uq.need[t] = 1;
        s->uq.row[t] = (uint8_t)h;
        s->uq.stage[t] = (uint8_t)h2;               /* (let go at the swap) */
        s->job_head++;
    }
    song_uq_close(inst);
    return SONG_ANS_NONE;
}

/* The Combine's swap (its copies all built): the regions in the range out,
 * the one region in, on every track at once. SONG_JOB_OK, or why not —
 * nothing changed then. */
static int song_comb_apply(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_uq_t *q = &s->uq;
    const uint32_t a = q->start, b = q->start + q->len;
    uint64_t old[SONG_TRACKS] = { 0 };
    if (!q->csig || song_comb_sig(inst, a, b) != q->csig) return SONG_JOB_MOVED;
    /* the transport started while the copies were built (a clock or a start
     * from outside): nothing changes under it — the Combine is refused */
    if (inst->playing || s->run == SONG_RUNNING) return SONG_JOB_PLAYING;
    /* each track's edges a linked clip carried straight on across (the
     * copy was walked so: its passes from the chain's launch): kept on the
     * combined region, so it goes on across them unlaunched, as it did */
    song_edge_t edge[SONG_TRACKS];
    memset(edge, 0, sizeof edge);
    for (int t = 0; t < SONG_TRACKS; t++)
        if (((q->want >> t) & 1u) && inst->tracks[t].pad_mode != PAD_MODE_AUDIO) song_comb_edge(inst, t, a, b, &edge[t]);
    for (int t = 0; t < SONG_TRACKS; t++) {
        for (int i = s->rg_n[t] - 1; i >= 0; i--) {
            const song_rg_t *r = &s->rg[t][i];
            if (song_rg_end(s, t, i) <= a || song_st(s, t, i) >= b) continue;
            if (!SONG_RG_LINKED(r)) old[t] |= 1ull << r->row;
            song_rg_remove(inst, t, i, 0);
        }
    }
    for (int k = s->sr_n - 1; k >= 0; k--)
        if (s->sr[k].start >= a && s->sr[k].start < b) song_sr_remove(s, k);
    song_sr_t w;
    memset(&w, 0, sizeof w);
    w.start = a; w.len = b - a;
    w.id = song_sr_new_id(s);
    w.flags = SONG_SR_UNIQUE;
    w.color = q->ccolor;
    song_sr_put(s, &w);
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((q->want >> t) & 1u)) continue;
        if (inst->tracks[t].pad_mode == PAD_MODE_AUDIO) {
            /* the composite, into its row (no sample: its parts play) */
            const int c = CLIP_HID0 + q->row[t];
            hid_row_ensure(inst, q->row[t]);
            au_clip_reset(inst, t, c);
            clip_init(&inst->tracks[t].clips[c]);
            au_clip_t *cl = au_slot(inst, t, c);
            cl->pspan = b - a;
            for (int k = 0; k < s->cnp[t]; k++) {
                cl->prow[k] = s->cprow[t][k]; cl->pst[k] = s->cpst[t][k];
                cl->pln[k] = s->cpln[t][k]; cl->poff[k] = s->cpoff[t][k];
            }
            /* the count last, released: the save worker reads it (acquire)
             * and then the parts, so it never sees a half-written composite */
            __atomic_store_n(&cl->npart, s->cnp[t], __ATOMIC_RELEASE);
        }
        song_pl_t p;
        song_rg_t *r = &p.r;
        memset(&p, 0, sizeof p);
        p.start = a; p.len = b - a; r->off = 0;
        r->row = q->row[t]; r->id = w.id;
        song_edge_keep(&r->e, &edge[t], (q->cbk >> t) & 1u);
        song_rg_insert(s, t, &p);
    }
    song_parts_sync(inst);                           /* (the old rows a composite names stay) */
    /* the rows the old regions played go (the transport is stopped: nothing plays them) */
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int x = 0; x < SONG_ROWS; x++) if ((old[t] >> x) & 1u) song_row_release(inst, t, x);
    return SONG_JOB_OK;
}

/* Paste the region starting at `src` at `at` (on the beat: rounded down to
 * one): a linked region, or any cut, at once; a unique region's copies are
 * built first. */
static int song_paste_do(seq8_instance_t *inst, uint32_t src, uint32_t at, int mode, int cut) {
    song_t *s = &inst->song;
    const int k = song_sr_at(s, src);
    at -= at % 4u;
    if (k < 0 || s->sr[k].start != src) return SONG_JOB_MOVED;
    if (s->uq.op) return SONG_JOB_QUEUE;
    {
        const int e = song_paste_err(inst, k, at, mode, cut);
        if (e) return e;
    }
    const song_sr_t w = s->sr[k];
    const int copies = (w.flags & SONG_SR_UNIQUE) && !cut;
    /* a unique region the paste cuts into (not a cut's own source): in its parts first */
    const int kx = song_uq_cutting(s, at, mode == 1 ? at : at + w.len, cut ? k : -1);
    if (!copies && kx < 0) {
        const int e = song_paste_apply(inst, w.id, w.start, w.len, at, mode, cut, NULL);
        song_recur(inst);
        return e | SONG_ANS_CHANGED;     /* (changed whether it was done or refused, as it always was) */
    }
    {
        song_uq_plan_t p[SONG_UQ_PLAN * 2];
        int n = 0, h = -1;
        if (copies) {
            h = song_shared_row(inst, w.tracks, 0, 0);
            if (h < 0) return SONG_JOB_NOROW;
            for (int t = 0; t < SONG_TRACKS; t++) {
                if (!((w.tracks >> t) & 1u)) continue;
                const song_rg_t *r = &s->rg[t][song_rg_of(s, t, w.id)];
                p[n++] = song_uq_p(t, CLIP_HID0 + r->row, w.start, w.len, r->off, h, 1, SONG_UQR_MAIN);
            }
        }
        if (kx >= 0) {
            int e = 0;
            for (int t = 0; t < SONG_TRACKS; t++)
                if (((s->sr[kx].tracks >> t) & 1u) && s->rg_n[t] + 2 > SONG_ROWS) e = SONG_JOB_ROWS;
            if (!e) e = song_uq_xplan(inst, kx, at, mode == 1 ? at : at + w.len, h >= 0 ? 1ull << h : 0, p, &n);
            if (e) return e;
        }
        const int e = song_uq_room(inst, p, n);
        if (e) return e;
        song_uq_open(s, SONG_UQ_PASTE, &w);
        s->uq.at = at;
        s->uq.mode = (uint8_t)mode;
        s->uq.cut = (uint8_t)cut;
        for (int t = 0; t < SONG_TRACKS; t++) {
            if (!((w.tracks >> t) & 1u)) continue;
            const song_rg_t *r = &s->rg[t][song_rg_of(s, t, w.id)];
            s->uq.lnk[t] = r->lnk;
            s->uq.srow[t] = r->row;
        }
        if (kx >= 0) song_uq_xnote(s, kx, at, mode == 1 ? at : at + w.len);
        song_uq_queue(inst, p, n);
    }
    return SONG_ANS_NONE;
}

/* Link Session slot slot[t] of each track in `mask` into the song-wide region
 * covering `start` (a new one there if none). All or nothing. */
/* fit: tracks the region clip editor switched — an empty clip they get takes
 * the region's length (song_fit_empty; one with content keeps its own) */
static int song_link_apply(seq8_instance_t *inst, uint32_t start, uint8_t mask, const int *slot, uint8_t fit) {
    song_t *s = &inst->song;
    song_sr_t w;
    uint32_t longest = 0, len, room;
    int k = song_sr_at(s, start), fresh, nk;
    uint8_t write = mask;
    if (start >= SONG_MAX_STEPS) return SONG_JOB_BARS;
    for (int t = 0; t < SONG_TRACKS; t++)
        if ((mask >> t) & 1u) {
            const uint32_t n = song_content_steps(&inst->tracks[t], slot[t]);
            if (n > longest) longest = n;
        }
    if (k >= 0) {
        w = s->sr[k];
        if (w.flags & SONG_SR_UNIQUE) return song_uq_assign(inst, k, mask, slot, fit, 0);   /* a copy, the region stays unique */
        fresh = s->sr_fresh && w.id == s->sr_fresh;
        nk = k + 1;
    } else {
        if (s->sr_n >= SONG_SR_MAX) return SONG_JOB_REGIONS;
        memset(&w, 0, sizeof w);
        w.start = start;
        w.len = 0;
        w.id = song_sr_new_id(s);
        fresh = 1;
        nk = song_sr_after(s, start);
    }
    /* the next region and the song's end bound it */
    room = (nk < s->sr_n ? s->sr[nk].start : SONG_MAX_STEPS) - w.start;
    if (SONG_MAX_STEPS - w.start < room) room = SONG_MAX_STEPS - w.start;
    len = w.len;
    if (fresh && longest > len) len = longest < room ? longest : room;
    if (len > w.len) write |= w.tracks;               /* a longer region: every track it holds again */
    /* everything checked before anything changes */
    for (int t = 0; t < SONG_TRACKS; t++)
        if (((write >> t) & 1u) && !song_track_fits(s, t, w.start, w.start + len)) return SONG_JOB_ROWS;
    for (int t = 0; t < SONG_TRACKS; t++) {        /* the editor's empty clip: fitted, or not, decided now */
        if (!((fit >> t) & 1u)) continue;
        if (!song_fit_wants(inst, t, slot[t], 1)) fit &= (uint8_t)~(1u << t);
        else if (!song_fit_ready(inst, t, slot[t])) return SONG_JOB_FULL;
    }
    {   /* every track's split together: queue room and memory are shared */
        const int e = song_split_err_m(inst, write, w.start, w.start + len);
        if (e) return e;
    }
    w.len = len;
    if (k < 0) {
        song_sr_put(s, &w);                           /* (at nk: the table has not changed since) */
        k = nk;
    } else {
        song_sr_t x = s->sr[k];
        x.len = len;
        song_sr_set(s, k, &x);
    }
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((write >> t) & 1u)) continue;
        const int c = ((mask >> t) & 1u) ? slot[t] : (int)s->sr[k].lnk[t] - 1;
        song_pl_t r;
        if (c < 0) continue;
        if (!song_clear_range_track(inst, t, w.start, w.start + len)) continue;   /* (checked above: never) */
        memset(&r, 0, sizeof r);
        r.start = w.start; r.len = len; r.r.off = 0;
        r.r.row = SONG_RG_NONE;
        r.r.lnk = (uint8_t)(c + 1); r.r.id = w.id;
        song_rg_insert(s, t, &r);
        {
            song_sr_t x = s->sr[k];
            x.tracks |= (uint8_t)(1u << t);
            x.lnk[t] = r.r.lnk;
            song_sr_set(s, k, &x);
        }
        if ((fit >> t) & 1u) song_fit_empty(inst, t, c, len);
    }
    s->sr_fresh = fresh ? w.id : 0;
    /* (answered here before song_recur and song_changed ran; neither reads
     * job_seq or job_err, so the verb layer's answer after them is the same) */
    song_recur(inst);                                 /* a region under the playhead re-places, nothing else */
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}

/* A Session cut to another slot of its own track (clip_cut, drum_clip_cut,
 * each track of row_cut): every region that linked the clip links where it
 * went, so the song plays what it played (Josh, 2026-12-03). Links already
 * on `to` stay. A combined copy's edge into or out of that clip follows too.
 * `only`: just these region ids (Undo / Redo of the cut), NULL every one;
 * the ids moved are set in `out`. Returns how many entries moved. */
static int song_lnk_move(seq8_instance_t *inst, int t, int from, int to, const uint8_t *only, uint8_t *out) {
    song_t *s = &inst->song;
    int n = 0;
    if (t < 0 || t >= SONG_TRACKS || from == to || from < 0 || to < 0 || from >= NUM_CLIPS || to >= NUM_CLIPS) return 0;
    for (int i = 0; i < s->rg_n[t]; i++) {
        song_rg_t r = s->rg[t][i];
        int hit = 0;
        if (only && !((only[r.id >> 3] >> (r.id & 7)) & 1u)) continue;
        if (r.lnk == from + 1)  { r.lnk = (uint8_t)(to + 1); hit = 1; }
        if (song_edge_moved(&r.e, from, to)) hit = 1;
        if (!hit) continue;
        song_rg_set(s, t, i, &r);
        n++;
        if (out) out[r.id >> 3] |= (uint8_t)(1u << (r.id & 7));
    }
    if (n) {
        song_recur(inst);                       /* a track playing it re-places on the next step */
        song_changed(inst);
    }
    return n;
}
/* A cut's links: moved now and recorded (the cut has just begun its undo
 * step, which cleared the record). */
static void song_lmv_cut(seq8_instance_t *inst, int t, int from, int to) {
    song_t *s = &inst->song;
    if (t < 0 || t >= SONG_TRACKS) return;
    memset(s->lmv_ids[t], 0, sizeof s->lmv_ids[t]);
    s->lmv_from[t] = (uint8_t)from;
    s->lmv_to[t] = (uint8_t)to;
    if (song_lnk_move(inst, t, from, to, NULL, s->lmv_ids[t])) { s->lmv_on = 1; s->lmv_mask |= (uint8_t)(1u << t); }
}
/* The clip Undo (redo 0) or Redo (1) of that step: the same links back, or
 * on again. */
static void song_lmv_turn(seq8_instance_t *inst, int redo) {
    song_t *s = &inst->song;
    if (s->lmv_on != (redo ? 2 : 1)) return;
    for (int t = 0; t < SONG_TRACKS; t++)
        if (!((s->lmv_mask >> t) & 1u)) continue;     /* (a record from an older step's cut) */
        else if (redo) song_lnk_move(inst, t, s->lmv_from[t], s->lmv_to[t], s->lmv_ids[t], NULL);
        else      song_lnk_move(inst, t, s->lmv_to[t], s->lmv_from[t], s->lmv_ids[t], NULL);
    s->lmv_on = redo ? 1 : 2;
}

static int song_lane_target(const char **pp, char *tg) {
    int n = 0;
    const char *p = *pp;
    while (*p && *p != ' ' && n < PA_TARGET_LEN - 1) tg[n++] = *p++;
    tg[n] = '\0';
    while (*p == ' ') p++;
    *pp = p;
    return n;
}

/* ---- the song_ verbs ------------------------------------------------------
 * One row per key (song_verbs, after the handlers): its handler and what the
 * dispatch (song_set_param) does around it. */
enum {
    SONG_V_UNDO     = 1u << 0,  /* an edit of the song screen: one undo step (song_ud_*) */
    SONG_V_BUILD    = 1u << 1,  /* that step rebuilds a region's content (Combine, Make unique):
                                 * the step's `build` */
    SONG_V_KEEP     = 1u << 2,  /* not an edit of the regions: a new region keeps growing
                                 * (sr_fresh survives it) */
    SONG_V_GROW     = 1u << 3,  /* a link: part of the step of the region its gesture is
                                 * making, when it lands in that region (song_ud_grows) */
    SONG_V_GROW_END = 1u << 4,  /* the end of that gesture: part of that step */
    SONG_V_HISTORY  = 1u << 5,  /* Undo, Redo, dropping the step: run on their own, before
                                 * any step is taken or growth ended */
};
typedef int (*song_verb_fn)(seq8_instance_t *inst, const char *key, const char *val);
typedef struct {
    const char  *key;           /* matched exactly */
    uint8_t      flags;         /* SONG_V_* */
    song_verb_fn fn;
} song_verb_t;

/* A link into the region its gesture is still making: part of that step. */
static int song_ud_grows(const song_t *s, const song_verb_t *v, const char *val) {
    if (v->flags & SONG_V_GROW_END) return s->sr_fresh && s->ud[SONG_UD_UNDO].ok;
    if (!(v->flags & SONG_V_GROW) || !s->sr_fresh || !s->ud[SONG_UD_UNDO].ok) return 0;
    const int k = song_sr_at(s, (uint32_t)(my_atoi(val) < 0 ? 0 : my_atoi(val)));
    return k >= 0 && s->sr[k].id == s->sr_fresh;
}
/* Nothing being built: no job queued, no copy written out, no unique edit, no row held. */
static int song_ud_idle(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    if (s->job_head != s->job_tail || s->ur.busy || s->fl.busy || s->uq.op || s->bk_on || s->tk) return 0;
    for (int t = 0; t < SONG_TRACKS; t++) if (s->hold[t] || s->rel_after[t] || inst->cv[t].run) return 0;
    return 1;
}
/* A refusal that more rows or memory would have let through. */
static int song_ud_room(int err) {
    return err == SONG_JOB_FULL || err == SONG_JOB_UFULL || err == SONG_JOB_NOROW || err == SONG_JOB_ROWS;
}
/* Do the kept undo / redo tables hold rows the song itself does not use? Only
 * then can dropping them make room: a step that holds no row of its own (the
 * edit before it linked, resized, or made a region unique whose rows are all
 * still in the song) took none, and stays. */
static int song_ud_holds_room(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    for (int t = 0; t < SONG_TRACKS; t++) {
        const uint64_t used = s->prows[t] | s->hold[t] | song_rg_rows(s, t);
        if (s->ukeep[t] & ~used) return 1;
    }
    return 0;
}
/* ---- the verbs' handlers: one per song_ key (Insert and Remove share one,
 * as do Undo and Redo). Each returns its answer (SONG_ANS_*: the code its
 * branch of the dispatch always answered, or none) and song_set_param
 * answers it. */
static int songv_undo_drop(seq8_instance_t *inst, const char *key, const char *val) {
    /* the Undo button went to something else: the step and its rows go */
    song_ud_drop(inst);
    return SONG_ANS_NONE;
}
static int songv_undo(seq8_instance_t *inst, const char *key, const char *val) {
    /* answered at once, as an edit is. (song_ud_apply runs song_changed
     * itself: the rows the step stops keeping go only after it — song_ud_keep
     * — so it cannot hand that back as SONG_ANS_CHANGED) */
    return song_ud_apply(inst, key[5] == 'r');
}
static int songv_clear(seq8_instance_t *inst, const char *key, const char *val) {
    for (int i = 0; i < SONG_PA_LANES; i++) song_pa_rest(inst, &inst->song.pa[i]);
    song_reset(inst);       /* (moves rev itself: song_reset's own bump, kept) */
    return SONG_ANS_NONE | SONG_ANS_CHANGED;   /* (not answered: it never was) */
}
static int songv_link(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    int slot[SONG_TRACKS] = {0};
    song_nums(val, a, 4);
    if (a[0] < 0 || a[1] < 0 || a[1] >= NUM_TRACKS || a[2] < 0 || a[2] >= NUM_CLIPS) return SONG_JOB_EMPTY;
    if ((uint32_t)a[0] >= SONG_MAX_STEPS) return SONG_JOB_BARS;
    const int empty = !song_slot_has_content(inst, a[1], a[2]);
    if (empty && !(a[3] == 1 && song_sr_at(s, (uint32_t)a[0]) >= 0)) return SONG_JOB_EMPTY;
    {   /* another region than the one being made: that gesture is over */
        const int k = song_sr_at(s, (uint32_t)a[0]);
        if (k < 0 || s->sr[k].id != s->sr_fresh) s->sr_fresh = 0;
    }
    slot[a[1]] = a[2];
    return song_link_apply(inst, (uint32_t)a[0], (uint8_t)(1u << a[1]), slot, a[3] == 1 ? (uint8_t)(1u << a[1]) : 0);
}
static int songv_link_row(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    int slot[SONG_TRACKS];
    uint8_t mask = 0;
    song_nums(val, a, 2);
    if (a[0] < 0 || a[1] < 0 || a[1] >= NUM_CLIPS) return SONG_JOB_EMPTY;
    if ((uint32_t)a[0] >= SONG_MAX_STEPS) return SONG_JOB_BARS;
    for (int t = 0; t < SONG_TRACKS; t++) {
        slot[t] = a[1];
        if (song_slot_has_content(inst, t, a[1])) mask |= (uint8_t)(1u << t);
    }
    if (!mask) return SONG_JOB_EMPTY;
    {
        const int k = song_sr_at(s, (uint32_t)a[0]);
        if (k < 0 || s->sr[k].id != s->sr_fresh) s->sr_fresh = 0;
    }
    return song_link_apply(inst, (uint32_t)a[0], mask, slot, 0);
}
static int songv_link_done(seq8_instance_t *inst, const char *key, const char *val) {
    return SONG_ANS_NONE;     /* (sr_fresh cleared by the caller) */
}
static int songv_unique(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "pos": Make unique — the linked region over step pos, every track a
     * copy of its own; answered once, when the copies are in */
    song_nums(val, a, 1);
    if (a[0] < 0) return SONG_JOB_OK;
    return song_uq_make(inst, (uint32_t)a[0]);
}
static int songv_color(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "pos color": the region over step pos takes that step color (a pad
     * palette index, 0 the default for its kind); answered at once */
    song_nums(val, a, 2);
    if (a[0] >= 0 && a[1] >= 0 && a[1] <= 127) {
        const int k = song_sr_at(s, (uint32_t)a[0]);
        if (k >= 0 && s->sr[k].color != (uint8_t)a[1]) {
            song_sr_t x = s->sr[k];
            x.color = (uint8_t)a[1];
            song_sr_set(s, k, &x);
            return SONG_JOB_OK | SONG_ANS_CHANGED;
        }
    }
    return SONG_JOB_OK;
}
static int songv_split(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "pos": the region over step pos split there (on the beat); a
     * linked region's second half linked, a unique one's unique. At its
     * start or end: nothing (answered) */
    song_nums(val, a, 1);
    if (a[0] < 0) return SONG_JOB_OK;
    return song_uq_split(inst, (uint32_t)a[0]);
}
static int songv_paste(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "src at mode cut": the region starting at step src pasted at step
     * at; mode 0 overwrites what is there, 1 extends (ripple); cut 1:
     * the source goes, its gap left */
    song_nums(val, a, 4);
    if (a[0] < 0 || a[1] < 0 || a[2] < 0 || a[2] > 1 || a[3] < 0 || a[3] > 1) return SONG_JOB_OK;
    return song_paste_do(inst, (uint32_t)a[0], (uint32_t)a[1], a[2], a[3]);
}
static int songv_combine(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "a b": the regions over steps a and b, and everything between,
     * made one unique region, baked; answered once, when it is in */
    song_nums(val, a, 2);
    if (a[0] < 0 || a[1] < 0) return SONG_JOB_MOVED;
    return song_combine(inst, (uint32_t)a[0], (uint32_t)a[1]);
}
static int songv_play(seq8_instance_t *inst, const char *key, const char *val) {
    song_play(inst, (uint32_t)(my_atoi(val) < 0 ? 0 : my_atoi(val)));
    return SONG_ANS_NONE;
}
static int songv_jump(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    /* a held step's Play while the song plays: the jump waits for the
     * launch grid (Launch quantize; Now jumps now, as song_play) */
    const uint32_t to = (uint32_t)(my_atoi(val) < 0 ? 0 : my_atoi(val));
    if (inst->playing && s->run == SONG_RUNNING && !s->enter && inst->launch_quant > 0) { s->jump_on = 1; s->jump_to = to; }
    else song_play(inst, to);
    return SONG_ANS_NONE;
}
static int songv_back(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    /* hold Note/Session + Play: every track back on the song, next step */
    if (s->run == SONG_RUNNING && s->off) s->back = 1;
    return SONG_ANS_NONE;
}
static int songv_blank(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "start t": track t, with no clip in the unique region over step
     * `start`, gets an EMPTY clip of its own there, as long as the region
     * (Josh, 2026-12-02: the region clip editor opening on a track with no
     * clip, so an empty region can be filled); answered once it is in, as
     * a copy is. An Audio or Slicer track (its copy is never recorded
     * into): SONG_JOB_EMPTY. No region, a linked one, or a track already in
     * it: nothing (answered). */
    song_nums(val, a, 2);
    if (a[0] < 0 || a[1] < 0 || a[1] >= NUM_TRACKS) return SONG_JOB_OK;
    {
        const int k = song_sr_at(s, (uint32_t)a[0]);
        const int pm = inst->tracks[a[1]].pad_mode;
        if (k < 0 || !(s->sr[k].flags & SONG_SR_UNIQUE) || ((s->sr[k].tracks >> a[1]) & 1u)) return SONG_JOB_OK;
        if (pm == PAD_MODE_AUDIO || pm == PAD_MODE_SLICER) return SONG_JOB_EMPTY;
        int slot[SONG_TRACKS] = {0};
        const uint8_t m = (uint8_t)(1u << a[1]);
        return song_uq_assign(inst, k, m, slot, m, m);
    }
}
static int songv_new(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "start len": an EMPTY unique region from step `start` (Josh,
     * 2026-12-02: "a way to create empty unique regions"), no track in it
     * yet — kept so (SONG_SR_KEEP) until deleted; tracks take copies into
     * it as into any unique region. Never past the next region or the
     * song's end. On a region, or no length: nothing (answered). A full
     * table (SONG_JOB_REGIONS), or no unique region left (SONG_JOB_UFULL). */
    song_nums(val, a, 2);
    if (a[0] < 0 || a[1] < 1 || (uint32_t)a[0] >= SONG_MAX_STEPS || song_sr_at(s, (uint32_t)a[0]) >= 0) return SONG_JOB_OK;
    if (s->sr_n >= SONG_SR_MAX) return SONG_JOB_REGIONS;
    if (song_uq_full(s, 1, 0)) return SONG_JOB_UFULL;
    {
        song_sr_t w;
        const int nk = song_sr_after(s, (uint32_t)a[0]);
        uint32_t room = (nk < s->sr_n ? s->sr[nk].start : SONG_MAX_STEPS) - (uint32_t)a[0];
        memset(&w, 0, sizeof w);
        w.start = (uint32_t)a[0];
        w.len = (uint32_t)a[1] < room ? (uint32_t)a[1] : room;
        w.id = song_sr_new_id(s);
        w.flags = SONG_SR_UNIQUE | SONG_SR_KEEP;
        song_sr_put(s, &w);
    }
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}
static int songv_out(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "pos t": track t out of the region over pos (a held step's region,
     * Josh 2026-12-02), the span found here so a screen a link behind
     * cannot clear the wrong steps. Silent there; a unique copy's row is
     * freed; a region left with no track goes (a kept one stays). A
     * region its hold is still making (sr_fresh) keeps growing, and
     * shrinks back to its longest clip left. Answered always. */
    song_nums(val, a, 2);
    const int k = a[0] < 0 || a[1] < 0 || a[1] >= SONG_TRACKS ? -1 : song_sr_at(s, (uint32_t)a[0]);
    if (k < 0 || !((s->sr[k].tracks >> a[1]) & 1u)) return SONG_JOB_OK;
    const int t = a[1];
    const uint32_t st = s->sr[k].start, en = st + s->sr[k].len;
    {
        const int e = song_split_err(inst, t, t + 1, st, en);
        if (e) return e;
    }
    (void)song_clear_range_track(inst, t, st, en);
    {
        song_sr_t x = s->sr[k];
        x.tracks &= (uint8_t)~(1u << t);
        x.lnk[t] = 0;
        song_sr_set(s, k, &x);
    }
    if (s->sr_fresh && s->sr[k].id == s->sr_fresh && s->sr[k].tracks) {
        uint32_t longest = 0;
        for (int u = 0; u < SONG_TRACKS; u++)
            if (((s->sr[k].tracks >> u) & 1u) && s->sr[k].lnk[u]) {
                const uint32_t n = song_content_steps(&inst->tracks[u], s->sr[k].lnk[u] - 1);
                if (n > longest) longest = n;
            }
        if (longest && longest < s->sr[k].len) {
            for (int u = 0; u < SONG_TRACKS; u++)
                if ((s->sr[k].tracks >> u) & 1u) (void)song_clear_range_track(inst, u, st + longest, en);
            song_sr_t x = s->sr[k];
            x.len = longest;
            song_sr_set(s, k, &x);
        }
    }
    song_recur(inst);
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}
static int songv_clr(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "-1 a b": clear steps [a, b) on every track, the regions cut as
     * their entries are, as a paste clears (a region across the range
     * splits, its second part a region of its own). Anything but -1 for
     * the track: nothing (answered). */
    song_nums(val, a, 3);
    if (a[0] != -1 || a[1] < 0 || a[2] <= a[1]) return SONG_JOB_OK;
    /* into a unique region: its parts written first */
    {
        const int u = song_uq_edit(inst, SONG_UQE_CLR, (uint32_t)a[1], (uint32_t)a[2], 0);
        if (u != SONG_ANS_PASS) return u;
    }
    {
        const int e = song_split_err(inst, 0, NUM_TRACKS, (uint32_t)a[1], (uint32_t)a[2]);
        if (e) return e;
    }
    song_sr_clear(inst, (uint32_t)a[1], (uint32_t)a[2]);
    song_recur(inst);
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}
static int songv_len(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "start len": the song-wide region covering step `start` lasts `len`
     * steps (at least one). Lengthening stops at the next region's start
     * (regions never overlap) and the song's end; anything else a track
     * holds in the new part makes way. Every entry of the region takes the
     * new length: a link loops to fill it, a copy plays as it loops. */
    song_nums(val, a, 2);
    if (a[0] < 0 || a[1] < 1) return SONG_JOB_OK;
    const int k = song_sr_at(s, (uint32_t)a[0]);
    if (k < 0) return SONG_JOB_OK;
    const song_sr_t *w = &s->sr[k];
    const uint32_t lim = (k + 1 < s->sr_n ? s->sr[k + 1].start : SONG_MAX_STEPS) - w->start;
    const uint32_t len = (uint32_t)a[1] < lim ? (uint32_t)a[1] : lim;
    const uint32_t end = w->start + w->len;
    if (len == w->len) return SONG_JOB_OK;
    if (len > w->len) {
        const int e = song_split_err_m(inst, w->tracks, end, w->start + len);
        if (e) return e;
        for (int t = 0; t < SONG_TRACKS; t++)
            if ((w->tracks >> t) & 1u) (void)song_clear_range_track(inst, t, end, w->start + len);
    }
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int i = 0; i < s->rg_n[t]; i++)
            if (s->rg[t][i].id == w->id) {
                song_pl_t r = song_pl(s, t, i);
                r.len = len;
                song_rg_put(s, t, i, &r);
            }
    {
        song_sr_t x = *w;
        x.len = len;
        song_sr_set(s, k, &x);
    }
    song_recur(inst);
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}
static int songv_ins(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "-1 at n": insert / remove n steps at `at` on every track and the
     * song's own data. Anything but -1 for the track: nothing (answered). */
    song_nums(val, a, 3);
    if (a[0] != -1 || a[1] < 0 || a[2] < 1) return SONG_JOB_OK;
    if (key[5] == 'i' && song_length(s) + (uint32_t)a[2] > SONG_MAX_STEPS) return SONG_JOB_BARS;
    /* into a unique region: its parts written first */
    {
        const int u = song_uq_edit(inst, key[5] == 'i' ? SONG_UQE_INS : SONG_UQE_RM, (uint32_t)a[1],
                                   key[5] == 'i' ? (uint32_t)a[1] : (uint32_t)(a[1] + a[2]), (uint32_t)a[2]);
        if (u != SONG_ANS_PASS) return u;
    }
    {
        const int64_t by = key[5] == 'i' ? (int64_t)a[2] : -(int64_t)a[2];
        const int e = song_shift_err(inst, -1, (uint32_t)a[1], by);
        if (e || !song_shift(inst, -1, (uint32_t)a[1], by)) return e ? e : SONG_JOB_ROWS;
    }
    song_recur(inst);
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}
static int songv_take(seq8_instance_t *inst, const char *key, const char *val) {
    song_take_launch(inst, val, 1);
    return SONG_ANS_NONE;
}
static int songv_au_bake(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    s->bake_ok = (uint8_t)song_au_bake(inst, val);   /* 1: loading (song_bake_land answers) */
    s->bake_seq++;
    return SONG_ANS_NONE;
}
static int songv_aud(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "a b": the region clip editor's loop, in place of the song loop;
     * anything else (or b <= a) ends it */
    a[0] = a[1] = -1;
    song_nums(val, a, 2);
    if (a[0] >= 0 && a[1] > a[0]) { s->aud = 1; s->aud_a = (uint32_t)a[0]; s->aud_b = (uint32_t)a[1]; }
    else { s->aud = 0; s->aud_a = s->aud_b = 0; }
    return SONG_ANS_NONE;
}
static int songv_edit(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "t id": the region clip editor is open on track t's clip in region
     * id (stopped: that clip now); "t 0" (or nothing) closes it */
    a[0] = a[1] = 0;
    song_nums(val, a, 2);
    if (a[0] >= 0 && a[0] < NUM_TRACKS && a[1] > 0 && a[1] < 256) {
        s->ed_t = (uint8_t)a[0]; s->ed_id = (uint8_t)a[1];
        /* only with nothing playing: under a playing clip (the song off,
         * clips running) the clip would switch under it */
        if (s->run == SONG_OFF && !inst->playing) song_ed_focus(inst);
    }
    else song_ed_close(inst);
    return SONG_ANS_NONE;
}
static int songv_rec(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    s->rec = val[0] == '1';
    return SONG_ANS_NONE;
}
static int songv_pa_rec(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    /* "<target> <val>": a point where the song is now */
    char tg[PA_TARGET_LEN];
    const char *p = val;
    song_lane_target(&p, tg);
    if (s->run == SONG_RUNNING && !s->enter && inst->playing)
        song_pa_put(inst, pa_target_id(inst, tg), song_pa_tick_now(inst), (uint16_t)clamp_i(my_atoi(p), 0, PA_VAL_MAX));
    return SONG_ANS_NONE;
}
static int songv_pa_set(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "<target> <tick> <val>" */
    char tg[PA_TARGET_LEN];
    const char *p = val;
    song_lane_target(&p, tg);
    song_nums(p, a, 2);
    if (a[0] >= 0 && a[1] >= 0)
        song_pa_put(inst, pa_target_id(inst, tg), (uint32_t)a[0], (uint16_t)clamp_i(a[1], 0, PA_VAL_MAX));
    return SONG_ANS_NONE;
}
static int songv_pa_rest(seq8_instance_t *inst, const char *key, const char *val) {
    /* "<target> <val> [1]": where a bus parameter rests (what the song
     * gives back when it stops). Without the 1 only a first value is kept. */
    char tg[PA_TARGET_LEN];
    int id, v, move;
    const char *p = val;
    song_lane_target(&p, tg);
    v = clamp_i(song_parse_num(&p), 0, PA_VAL_MAX);
    while (*p == ' ') p++;
    move = *p == '1';
    id = pa_target_id(inst, tg);
    if (id < 0 || v < 0) return SONG_ANS_NONE;
    if (!move && ((inst->pa_knob_valid >> id) & 1u)) return SONG_ANS_NONE;
    if (((inst->pa_knob_valid >> id) & 1u) && inst->pa_knob[id] == (uint16_t)v) return SONG_ANS_NONE;
    inst->pa_knob[id] = (uint16_t)v;
    inst->pa_knob_valid |= 1ull << id;
    pa_mark_dirty(inst);
    return SONG_ANS_NONE;
}
static int songv_pa_del(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    song_pa_lane_t *l = song_pa_find(s, pa_target_lookup(inst, val));
    if (l) { song_pa_free(inst, l); return SONG_ANS_NONE | SONG_ANS_CHANGED; }
    return SONG_ANS_NONE;
}
static int songv_pa_clear(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int any = 0;
    for (int li = 0; li < SONG_PA_LANES; li++)
        if (s->pa[li].used) { song_pa_free(inst, &s->pa[li]); any = 1; }
    return any ? SONG_ANS_NONE | SONG_ANS_CHANGED : SONG_ANS_NONE;
}
static int songv_ms_clear(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int r = SONG_ANS_NONE;
    if (s->ms_n) {
        s->ms_n = s->ms_cur = 0;
        s->ms_base_mute = s->ms_base_solo = 0;
        r |= SONG_ANS_CHANGED;  /* (song_changed now runs after ms_full is cleared: it never reads it) */
    }
    s->ms_full = 0;
    return r;
}
static int songv_loop_clear(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    if (s->loop_set) {
        s->loop_set = s->loop_on = 0;
        s->loop_a = s->loop_b = 0;
        return SONG_ANS_NONE | SONG_ANS_CHANGED;
    }
    return SONG_ANS_NONE;
}
static int songv_loop_on(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    const int v = val[0] == '1' && s->loop_set;
    if (s->loop_on != v) { s->loop_on = (uint8_t)v; return SONG_ANS_NONE | SONG_ANS_CHANGED; }
    return SONG_ANS_NONE;
}
static int songv_loop(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "a b": steps, b exclusive. The on/off state is kept. */
    song_nums(val, a, 2);
    if (a[0] >= 0 && a[1] > a[0] && (uint32_t)a[1] <= SONG_MAX_STEPS) {
        s->loop_set = 1;
        s->loop_a = (uint32_t)a[0];
        s->loop_b = (uint32_t)a[1];
        return SONG_ANS_NONE | SONG_ANS_CHANGED;
    }
    return SONG_ANS_NONE;
}
static int songv_none(seq8_instance_t *inst, const char *key, const char *val) {
    return SONG_ANS_NONE;       /* an unknown song_ key: a no-op */
}

/* Every song_ key the engine takes. A key is matched exactly (none is matched
 * by prefix; the caller claims the whole song_ prefix), and no key appears
 * twice, so the order does not matter. A key not listed is song_verb_none: no
 * flags, so it still ends a new region's growth. Comments mark memberships
 * kept as they were that might look odd. */
static const song_verb_t song_verbs[] = {
    { "song_undo_drop",  SONG_V_HISTORY,                        songv_undo_drop },
    { "song_undo",       SONG_V_HISTORY,                        songv_undo },
    { "song_redo",       SONG_V_HISTORY,                        songv_undo },
    { "song_clear",      0,                                     songv_clear },     /* (leaves no step) */
    { "song_link",       SONG_V_UNDO | SONG_V_KEEP | SONG_V_GROW, songv_link },
    { "song_link_row",   SONG_V_UNDO | SONG_V_KEEP | SONG_V_GROW, songv_link_row },
    { "song_link_done",  SONG_V_GROW_END,                       songv_link_done }, /* (no step of its own; ends growth) */
    { "song_unique",     SONG_V_UNDO | SONG_V_BUILD,            songv_unique },
    { "song_color",      SONG_V_UNDO,                           songv_color },
    { "song_split",      SONG_V_UNDO,                           songv_split },
    { "song_paste",      SONG_V_UNDO,                           songv_paste },
    { "song_combine",    SONG_V_UNDO | SONG_V_BUILD,            songv_combine },
    { "song_play",       SONG_V_KEEP,                           songv_play },
    { "song_jump",       SONG_V_KEEP,                           songv_jump },
    { "song_back",       SONG_V_KEEP,                           songv_back },
    { "song_blank",      SONG_V_UNDO,                           songv_blank },
    { "song_new",        SONG_V_UNDO,                           songv_new },
    /* (taking a mis-tapped clip back out is part of the gesture) */
    { "song_out",        SONG_V_UNDO | SONG_V_KEEP,             songv_out },
    { "song_clr",        SONG_V_UNDO,                           songv_clr },
    { "song_len",        SONG_V_UNDO,                           songv_len },
    { "song_ins",        SONG_V_UNDO,                           songv_ins },
    { "song_rm",         SONG_V_UNDO,                           songv_ins },
    { "song_take",       0,                                     songv_take },      /* (ends growth) */
    { "song_au_bake",    0,                                     songv_au_bake },   /* (ends growth) */
    { "song_aud",        SONG_V_KEEP,                           songv_aud },
    { "song_edit",       SONG_V_KEEP,                           songv_edit },
    { "song_rec",        0,                                     songv_rec },       /* (ends growth) */
    /* the lane, mute / solo and loop edits leave no undo step; the lane and
     * mute / solo ones end growth, the loop ones do not */
    { "song_pa_rec",     0,                                     songv_pa_rec },
    { "song_pa_set",     0,                                     songv_pa_set },
    { "song_pa_rest",    0,                                     songv_pa_rest },
    { "song_pa_del",     0,                                     songv_pa_del },
    { "song_pa_clear",   0,                                     songv_pa_clear },
    { "song_ms_clear",   0,                                     songv_ms_clear },
    { "song_loop_clear", SONG_V_KEEP,                           songv_loop_clear },
    { "song_loop_on",    SONG_V_KEEP,                           songv_loop_on },
    { "song_loop",       SONG_V_KEEP,                           songv_loop },
};
static const song_verb_t song_verb_none = { "", 0, songv_none };

/* The key's row: one linear scan, no allocation (set_param is on the SPI thread). */
static const song_verb_t *song_verb_find(const char *key) {
    for (size_t i = 0; i < sizeof song_verbs / sizeof song_verbs[0]; i++)
        if (!strcmp(key, song_verbs[i].key)) return &song_verbs[i];
    return &song_verb_none;
}

/* Runs the verb's handler, ending a new region's growth first unless the
 * verb keeps it. */
static int song_verb_run(seq8_instance_t *inst, const song_verb_t *v, const char *key, const char *val) {
    /* a region made by song_link grows only while its gesture lasts: any
     * EDIT of the song ends it. Transport and loop keys are not edits — Play
     * with a step held is part of the same gesture (and its song_play is sent
     * at once, so it may land between the links that make the region). */
    if (!(v->flags & SONG_V_KEEP)) inst->song.sr_fresh = 0;
    return v->fn(inst, key, val);
}

/* A handler's answer (SONG_ANS_*), given: the song changed first (rev moves,
 * song_changed), then the answer recorded (job_err, job_seq), unless there is
 * none to give now. The one place an edit's answer is recorded; the job layer
 * answers the edits that queued jobs, when they end. */
static void song_ans(seq8_instance_t *inst, int r) {
    if (r & SONG_ANS_CHANGED) song_changed(inst);
    if (SONG_ANS_CODE(r) != SONG_ANS_NONE) song_refuse(&inst->song, SONG_ANS_CODE(r));
}

/* While the transport runs, only what rebuilds a region's content under the
 * playhead is refused (Josh, 2026-12-04): Combine and Make unique,
 * each answered SONG_JOB_PLAYING with nothing changed, and Undo or Redo of a
 * step one of them made (song_ud_apply, the step's `build`). Every other
 * timeline edit and its Undo and Redo run while playing. */
/* Consumes the whole song_ prefix: an unknown key is a no-op. Positions and
 * lengths are master steps. */
static int song_set_param(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    const song_verb_t *v = song_verb_find(key);
    SONG_GEN_VERIFY(s, key);
    song_ud_commit(inst);           /* (an edit before this one whose job has since answered) */
    if (v->flags & SONG_V_HISTORY) {
        song_ans(inst, v->fn(inst, key, val));
        return 1;
    }
    /* the song screen's edits are each one undo step; a region still being
     * made (its step held, its tracks tapped in) is one step with all its
     * links. Anything else that changes the regions (Clear Song, a load)
     * leaves no step: the table no longer hashes to it */
    const int grows = song_ud_grows(s, v, val);
    const int begun = (v->flags & SONG_V_UNDO) && !s->ud_pend && !grows
                    ? song_ud_begin(inst, (v->flags & SONG_V_BUILD) != 0) : 0;
    const uint32_t jseq0 = s->job_seq;
    song_ans(inst, song_verb_run(inst, v, key, val));
    if (begun && s->job_seq != jseq0 && song_ud_room(s->job_err)
        && (s->ud[SONG_UD_UNDO].ok || s->ud[SONG_UD_REDO].ok) && song_ud_holds_room(inst)
        && song_ud_same(s, &s->ud[SONG_UD_STAGE])) {
        /* refused for room while an undo step keeps rows the song does not
         * use: the step goes, and the edit is tried once more — its refusal
         * taken back (job_seq as it was before it; job_err cleared to OK,
         * which an edit that then queues a job leaves showing until that
         * job answers — kept as it always was) */
        song_ud_drop(inst);
        s->job_seq = jseq0;
        s->job_err = SONG_JOB_OK;
        song_ans(inst, song_verb_run(inst, v, key, val));
    }
    if (begun && s->job_seq == jseq0 && s->ud_pend && song_ud_idle(inst)) {
        /* begun, then neither answered nor anything left building: an edit
         * that did nothing. It answers, so the begun step commits away and
         * Undo is not left BUSY behind it */
        song_ans(inst, SONG_JOB_EMPTY);
    }
    if (grows) song_ud_extend(inst);
    song_ud_commit(inst);
    song_ud_check(inst);
    SONG_GEN_VERIFY(s, key);
    return 1;
}

/* ---- readback ---------------------------------------------------------- */

/* Returns -2 for a key that is not the song's. */
static int song_get_param(const seq8_instance_t *inst, const char *key, char *out, int out_len) {
    const song_t *s = &inst->song;
    if (!strncmp(key, "song_src_", 9)) {
        /* "song_src_<t>_<c>": the Session clip track t came from when the song
         * (or the region clip editor) put it on hidden row c — the one it goes
         * back to when the song lets go (song_release_tracks). The UI's
         * sidecar saves it in the hidden row's place: a hidden row is not a
         * clip the project can reopen on. 0 for none. */
        const char *q = key + 9;
        const int t = song_parse_num(&q);
        if (t < 0 || t >= NUM_TRACKS || *q != '_') return -2;
        q++;
        const int c = song_parse_num(&q);
        if (c < 0 || *q) return -2;
        const int src = c < NUM_CLIPS ? c : (s->prev_clip[t] < NUM_CLIPS ? s->prev_clip[t] : 0);
        return snprintf(out, (size_t)out_len, "%d", src);
    }
    if (!strcmp(key, "song_digest")) {
        /* "rev length loopset loopon a b jobs jerr jseq udseq|" — read every few
         * ticks in Song mode, so nothing here walks the clips */
        int n = snprintf(out, (size_t)out_len, "%u %u %d %d %u %u %d %d %u %u|", (unsigned)s->rev,
                         (unsigned)song_length(s), s->loop_set, s->loop_on, (unsigned)s->loop_a,
                         (unsigned)s->loop_b, (int)(uint8_t)(s->job_head - s->job_tail), s->job_err,
                         (unsigned)s->job_seq, (unsigned)s->ud_seq);
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_comps")) {
        /* the composites (Audio tracks' combined regions, each still several
         * samples): "bake_seq bake_ok|t:id:start:len:off:span;…" */
        int n = snprintf(out, (size_t)out_len, "%u %d|", (unsigned)s->bake_seq, s->bake_ok);
        for (int t = 0; t < SONG_TRACKS; t++)
            for (int i = 0; i < s->rg_n[t] && n < out_len - 64; i++) {
                const song_rg_t *r = &s->rg[t][i];
                const song_span_t sp = song_sp(s, t, i);
                const au_clip_t *ca = song_comp(inst, t, r);
                if (!ca) continue;
                n += snprintf(out + n, (size_t)(out_len - n), "%d:%d:%u:%u:%u:%u;", t, r->id, (unsigned)sp.start,
                              (unsigned)sp.len, (unsigned)r->off, (unsigned)ca->pspan);
            }
        return n < out_len ? n : out_len - 1;
    }
    if (!strncmp(key, "song_rg_", 8)) {
        /* song_rg_<t> = "n|start:len:off:loop:row;…" (loop: always 1) */
        const char *q = key + 8;
        int t = song_parse_num(&q), n;
        if (t < 0 || t >= NUM_TRACKS) return snprintf(out, (size_t)out_len, "0|");
        n = snprintf(out, (size_t)out_len, "%d|", s->rg_n[t]);
        for (int i = 0; i < s->rg_n[t] && n < out_len - 48; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const song_span_t sp = song_sp(s, t, i);
            /* (loop retired: every entry loops; kept so the format does not move) */
            n += snprintf(out + n, (size_t)(out_len - n), "%u:%u:%u:%d:%d;", (unsigned)sp.start,
                          (unsigned)sp.len, (unsigned)r->off, 1, r->row);
        }
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_sr")) {
        /* the song-wide regions: "n|id:start:len:flags:tracks:s0.s1.s2.s3.s4.s5.s6.s7:color;…",
         * tracks a bit per track with a region in it, sT its linked Session
         * slot (-1: none, or a copy), color its step color (0: its kind's) */
        int n = snprintf(out, (size_t)out_len, "%d|", s->sr_n);
        for (int k = 0; k < s->sr_n && n < out_len - 96; k++) {
            const song_sr_t *w = &s->sr[k];
            n += snprintf(out + n, (size_t)(out_len - n), "%d:%u:%u:%d:%d:", w->id, (unsigned)w->start,
                          (unsigned)w->len, w->flags, w->tracks);
            for (int t = 0; t < SONG_TRACKS; t++)
                n += snprintf(out + n, (size_t)(out_len - n), "%d%c", (int)w->lnk[t] - 1, t < SONG_TRACKS - 1 ? '.' : ':');
            n += snprintf(out + n, (size_t)(out_len - n), "%d;", w->color);
        }
        return n < out_len ? n : out_len - 1;
    }
    if (!strncmp(key, "song_rgx_", 9)) {
        /* song_rgx_<t> = "n|slot:id;…", beside song_rg_<t> entry for entry:
         * slot the Session slot a link plays (-1: a copy, its own row), id
         * its song-wide region (0: none) */
        const char *q = key + 9;
        int t = song_parse_num(&q), n;
        if (t < 0 || t >= NUM_TRACKS) return snprintf(out, (size_t)out_len, "0|");
        n = snprintf(out, (size_t)out_len, "%d|", s->rg_n[t]);
        for (int i = 0; i < s->rg_n[t] && n < out_len - 16; i++)
            n += snprintf(out + n, (size_t)(out_len - n), "%d:%d;", SONG_RG_SLOT(&s->rg[t][i]), s->rg[t][i].id);
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_cs")) {
        /* "n n …": each track's Session slots' content length in master steps
         * (song_content_steps: the loop window at the clip's resolution, a
         * drum clip's longest lane), track by track — what a new region
         * made from that slot lasts */
        int n = 0;
        out[0] = '\0';
        for (int t = 0; t < NUM_TRACKS && n < out_len - 12; t++)
            for (int c = 0; c < NUM_CLIPS && n < out_len - 12; c++)
                n += snprintf(out + n, (size_t)(out_len - n), "%s%u", n ? " " : "",
                              (unsigned)song_content_steps(&inst->tracks[t], c));
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_pos")) {
        /* "run pos off": run 0 off, 1 playing; off = tracks off the song */
        if (s->run == SONG_OFF) return snprintf(out, (size_t)out_len, "0 0 0");
        return snprintf(out, (size_t)out_len, "1 %u %d", (unsigned)(s->enter ? s->from : song_pos(inst)), s->off);
    }
    if (!strcmp(key, "song_pa")) {
        /* "n|target,count;…": the song lanes */
        int lanes = 0, n;
        for (int li = 0; li < SONG_PA_LANES; li++) if (s->pa[li].used && s->pa[li].count) lanes++;
        n = snprintf(out, (size_t)out_len, "%d|", lanes);
        for (int li = 0; li < SONG_PA_LANES && n < out_len - 1; li++) {
            const song_pa_lane_t *l = &s->pa[li];
            if (!l->used || !l->count || l->target >= PA_MAX_TARGETS) continue;
            n += snprintf(out + n, (size_t)(out_len - n), "%s,%d;", inst->pa_targets[l->target], l->count);
        }
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_ms")) {
        /* "events full record rev rseq rerr" */
        int n = snprintf(out, (size_t)out_len, "%d %d %d %u %u %d", s->ms_n, s->ms_full, s->rec,
                         (unsigned)s->ms_rev, (unsigned)s->rec_seq, s->rec_err);
        return n < out_len ? n : out_len - 1;
    }
    return -2;
}

/* ---- the state file ---------------------------------------------------- */

/* Writes nothing without song data, which is what keeps a project with no song
 * byte-identical to one saved before Song mode existed. The regions' clips are
 * saved with every other clip (their rows are in song_save_mask; a row only
 * an undo step keeps is not written, so a song deleted down to nothing saves
 * no hidden clip either). */
static void song_serialize(const seq8_instance_t *inst, FILE *fp) {
    const song_t *s = &inst->song;
    int first = 1;
    if (!song_has_data(inst)) return;
    /* v3: "sgr" entries are t:start:len:off:loop:row:lnk:id (loop: always 1,
     * retired — every entry loops; lnk = Session
     * slot + 1 for a link, 0 for a copy; id its song-wide region, 0 none),
     * then :cin:cq:ca:cb:cout:ce:c0:cat for a combined copy with an edge a
     * linked clip carried on across, or pressure held past its end, or baked
     * (song_edge_t.cin; absent otherwise; cat's top bit: baked, song_edge_t.bk), and
     * "sgw" holds the song-wide regions, id:start:len:flags[:color] (color
     * only when not the default). A region's tracks
     * and links are not written: its entries say them (song_sr_reconcile). */
    fputs(",\"sgv\":3,\"sgr\":\"", fp);
    /* Read once and bounded: the save worker runs this against a live song. */
    for (int t = 0; t < SONG_TRACKS; t++) {
        const int n = __atomic_load_n(&s->rg_n[t], __ATOMIC_RELAXED);
        for (int i = 0; i < n && i < SONG_ROWS; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const song_span_t sp = song_sp(s, t, i);
            /* (loop retired: every entry loops; kept so the format does not move) */
            fprintf(fp, "%s%d:%u:%u:%u:%d:%d:%d:%d", first ? "" : ";", t, (unsigned)sp.start,
                    (unsigned)sp.len, (unsigned)r->off, 1, r->row, r->lnk, r->id);
            song_edge_save(fp, &r->e);      /* a combined copy's edges, when it has any */
            first = 0;
        }
    }
    fputc('"', fp);
    {
        const int sn = __atomic_load_n(&s->sr_n, __ATOMIC_RELAXED);
        if (sn > 0) {
            fputs(",\"sgw\":\"", fp);
            for (int k = 0; k < sn && k < SONG_SR_MAX; k++) {
                /* the color only when one was chosen: a song of default
                 * colors saves exactly as it did before colors */
                fprintf(fp, "%s%d:%u:%u:%d", k ? ";" : "", s->sr[k].id, (unsigned)s->sr[k].start,
                        (unsigned)s->sr[k].len, s->sr[k].flags);
                if (s->sr[k].color) fprintf(fp, ":%d", s->sr[k].color);
            }
            fputc('"', fp);
        }
    }
    {   /* the rows composites name as parts (only when there are any) */
        uint64_t pm[SONG_TRACKS];
        int any = 0;
        for (int t = 0; t < SONG_TRACKS; t++) any |= (pm[t] = __atomic_load_n(&s->prows[t], __ATOMIC_RELAXED)) != 0;
        if (any) {
            fputs(",\"sgp\":\"", fp);
            for (int t = 0; t < SONG_TRACKS; t++) fprintf(fp, "%s%llu", t ? "." : "", (unsigned long long)pm[t]);
            fputc('"', fp);
        }
    }
    if (s->loop_set)
        fprintf(fp, ",\"sgl\":\"%d:%u:%u\"", s->loop_on, (unsigned)s->loop_a, (unsigned)s->loop_b);
    {
        const int ms_n = __atomic_load_n(&s->ms_n, __ATOMIC_RELAXED);
        if (ms_n > 0) {
            fprintf(fp, ",\"sgm\":\"%d.%d|", s->ms_base_mute, s->ms_base_solo);
            for (int i = 0; i < ms_n && i < SONG_MS_MAX; i++)
                fprintf(fp, "%s%u:%d", i ? ";" : "", (unsigned)s->ms[i].step, s->ms[i].bits);
            fputc('"', fp);
        }
    }
    song_pa_serialize(inst, fp);
}

/* Only a v3 song is read. v1 (sections) and v2 (per-track regions only)
 * never shipped: they load as no song, as does anything newer. */
static void song_parse(seq8_instance_t *inst, const char *buf) {
    song_t *s = &inst->song;
    const char *p;
    song_reset(inst);
    {
        const char *v = strstr(buf, "\"sgv\":");
        if (!v || my_atoi(v + 6) != 3) return;
    }
    if (json_str_value(buf, "sgw", &p)) {
        /* the song-wide regions: sorted, never overlapping, ids unique */
        uint8_t used[256] = {0};
        while (*p && *p != '"' && s->sr_n < SONG_SR_MAX) {
            /* id:start:len:flags, then :color (a song saved before colors
             * has none: the default) */
            int v[5] = {0, 0, 0, 0, 0};
            if (!song_parse_fields(&p, v, 4)) break;
            if (*p == ':') {
                p++;
                v[4] = song_parse_num(&p);
                if (v[4] < 0) break;
            }
            if (v[0] >= 1 && v[0] <= 255 && !used[v[0]] && v[2] >= 1
                && (uint32_t)v[1] + (uint32_t)v[2] <= SONG_MAX_STEPS
                && (!s->sr_n || s->sr[s->sr_n - 1].start + s->sr[s->sr_n - 1].len <= (uint32_t)v[1])) {
                song_sr_t w;
                memset(&w, 0, sizeof w);
                w.id = (uint8_t)v[0];
                w.start = (uint32_t)v[1];
                w.len = (uint32_t)v[2];
                w.flags = (uint8_t)(v[3] & (SONG_SR_UNIQUE | SONG_SR_BAKED | SONG_SR_KEEP));
                w.color = (uint8_t)(v[4] <= 127 ? v[4] : 0);
                song_sr_put(s, &w);              /* (after every region before it: at the end) */
                used[v[0]] = 1;
            }
            if (*p == ';') p++;
        }
    }
    if (json_str_value(buf, "sgr", &p)) {
        uint64_t seen[SONG_TRACKS] = {0};
        while (*p && *p != '"') {
            int v[8];
            if (!song_parse_fields(&p, v, 8)) break;
            int ce[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };  /* a combined copy's edges, when written */
            if (*p == ':') {
                p++;
                if (!song_parse_fields(&p, ce, 8)) break;
            }
            const int linked = v[6] > 0;
            if (v[0] < NUM_TRACKS && v[2] >= 1 && v[7] <= 255
                && (linked ? v[6] <= NUM_CLIPS : v[5] < SONG_ROWS)
                && (uint32_t)v[1] + (uint32_t)v[2] <= SONG_MAX_STEPS
                && (linked || !((seen[v[0]] >> v[5]) & 1u)) && s->rg_n[v[0]] < SONG_ROWS) {
                song_rg_t r;
                const int t = v[0];
                memset(&r, 0, sizeof r);
                r.off = (uint32_t)v[3] < SONG_MAX_STEPS ? (uint32_t)v[3] : 0;
                /* (v[4], the retired loop field: ignored — every entry loops) */
                r.lnk = (uint8_t)(linked ? v[6] : 0);
                r.row = linked ? SONG_RG_NONE : (uint8_t)v[5];
                r.id = (uint8_t)v[7];
                if (!linked) song_edge_load(&r.e, ce);   /* a copy's edges (song_edge_load) */
                /* the store relies on order and no overlap: anything else is dropped */
                if (!s->rg_n[t] || song_rg_end(s, t, s->rg_n[t] - 1) <= (uint32_t)v[1]) {
                    song_pl_t pl;
                    pl.start = (uint32_t)v[1]; pl.len = (uint32_t)v[2]; pl.r = r;
                    if (!linked) hid_row_ensure(inst, r.row);   /* FIRST: the row's clip is bound before
                                                                * the save worker can see the row in the store */
                    song_rg_insert(s, t, &pl);  /* (after every entry before it: at the end) */
                    if (!linked) seen[t] |= 1ull << r.row;
                }
            }
            if (*p == ';') p++;
        }
    }
    if ((p = song_sgp_find(buf, 0)) != NULL) {
        /* a composite's parts: their rows in use (and loaded) before the
         * clips are read; song_parts_sync settles them once the song changes */
        for (int t = 0; t < SONG_TRACKS && *p && *p != '"'; t++) {
            char *e;
            const unsigned long long m = strtoull(p, &e, 10);
            if (e == p) break;
            p = e;
            s->prows[t] = (uint64_t)m;
            for (int h = 0; h < SONG_ROWS; h++) if ((m >> h) & 1u) hid_row_ensure(inst, h);
            if (*p == '.') p++;
        }
    }
    {   /* an entry naming a region "sgw" does not hold (that part of the file
         * missing or cut short): its region made again from it — its id, span
         * and kind — where that fits the table; an entry that still joins none
         * (or names none) goes, never kept as a region with no id that plays
         * but that the screen cannot show */
        for (int t = 0; t < SONG_TRACKS; t++)
            for (int i = 0; i < s->rg_n[t]; i++) {
                const song_rg_t *r = &s->rg[t][i];
                const song_span_t sp = song_sp(s, t, i);
                if (!r->id) continue;
                if (song_sr_id(s, r->id) >= 0 || s->sr_n >= SONG_SR_MAX) continue;
                int clash = 0;
                for (int k = 0; k < s->sr_n && !clash; k++)
                    clash = s->sr[k].start < sp.start + sp.len && sp.start < s->sr[k].start + s->sr[k].len;
                if (clash) continue;
                song_sr_t w;
                memset(&w, 0, sizeof w);
                w.id = r->id; w.start = sp.start; w.len = sp.len;
                w.flags = SONG_RG_LINKED(r) ? 0 : SONG_SR_UNIQUE;
                song_sr_put(s, &w);
            }
        song_sr_reconcile(inst, 1);
    }
    if (json_str_value(buf, "sgl", &p)) {
        const int on = song_parse_num(&p);
        const int a = song_parse_next(&p, ':');
        const int b = song_parse_next(&p, ':');
        if (on >= 0 && a >= 0 && b > a && (uint32_t)b <= SONG_MAX_STEPS) {   /* (bounded as the song_loop verb) */
            s->loop_set = 1;
            s->loop_on = on ? 1 : 0;
            s->loop_a = (uint32_t)a;
            s->loop_b = (uint32_t)b;
        }
    }
    if (json_str_value(buf, "sgm", &p)) {
        const int bm = song_parse_num(&p);
        const int bs = song_parse_next(&p, '.');
        uint32_t prev = 0;
        if (bm >= 0 && bm <= 255 && bs >= 0 && bs <= 255 && *p == '|') {
            p++;
            s->ms_base_mute = (uint8_t)bm;
            s->ms_base_solo = (uint8_t)bs;
            while (*p && *p != '"' && s->ms_n < SONG_MS_MAX) {
                const int step = song_parse_num(&p);
                const int bits = song_parse_next(&p, ':');
                if (step < 0 || bits < 0 || bits >= NUM_TRACKS << 2) break;
                if ((uint32_t)step < prev) break;      /* the store relies on the order */
                prev = (uint32_t)step;
                memset(&s->ms[s->ms_n], 0, sizeof s->ms[0]);
                s->ms[s->ms_n].step = (uint32_t)step;
                s->ms[s->ms_n].bits = (uint8_t)bits;
                s->ms_n++;
                if (*p == ';') p++;
            }
        }
    }
}

/* The last step before this track's region changes: nothing plays ahead of its
 * tick (a note played early could belong to a region about to be replaced). */
static int song_edge(const seq8_instance_t *inst, int t) {
    const song_t *s = &inst->song;
    uint32_t next;
    if (s->run != SONG_RUNNING || s->enter || ((s->off >> t) & 1u)) return 0;
    next = song_pos(inst) + 1;
    {
        uint32_t la, lb;
        if (song_lp(s, &la, &lb) && next >= lb && next - 1 < lb) return 1;
    }
    {
        const int i = song_rg_at(s, t, next);
        return (((i < 0 ? SONG_RG_NONE : (uint8_t)i) != song_cur(s, t) || ((s->replace >> t) & 1u)) && !song_continues(inst, t, i)
                && !song_edge_cont_now(inst, t, i))
               || song_part_moved(inst, t, i, next);
    }
}
