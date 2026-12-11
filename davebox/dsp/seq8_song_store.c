/* seq8_song_store.c — the song's store: the only writers of the region
 * tables (each write moves song_t.gen), the span an entry reads through its
 * region's id, an Audio track's composite regions, keeping the song-wide
 * regions and the per-track entries true to each other, a region's content
 * and its hidden rows, and finding a region by position.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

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

/* ---- song-wide regions: keeping the table and the per-track store true -- */

static uint8_t song_sr_new_id(const song_t *s);
static uint8_t song_sr_take_id(song_t *s);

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
            add.id = song_sr_take_id(s);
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
    song_ed_follow(inst);                        /* the region clip editor's clip, as the region now is */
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
    /* ...and a Slicer step holding that copy's notes (shu_snap) */
    for (int k = 0; inst->undo_valid && inst->undo_slc_t == t && k < (int)inst->shu_n[0]; k++)
        if (inst->shu_c[0][k] == c) inst->undo_valid = 0;
    for (int k = 0; inst->redo_valid && inst->redo_slc_t == t && k < (int)inst->shu_n[1]; k++)
        if (inst->shu_c[1][k] == c) inst->redo_valid = 0;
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

/* How far the song reaches for an insert at `at`: its length, or the loop's
 * end when the insert moves it past that (a loop is state the song saves, and
 * it holds no more than SONG_MAX_STEPS either). */
static uint32_t song_reach(const song_t *s, uint32_t at) {
    const uint32_t e = song_length(s);
    return s->loop_set && at < s->loop_b && s->loop_b > e ? s->loop_b : e;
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
/* A new region's id, taken: every region a Session cut's links were moved in
 * (lmv_ids, for that cut's clip Undo) is a region that is in the table, so an
 * id handed out again now is another region's, not the one moved. */
static uint8_t song_sr_take_id(song_t *s) {
    const uint8_t id = song_sr_new_id(s);
    for (int t = 0; t < SONG_TRACKS; t++) s->lmv_ids[t][id >> 3] &= (uint8_t)~(1u << (id & 7));
    return id;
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
