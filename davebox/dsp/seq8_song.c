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
