/* seq8_song_io.c — the song's part of the state file: the number parsing its
 * fields and the song_ keys' values are read with, the reset and load
 * bookkeeping, song_serialize and song_parse.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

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
    /* (and the recording's outcome counter, for the same reason; a recording
     * still on goes with the song, and says so: MOVED) */
    const int sq_on = s->sq.st != SONG_SQ_IDLE;
    const uint32_t sqseq = s->sq.seq + (sq_on ? 1u : 0u);
    const uint8_t sqerr = sq_on ? (uint8_t)SONG_JOB_MOVED : s->sq.err;
    if (s->sq.st == SONG_SQ_COUNT && inst->count_in_song) {   /* (its count-in goes with it) */
        inst->count_in_ticks = 0;
        inst->count_in_song = 0;
    }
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
    s->sq.seq = sqseq;
    s->sq.err = sqerr;
}

static int song_has_data(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    return song_has_regions(s) || s->sr_n || s->loop_set || s->ms_n || song_pa_has_data(s);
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
