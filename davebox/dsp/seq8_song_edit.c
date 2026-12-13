/* seq8_song_edit.c — the region edits: clearing a range on a track,
 * splitting a region, inserting and removing time, a song-wide clear and
 * paste, linking Session clips into a region, and a Session cut's links
 * following its clip.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

/* The copy of track t whose row is clip slot c (the first; a link has no
 * row), or -1. */
static int song_rg_on_clip(const song_t *s, int t, int c) {
    for (int i = 0; i < s->rg_n[t]; i++)
        if (!SONG_RG_LINKED(&s->rg[t][i]) && CLIP_HID0 + s->rg[t][i].row == c) return i;
    return -1;
}

/* Clip slot c of track t is a unique region's copy: the ticks of it the region
 * plays, [*from, the answer), and the song's tick it starts on (*at). 0 = no region plays it, or it is a combined
 * Audio region's parts (one clip does not hold what it plays). */
static uint32_t song_copy_span(const seq8_instance_t *inst, int t, int c, uint32_t *from, uint32_t *at) {
    const song_t *s = &inst->song;
    if (from) *from = 0;
    if (at) *at = 0;
    if (t < 0 || t >= SONG_TRACKS || c < CLIP_HID0 || c >= CLIP_SLOTS) return 0;
    const int i = song_rg_on_clip(s, t, c);
    if (i < 0 || song_comp(inst, t, &s->rg[t][i])) return 0;
    if (from) *from = s->rg[t][i].off * (uint32_t)TICKS_PER_STEP;
    if (at) *at = song_st(s, t, i) * (uint32_t)TICKS_PER_STEP;
    return (s->rg[t][i].off + song_ln(s, t, i)) * (uint32_t)TICKS_PER_STEP;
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

static uint8_t song_sr_take_id(song_t *s);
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
    add.id = song_sr_take_id(s);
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
    add.id = song_sr_take_id(s);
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
    if (mode == 1 && (uint64_t)song_reach(s, at) + L > SONG_MAX_STEPS) return SONG_JOB_BARS;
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
        nw.id = song_sr_take_id(s);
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
        w.id = song_sr_take_id(s);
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
