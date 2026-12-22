/* seq8_state.c — state persistence: JSON parse helpers + serialize + load/migration.
 * #include'd verbatim into seq8.c's single translation unit at the original block
 * position (declaration order and static visibility identical). Not compiled
 * standalone — relies on seq8.c's prior type/decl context. */
/* --- State persistence (Option C: cold-boot recovery) ------------------- */

/* --- JSON key index ----------------------------------------------------
 * Every getter below used to strstr() from the START of the whole buffer, so
 * a load cost O(keys x filesize). Measured 2026-09-08 on this tree:
 * seq8_load_state issues 14,931 full-buffer scans, and the count is fixed by
 * the loop bounds (NUM_TRACKS x NUM_CLIPS), NOT by content — so a brand-new
 * EMPTY project scanned 64.9 MB to parse its own 4.4 KB file, and 95-97% of
 * seq8_load_state's time was inside strstr. All of it on the SPI callback.
 * (`param-slow` named it on device as overtake_dsp:state_load, 7.8-38.9 ms
 * against a 2.9 ms audio block.)
 *
 * This is one pass that records where each `"name":` occurs; the getters then
 * probe a hash table instead of rescanning.
 *
 * ⚠⚠ EQUIVALENCE WITH strstr IS THE WHOLE CONTRACT, and it is subtler than it
 * looks. strstr finds the FIRST occurrence of `"name":` ANYWHERE, including
 * inside a value — so the index must register every such position, keep the
 * FIRST for a repeated name, and must not "parse" its way past one.
 * That is why the scan below restarts at every opening quote (i+1) rather
 * than skipping to the end of the string it just read: on `"a"b":1` the
 * skipping version misses `"b":` and strstr does not. Since every needle is
 * `"<key>":` and no key contains a quote, "the first quote after position i"
 * IS the needle's closing quote, so scanning from each quote position gives
 * exactly strstr's match set.
 *
 * Anything unexpected (overflow, an unterminated string) sets buf = NULL and
 * every getter falls back to strstr, so the index is never load-bearing for
 * correctness. Under SEQ8_TESTING each lookup is cross-checked against the
 * strstr it replaces and a disagreement aborts — the whole suite therefore
 * runs both implementations and compares.
 *
 * Single-threaded by construction: seq8_load_state runs on the SPI callback
 * only, one instance at a time. */
#define JIDX_CAP       131072 /* power of two; only what a file needs is touched */
#define JIDX_MIN_CAP   2048   /* real files without a song carry 324-451 keys */
#define JIDX_MAX_KEYS  65536  /* load factor 0.5 — a save over this is refused */
#define JIDX_MAX_NAME    63   /* a longer name cannot be a needle: the getters
                               * build them with snprintf into char[64]/[48] */

typedef struct {
    const char *name;   /* into the state buffer; NOT nul-terminated */
    const char *val;    /* first char after the ':' */
    uint16_t    nlen;
} jidx_ent_t;

static struct {
    const char *buf;    /* the buffer this index describes; NULL = unusable */
    int         count;
    uint32_t    mask;   /* this file's table size - 1 */
    jidx_ent_t  slot[JIDX_CAP];
} g_jidx;

static uint32_t jidx_hash(const char *s, uint16_t n) {
    uint32_t h = 2166136261u;   /* FNV-1a */
    uint16_t i;
    for (i = 0; i < n; i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
    return h;
}

/* First writer wins, matching strstr's first-occurrence semantics. */
static void jidx_insert(const char *name, uint16_t nlen, const char *val) {
    uint32_t i = jidx_hash(name, nlen) & g_jidx.mask;
    for (;;) {
        jidx_ent_t *e = &g_jidx.slot[i];
        if (!e->name) {
            e->name = name; e->nlen = nlen; e->val = val;
            g_jidx.count++;
            return;
        }
        if (e->nlen == nlen && !memcmp(e->name, name, nlen)) return;  /* keep the first */
        i = (i + 1) & g_jidx.mask;
    }
}

/* Invalidate BEFORE the buffer is freed. A freed pointer can be handed back by
 * the next malloc, and a stale g_jidx.buf would then alias a DIFFERENT buffer
 * and answer every lookup with garbage — silently, into a loaded project.
 * Every free of the state buffer goes through seq8_load_buf_free() for this
 * reason; do not add a bare free(). */
static void jidx_release(void) {
    g_jidx.buf = NULL;
    g_jidx.count = 0;
}

static void seq8_load_buf_free(char *buf) {
    jidx_release();
    free(buf);
}

static void jidx_build(const char *buf) {
    const char *p = buf;
    jidx_release();
    {   /* Sized from the file, so a plain project does not clear 3 MB here. */
        size_t keys = 0;
        uint32_t cap = JIDX_MIN_CAP;
        for (const char *q = buf; *q; q++) if (q[0] == '"' && q[1] == ':') keys++;
        while (cap < JIDX_CAP && cap < keys * 2) cap <<= 1;
        g_jidx.mask = cap - 1;
        memset(g_jidx.slot, 0, cap * sizeof g_jidx.slot[0]);
    }
    while (*p) {
        if (*p != '"') { p++; continue; }
        {
            const char *ns = p + 1;
            const char *ne = ns;
            int n = 0;
            while (*ne && *ne != '"' && n <= JIDX_MAX_NAME) { ne++; n++; }
            if (*ne == '"' && ne[1] == ':' && n > 0 && n <= JIDX_MAX_NAME) {
                if (g_jidx.count >= JIDX_MAX_KEYS) { jidx_release(); return; }
                jidx_insert(ns, (uint16_t)n, ne + 2);
            }
        }
        p++;   /* restart at the NEXT quote position — see the note above */
    }
    g_jidx.buf = buf;
}

/* 1 = the index is usable and *out_val is the value pointer (NULL if the key
 * is genuinely absent). 0 = not usable; the caller must strstr. */
static int jidx_lookup(const char *buf, const char *key, const char **out_val) {
    uint16_t nlen;
    uint32_t i;
    size_t kl;
    if (g_jidx.buf != buf) return 0;
    kl = strlen(key);
    if (kl == 0 || kl > JIDX_MAX_NAME) return 0;
    nlen = (uint16_t)kl;
    i = jidx_hash(key, nlen) & g_jidx.mask;
    for (;;) {
        const jidx_ent_t *e = &g_jidx.slot[i];
        if (!e->name) { *out_val = NULL; return 1; }
        if (e->nlen == nlen && !memcmp(e->name, key, nlen)) { *out_val = e->val; return 1; }
        i = (i + 1) & g_jidx.mask;
    }
}

#ifdef SEQ8_TESTING
/* Counts every lookup that had to fall back to a full-buffer strstr. On a
 * well-formed project file this must be ZERO: a non-zero count means the
 * index went unusable and the O(keys x filesize) behaviour is silently back.
 * Pinned by test_jidx_equivalence.c — the correctness tests cannot see this,
 * because falling back is CORRECT, just catastrophically slow. */
static long jidx_fallbacks = 0;
/* The index must answer exactly what the strstr it replaced would have.
 * `got` is the value pointer the getter is about to use (or NULL); `needle`
 * is the literal string the old code searched for. */
static long jidx_xchecks = 0;
static void jidx_xcheck(const char *buf, const char *needle, const char *got) {
    const char *s = strstr(buf, needle);
    const char *want = s ? s + strlen(needle) : NULL;
    if (want != got) {
        fprintf(stderr, "JIDX MISMATCH needle=%s index=%p strstr=%p\n",
                needle, (const void *)got, (const void *)want);
        abort();
    }
    jidx_xchecks++;
}
#define JIDX_XCHECK(buf, needle, got) jidx_xcheck((buf), (needle), (got))
/* Builds the needle itself, so the shipped build never formats one. */
#define JIDX_XCHECK_KEY(buf, key, fmt, got) do { \
    char _n[80]; snprintf(_n, sizeof(_n), (fmt), (key)); \
    jidx_xcheck((buf), _n, (got)); \
} while (0)
#define JIDX_FELL_BACK() (jidx_fallbacks++)
#else
#define JIDX_XCHECK(buf, needle, got) ((void)0)
#define JIDX_XCHECK_KEY(buf, key, fmt, got) ((void)0)
#define JIDX_FELL_BACK() ((void)0)
#endif


static int json_get_int(const char *buf, const char *key, int def) {
    const char *p;
    /* ⚠ The needle is built ONLY where it is used. Building it eagerly cost
     * ~12,400 snprintf calls per load — half of all snprintf traffic — for a
     * string the index path never reads. */
    if (jidx_lookup(buf, key, &p)) {
        JIDX_XCHECK_KEY(buf, key, "\"%s\":", p);
    } else {
        char search[64];
        JIDX_FELL_BACK();
        snprintf(search, sizeof(search), "\"%s\":", key);
        p = strstr(buf, search);
        if (p) p += strlen(search);
    }
    if (!p) return def;
    while (*p == ' ') p++;
    return my_atoi(p);
}

static uint32_t json_get_uint(const char *buf, const char *key, uint32_t def) {
    const char *p;
    if (jidx_lookup(buf, key, &p)) {
        JIDX_XCHECK_KEY(buf, key, "\"%s\":", p);
    } else {
        char search[64];
        JIDX_FELL_BACK();
        snprintf(search, sizeof(search), "\"%s\":", key);
        p = strstr(buf, search);
        if (p) p += strlen(search);
    }
    if (!p) return def;
    while (*p == ' ') p++;
    uint32_t v = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10u + (uint32_t)(*p++ - '0'); }
    return v;
}

/* The string getters search for `"key":"` — a needle one char longer than the
 * index's. The index answers for `"key":`, so:
 *   absent from the index  -> `"key":` does not occur at all, so neither does
 *                             `"key":"`; the caller returns untouched.
 *   present, value is `"`  -> use it (the common case).
 *   present, value is NOT  -> fall back to strstr. A LATER `"key":"` could
 *                             still exist (the index keeps the FIRST `"key":`,
 *                             which is not necessarily the first quoted one),
 *                             and silently returning "absent" there would
 *                             diverge from the code this replaces.
 * Returns 1 with *out set past the opening quote, or 0 for "nothing to do". */
static int json_str_value(const char *buf, const char *key, const char **out) {
    char search[64];
    const char *p;
    if (jidx_lookup(buf, key, &p)) {
        if (!p) return 0;                    /* genuinely absent */
        if (*p == '"') {
            *out = p + 1;
            JIDX_XCHECK_KEY(buf, key, "\"%s\":\"", *out);
            return 1;
        }
        /* fall through to strstr */
    }
    JIDX_FELL_BACK();
    snprintf(search, sizeof(search), "\"%s\":\"", key);
    p = strstr(buf, search);
    if (p) { *out = p + strlen(search); return 1; }
    /* A file written with a space after the colon (a template's state.json,
     * Python's json.dump) — json_get_int already skips it; strings must too,
     * or a template's groove table and name are silently dropped. */
    snprintf(search, sizeof(search), "\"%s\":", key);
    p = strstr(buf, search);
    if (!p) return 0;
    p += strlen(search);
    while (*p == ' ') p++;
    if (*p != '"') return 0;
    *out = p + 1;
    return 1;
}

static void json_get_steps(const char *buf, const char *key,
                            uint8_t *steps, int n) {
    const char *p;
    if (!json_str_value(buf, key, &p)) return;
    int i;
    for (i = 0; i < n && *p && *p != '"'; i++, p++)
        steps[i] = (*p == '1') ? 1 : 0;
}

/* Parse "key":"S:V;S2:V2;..." (V may be signed) into int[count].
 * Entries not present in the sparse string are left unchanged. */
static void json_get_sparse_int(const char *buf, const char *key,
                                int *out, int count) {
    const char *p;
    if (!json_str_value(buf, key, &p)) return;
    while (*p && *p != '"') {
        int sidx = 0;
        while (*p >= '0' && *p <= '9') sidx = sidx * 10 + (*p++ - '0');
        if (*p != ':') break;
        p++;
        int sign = 1;
        if (*p == '-') { sign = -1; p++; }
        int val = 0;
        while (*p >= '0' && *p <= '9') val = val * 10 + (*p++ - '0');
        if (sidx >= 0 && sidx < count) out[sidx] = val * sign;
        if (*p == ';') p++;
    }
}

/* Value pointer for a STRING-valued key (past the opening quote), or NULL.
 * The index-backed equivalent of the bare `strstr(buf, "\"key\":\"")` that
 * seq8_load_state used to open-code at six sites — several of them existence
 * probes nested track x clip x lane deep, i.e. thousands of whole-file scans
 * to answer "is this key present". */
static const char *json_str_at(const char *buf, const char *key) {
    const char *p;
    return json_str_value(buf, key, &p) ? p : NULL;
}

/* --- Cheap key builder for the load path's hot loops --------------------
 * These keys are literals concatenated with small non-negative ints, and the
 * loops that build them are 8 tracks x 16 clips x 32 lanes deep. snprintf
 * dominated what was left of the load once the strstr rescanning was gone:
 * 15,484 calls per load of the real project-25 file, ~50% of
 * seq8_load_state. This is the same defect class as the index it sits next
 * to — not misplaced work, just the same cheap thing tens of thousands of
 * times.
 *
 * ⚠ A mis-built key does not crash: it reads as ABSENT, and the setting it
 * names silently keeps its default in the user's project. tests/test_key_builder.c
 * therefore pins kb() against snprintf EXHAUSTIVELY, over every shape and
 * every index the loader can pass. */
static char *kb_put(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *kb_num(char *p, int v) {          /* 0..999, exactly as %d prints */
    if (v >= 100) { *p++ = (char)('0' + v / 100); v %= 100;
                    *p++ = (char)('0' + v / 10);  *p++ = (char)('0' + v % 10); }
    else if (v >= 10) { *p++ = (char)('0' + v / 10); *p++ = (char)('0' + v % 10); }
    else *p++ = (char)('0' + v);
    return p;
}
/* "<l1><i1><l2><i2><l3>[<i3>][<l4>]" — i3 < 0 omits it, l4 NULL omits it. */
static void kb(char *out, const char *l1, int i1, const char *l2, int i2,
               const char *l3, int i3, const char *l4) {
    char *p = out;
    p = kb_put(p, l1); p = kb_num(p, i1);
    p = kb_put(p, l2); p = kb_num(p, i2);
    p = kb_put(p, l3); if (i3 >= 0) p = kb_num(p, i3);
    if (l4) p = kb_put(p, l4);
    *p = '\0';
}

static void ensure_parent_dir(const char *path) {
    char tmp[256];
    char *p;
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
}

/* v=34 per-step trig-condition serialization (iter/random/ratchet, and a
 * Slicer's per-step sound). Hex blob, 2 chars per step, from step 0 to the
 * last non-zero one. Sparse at the array level — emitted only when any
 * element is non-zero.
 * ⚠ The arrays are indexed by the clip's absolute step, and the loop window
 * is [loop_start, loop_start + length): writing `length` entries from 0 (as
 * this once did) dropped every setting past it on a clip whose loop does not
 * start at its first step, and any left outside a window since shrunk.
 * Older builds read the first `length` entries of a longer string. */
static void write_step_hex_arr(FILE *fp, const char *key,
                               const uint8_t *arr, uint16_t len) {
    int i;
    while (len > 0 && !arr[len - 1]) len--;
    if (!len) return;
    fprintf(fp, ",\"%s\":\"", key);
    for (i = 0; i < (int)len; i++) fprintf(fp, "%02x", (unsigned)arr[i]);
    fputc('"', fp);
}

static void parse_step_hex_arr(const char *buf, const char *key,
                               uint8_t *arr, uint16_t len, int max_val) {
    const char *p;
    if (!json_str_value(buf, key, &p)) return;
    int i;
    for (i = 0; i < (int)len && *p && *p != '"'; i++) {
        int hi = -1, lo = -1;
        if (*p >= '0' && *p <= '9') hi = *p - '0';
        else if (*p >= 'a' && *p <= 'f') hi = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') hi = *p - 'A' + 10;
        if (hi < 0) break;
        p++;
        if (*p >= '0' && *p <= '9') lo = *p - '0';
        else if (*p >= 'a' && *p <= 'f') lo = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') lo = *p - 'A' + 10;
        if (lo < 0) break;
        p++;
        int v = (hi << 4) | lo;
        if (v > max_val) v = max_val;
        arr[i] = (uint8_t)v;
    }
}

/* Validate iter encoding post-load: 0 OR ((1..8)<<4 | (1..cycle_len)). */
static void sanitize_step_iter_arr(uint8_t *arr, uint16_t len) {
    int i;
    for (i = 0; i < (int)len; i++) {
        uint8_t v = arr[i];
        if (!v) continue;
        int cl = (v >> 4) & 0xF, ci = v & 0xF;
        if (cl < 1 || cl > 8 || ci < 1 || ci > cl) arr[i] = 0;
    }
}

/* Forward declarations for playback-direction helpers defined further down. */
static void advance_clip_step(uint16_t cur, uint16_t ls, uint16_t length,
                              uint8_t mode, uint8_t audio_reverse, int8_t pp_dir,
                              uint16_t *out_ns, int8_t *out_pp_dir,
                              uint8_t *out_wrapped);
static uint16_t initial_clip_step(uint16_t ls, uint16_t length, uint8_t dir);
static int8_t initial_pp_dir(uint8_t dir);
static inline int clip_in_reverse_motion(const clip_t *cl);
static inline uint32_t note_audio_reverse_cmp_tick(const note_t *n, const clip_t *cl, int quantize);
static inline uint32_t playback_audible_cct(const clip_t *cl, uint16_t current_step, uint16_t tick_in_step);
static inline uint16_t playback_cycle_steps(uint8_t pdir, uint8_t audio_reverse, uint16_t length);
static int compute_bake_emit_positions(uint8_t pdir, uint8_t audio_reverse,
                                       uint16_t length, uint16_t tps,
                                       uint32_t rel_tick, uint32_t gate,
                                       uint32_t positions_out[2]);

/* The clip's BASE lane geometry — the (length, loop start, step size)
 * shared by the most lanes; ties go to the lowest lane. Lanes that match it
 * write no geometry keys at all. */
static void drum_clip_base_geom(const drum_clip_t *dc, int *len, int *ls, int *tps) {
    int best = -1, best_n = 0, l, m;
    for (l = 0; l < DRUM_LANES; l++) {
        const clip_t *a = &dl_saved(dc, l)->clip;
        int n = 0;
        for (m = 0; m < DRUM_LANES; m++) {
            const clip_t *b = &dl_saved(dc, m)->clip;
            if (b->length == a->length && b->loop_start == a->loop_start
                && b->ticks_per_step == a->ticks_per_step) n++;
        }
        if (n > best_n) { best_n = n; best = l; }
    }
    const clip_t *w = &dl_saved(dc, best < 0 ? 0 : best)->clip;
    *len = w->length; *ls = w->loop_start; *tps = w->ticks_per_step;
}

/* Does a lane with no notes carry anything besides geometry that a
 * reload would lose? Compared against what a SKIPPED lane reloads as — the
 * init values (drum_lanes_init / drum_pfx_params_init) — NOT against the
 * loader's absent-key defaults, which differ for delay_level (init 127,
 * absent 0): measuring against 0 would write every untouched empty lane. */
static int steps_any_nonzero(const uint8_t *arr, uint16_t len) {
    for (int i = 0; i < (int)len; i++) if (arr[i]) return 1;
    return 0;
}

static int drum_lane_extras_nondefault(const drum_lane_t *dl) {
    const clip_t *dlc = &dl->clip;
    clip_view_t cv;
    clip_view(dlc, &cv);                 /* one read: the SPI thread may grow or let go of the lane */
    drum_pfx_params_t d;
    drum_pfx_params_init(&d);
    const drum_pfx_params_t *p = &dl->pfx_params;
    return cv.cap > SEQ_STEPS            /* a grown lane: always written (its size) */
        || dlc->playback_dir != 0 || dlc->playback_audio_reverse != 0
        || p->gate_time != d.gate_time || p->velocity_offset != d.velocity_offset
        || p->quantize != d.quantize || p->delay_time_idx != d.delay_time_idx
        || p->delay_level != d.delay_level || p->repeat_times != d.repeat_times
        || p->fb_velocity != d.fb_velocity || p->fb_gate_time != d.fb_gate_time
        || p->fb_clock != d.fb_clock || p->delay_retrig != d.delay_retrig
        || p->note_length_mode != d.note_length_mode
        /* Trig conditions: written below only for a lane that is written at
         * all, and the loader reads them only under that lane's `_g`. A lane
         * whose notes were cleared but whose conditions remain must count. */
        || steps_any_nonzero(cv.iter, cv.cap)
        || steps_any_nonzero(cv.rnd, cv.cap)
        || steps_any_nonzero(cv.ratch, cv.cap);   /* every step it holds, as melodic */
}

/* Read up to `n` colon-separated non-negative ints ("64:0:24", or an
 * empty lane's "len:ls:tps:mn:pd:par") into v[], leaving any field that does
 * not parse — or is not there — at the value it came in with. Validation is
 * the caller's, so a damaged string cannot set anything illegal. */
static void drum_parse_ints(const char *p, int *v, int n) {
    int i;
    for (i = 0; i < n && *p && *p != '"'; i++) {
        int x = 0, any = 0;
        while (*p >= '0' && *p <= '9') { x = x * 10 + (*p++ - '0'); any = 1; }
        if (any) v[i] = x;
        if (*p == ':') p++; else break;
    }
}

/* What a fresh lane's delay_level is (drum_pfx_params_init) — the default an
 * EMPTY lane's `_dpdl` is written and read against. */
static int drum_lane_init_delay_level(void) {
    drum_pfx_params_t d;
    drum_pfx_params_init(&d);
    return d.delay_level;
}

/* The same clamps the per-key loader always applied: length 1..the lane's
 * storage (256, or a grown lane's cap), the loop start inside the storage,
 * and a step size from TPS_VALUES only. */
static void drum_lane_set_geom(clip_t *dlc, int len, int ls, int tps) {
    int vi, valid = 0;
    const int cap = dlc->cap ? (int)dlc->cap : SEQ_STEPS;
    dlc->length = (uint16_t)clamp_i(len, 1, cap);
    dlc->loop_start = (uint16_t)clamp_i(ls, 0, cap - (int)dlc->length);
    for (vi = 0; vi < 6; vi++)
        if (tps == (int)TPS_VALUES[vi]) { valid = 1; break; }
    dlc->ticks_per_step = valid ? (uint16_t)tps : TICKS_PER_STEP;
}

/* off_thread: the save worker is calling, against live memory. Everything read
 * that decides how far a loop runs or which element it indexes is read once and
 * bounded, so a racing edit can waste the pass but cannot run off an array.
 * It must not take pa_lock: the SPI thread SPINS on that lock. */
/* A file 2.0.1 (state v37) would read wrong or drop — a song, a grown clip or
 * lane, a written-in note's extra fields, a copy's own sounds, a pressure
 * window, a long automation lane or a lane's give-back — is saved as v38,
 * which 2.0.1 refuses whole instead of cutting it and writing the cut back.
 * state_needs_v38 decides before the first byte (the version leads the file);
 * every writer of such a key also marks it (SER_V38), and a save whose marks
 * the scan did not foresee counts in ser_v38_missed — the tests hold it at 0,
 * so the scan cannot drift from the writers. Per thread: the save worker and
 * the SPI thread may each be serializing. */
static __thread uint8_t ser_v38;
static unsigned ser_v38_missed;
#define SER_V38() (ser_v38 = 1)
static int pa_needs_v38(const seq8_instance_t *inst);   /* seq8_param_auto.c */

/* a melodic note saved with fields past "tick:pitch:vel:gate" (the writer below) */
static int note_saves_extra(const note_t *n, const clip_t *cl) {
    return (n->pad[1] & (FL_PAD_KEY | FL_PAD_OWN))
        || (n->pad[0] && n->pad[0] <= cl->xs_n)
        || ((n->pad[1] == FL_PAD_OWN || n->pad[1] == FL_PAD_OFF) && n->pad[0]);
}

/* off_thread: bounded as the writers are (each clip's storage read once) */
static int state_needs_v38(seq8_instance_t *inst) {
    int t, c;
    if (song_has_data(inst)) return 1;
    for (t = 0; t < NUM_TRACKS; t++) {
        FOR_CLIPS_IN(c, song_save_mask(&inst->song)) {
            const clip_t *cl = aud_saved_clip(inst, t, c, 0xFF, &inst->tracks[t].clips[c]);
            clip_view_t cv;
            clip_view(cl, &cv);
            if (cv.cap > SEQ_STEPS || cl->xs_n) return 1;
            uint16_t nc = clip_saved_note_count(cl);
            if (nc > cv.ncap) nc = cv.ncap;
            for (uint16_t ni = 0; ni < nc; ni++)
                if (cv.notes[ni].active && note_saves_extra(&cv.notes[ni], cl)) return 1;
            const at_auto_t *a = at_r(&inst->tracks[t], c);
            if (__atomic_load_n(&a->loop_len, __ATOMIC_RELAXED) && at_auto_has_data(a)) return 1;
        }
        if (inst->tracks[t].pad_mode != PAD_MODE_DRUM) continue;
        FOR_CLIPS_IN(c, song_save_mask(&inst->song)) {
            const drum_clip_t *sdc = __atomic_load_n(&inst->tracks[t].drum_clips[c], __ATOMIC_ACQUIRE);
            if (!sdc) continue;
            for (int l = 0; l < DRUM_LANES; l++) {
                const clip_t *dlc = aud_saved_clip(inst, t, c, l, &dl_saved(sdc, l)->clip);
                clip_view_t lv;
                clip_view(dlc, &lv);
                if (lv.cap > SEQ_STEPS) return 1;
                uint16_t nc = clip_saved_note_count(dlc);
                if (nc > lv.ncap) nc = lv.ncap;
                for (uint16_t ni = 0; ni < nc; ni++)
                    if (lv.notes[ni].active && (lv.notes[ni].pad[1] & (FL_PAD_KEY | FL_PAD_OWN))) return 1;
            }
        }
    }
    return pa_needs_v38(inst);
}

static void seq8_serialize_body(seq8_instance_t *inst, FILE *fp, int off_thread) {
    int t, c;
    const int v38 = state_needs_v38(inst);
    ser_v38 = 0;
    fprintf(fp, "{\"v\":%d,\"playing\":%d", v38 ? SEQ8_STATE_V_SONG : SEQ8_STATE_V, inst->playing);
    for (t = 0; t < NUM_TRACKS; t++)
        fprintf(fp, ",\"t%d_ac\":%d", t, inst->tracks[t].active_clip);
    for (t = 0; t < NUM_TRACKS; t++)
        fprintf(fp, ",\"t%d_wr\":%d", t,
                (inst->tracks[t].will_relaunch || inst->tracks[t].clip_playing) ? 1 : 0);
    /* No `t%d_sl`: the slot is the track index, so storing it would be storing
     * an array index alongside the array. */
    for (t = 0; t < NUM_TRACKS; t++)
        fprintf(fp, ",\"t%d_ch\":%d,\"t%d_rt\":%d",
                t, (int)inst->tracks[t].channel,
                t, (int)inst->tracks[t].pfx.route);
    /* `MIDI to Track N`, sparse: 0 (plays its own instrument) is the default and
     * by far the common case, so absence means 0 rather than costing 8 keys. */
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].pfx.midi_to)
            fprintf(fp, ",\"t%d_mt\":%d", t, (int)inst->tracks[t].pfx.midi_to);
    /* A POST MIDI FX module (fx_post), sparse: absent = off. */
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].fx_post)
            fprintf(fp, ",\"t%d_fo\":1", t);
    /* ...and a PRE MIDI FX module (fx_pre), sparse: absent = Post. */
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].fx_pre)
            fprintf(fp, ",\"t%d_fp\":1", t);
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].pfx.looper_on != 1)
            fprintf(fp, ",\"t%d_lp\":%d", t, (int)inst->tracks[t].pfx.looper_on);
    /* Audio mute mode, sparse: absent = MIDI. */
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->mute_audio[t])
            fprintf(fp, ",\"t%d_ma\":1", t);
    /* A track's own groove amounts, each only when it has one. */
    for (t = 0; t < NUM_TRACKS; t++) {
        const play_fx_t *gfx = &inst->tracks[t].pfx;
        if (gfx->g_amt      >= 0) fprintf(fp, ",\"t%d_goa\":%d", t, (int)gfx->g_amt);
        if (gfx->g_timing   >= 0) fprintf(fp, ",\"t%d_got\":%d", t, (int)gfx->g_timing);
        if (gfx->g_velocity >= 0) fprintf(fp, ",\"t%d_gov\":%d", t, (int)gfx->g_velocity);
        if (gfx->g_random   >= 0) fprintf(fp, ",\"t%d_gor\":%d", t, (int)gfx->g_random);
    }
    /* TRACK ARP — per-track, sparse (only non-default values) */
    for (t = 0; t < NUM_TRACKS; t++) {
        const seq8_track_t *tr2 = &inst->tracks[t];
        if (tr2->tarp_on)                              fprintf(fp, ",\"t%d_taon\":1",     t);
        if (tr2->tarp.style != 0)                      fprintf(fp, ",\"t%d_tast\":%d",    t, (int)tr2->tarp.style);
        if (tr2->tarp.rate_idx != ARP_RATE_DEFAULT)    fprintf(fp, ",\"t%d_tart\":%d",    t, (int)tr2->tarp.rate_idx);
        if (tr2->tarp.octaves != 0)                    fprintf(fp, ",\"t%d_taoc\":%d",    t, (int)tr2->tarp.octaves);
        if (tr2->tarp.gate_pct != 100)                 fprintf(fp, ",\"t%d_tagt\":%d",    t, (int)tr2->tarp.gate_pct);
        if (tr2->tarp.steps_mode != 1)                 fprintf(fp, ",\"t%d_tasm\":%d",    t, (int)tr2->tarp.steps_mode);
        if (!tr2->tarp_sync)                           fprintf(fp, ",\"t%d_tasy\":0",     t);
        if (tr2->tarp.retrigger)                       fprintf(fp, ",\"t%d_targ\":1",     t);
        if (tr2->tarp_latch)                           fprintf(fp, ",\"t%d_talt\":1",     t);   /* LIVE ARP latch */
        {
            int _i;
            for (_i = 0; _i < 8; _i++)
                if (tr2->tarp.step_vel[_i] != 255)
                    fprintf(fp, ",\"t%d_tasv%d\":%d", t, _i, (int)tr2->tarp.step_vel[_i]);
            for (_i = 0; _i < 8; _i++)
                if (tr2->tarp.step_int[_i] != 0)
                    fprintf(fp, ",\"t%d_tasi%d\":%d", t, _i, (int)tr2->tarp.step_int[_i]);
        }
        if (tr2->tarp.step_loop_len != 8 && tr2->tarp.step_loop_len != 0)
            fprintf(fp, ",\"t%d_tasll\":%d", t, (int)tr2->tarp.step_loop_len);
    }
    /* Vel Override — per-track, sparse */
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].track_vel_override != 0)
            fprintf(fp, ",\"t%d_tvo\":%d", t, (int)inst->tracks[t].track_vel_override);
    /* Track transpose — per-track, sparse (missing = 0 = no offset) */
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].transpose != 0)
            fprintf(fp, ",\"t%d_tr\":%d", t, (int)inst->tracks[t].transpose);
    for (t = 0; t < NUM_TRACKS; t++) {
        FOR_CLIPS_IN(c, song_save_mask(&inst->song)) {
            /* A phrase preview holding this clip saves the ORIGINAL. */
            const clip_t *cl = aud_saved_clip(inst, t, c, 0xFF, &inst->tracks[t].clips[c]);
            /* A grown clip (a long song region): its size first, so a load
             * makes room before it reads the rest. Its storage read ONCE (the
             * save worker reads a clip the SPI thread may grow or let go). */
            clip_view_t cv;
            clip_view(cl, &cv);
            const uint16_t cl_cap = cv.cap;
            if (cl_cap > SEQ_STEPS) { fprintf(fp, ",\"t%dc%d_cap\":%d", t, c, (int)cl_cap); SER_V38(); }
            fprintf(fp, ",\"t%dc%d_len\":%d", t, c, (int)cl->length);
            if (cl->loop_start != 0)
                fprintf(fp, ",\"t%dc%d_ls\":%d", t, c, (int)cl->loop_start);
            /* Playback direction (v=35); sparse: 0=Forward = default, omitted. */
            if (cl->playback_dir != 0)
                fprintf(fp, ",\"t%dc%d_pd\":%d", t, c, (int)cl->playback_dir);
            /* Program / Bank (2026-09-03): sparse, -1 = unset = omitted. */
            if (cl->program  >= 0) fprintf(fp, ",\"t%dc%d_pg\":%d", t, c, (int)cl->program);
            if (cl->bank_msb >= 0) fprintf(fp, ",\"t%dc%d_bm\":%d", t, c, (int)cl->bank_msb);
            if (cl->bank_lsb >= 0) fprintf(fp, ",\"t%dc%d_bl\":%d", t, c, (int)cl->bank_lsb);
            /* Playback style: 0=Step (default, omitted), 1=Audio. */
            if (cl->playback_audio_reverse != 0)
                fprintf(fp, ",\"t%dc%d_par\":%d", t, c, (int)cl->playback_audio_reverse);
            if (cl->stretch_exp != 0)
                fprintf(fp, ",\"t%dc%d_se\":%d", t, c, (int)cl->stretch_exp);
            if (cl->clock_shift_pos != 0)
                fprintf(fp, ",\"t%dc%d_cs\":%d", t, c, (int)cl->clock_shift_pos);
            if (cl->ticks_per_step != TICKS_PER_STEP)
                fprintf(fp, ",\"t%dc%d_tps\":%d", t, c, (int)cl->ticks_per_step);
            /* Conductor per-clip control banks — only this track's clips, sparse:
             * responder mask (default all-1), octave (default 0), when (default 0). */
            if (t == inst->conductor_track) {
                int ci, any;
                any = 0;
                for (ci = 0; ci < NUM_TRACKS; ci++) if (cl->cond_resp[ci] != 1) { any = 1; break; }
                if (any) {
                    fprintf(fp, ",\"t%dc%d_crsp\":\"", t, c);
                    for (ci = 0; ci < NUM_TRACKS; ci++) fputc(cl->cond_resp[ci] ? '1' : '0', fp);
                    fputc('"', fp);
                }
                any = 0;
                for (ci = 0; ci < NUM_TRACKS; ci++) if (cl->cond_oct[ci] != 0) { any = 1; break; }
                if (any) {
                    fprintf(fp, ",\"t%dc%d_coct\":\"", t, c);
                    for (ci = 0; ci < NUM_TRACKS; ci++)
                        fprintf(fp, "%s%d", ci ? " " : "", (int)cl->cond_oct[ci]);
                    fputc('"', fp);
                }
                any = 0;
                for (ci = 0; ci < NUM_TRACKS; ci++) if (cl->cond_when[ci] != 0) { any = 1; break; }
                if (any) {
                    fprintf(fp, ",\"t%dc%d_cwhn\":\"", t, c);
                    for (ci = 0; ci < NUM_TRACKS; ci++) fputc(cl->cond_when[ci] ? '1' : '0', fp);
                    fputc('"', fp);
                }
                /* CdLk lock: single 0/1, sparse (omit when Off). */
                if (cl->cond_lock)
                    fprintf(fp, ",\"t%dc%d_clk\":1", t, c);
            }
            /* Per-clip play-effect params (sparse — only non-default) */
            {
                const clip_pfx_params_t *p2 = &cl->pfx_params;
                if (p2->octave_shift    != 0)   fprintf(fp, ",\"t%dc%d_nfo\":%d",  t, c, p2->octave_shift);
                if (p2->note_offset     != 0)   fprintf(fp, ",\"t%dc%d_nfof\":%d", t, c, p2->note_offset);
                if (p2->gate_time       != 100) fprintf(fp, ",\"t%dc%d_nfg\":%d",  t, c, p2->gate_time);
                if (p2->velocity_offset != 0)   fprintf(fp, ",\"t%dc%d_nfv\":%d",  t, c, p2->velocity_offset);
                if (p2->quantize        != 0)   fprintf(fp, ",\"t%dc%d_qnt\":%d",  t, c, p2->quantize);
                if (p2->octaver         != 0)   fprintf(fp, ",\"t%dc%d_ho\":%d",   t, c, p2->octaver);
                if (p2->harmonize_1     != 0)   fprintf(fp, ",\"t%dc%d_h1\":%d",   t, c, p2->harmonize_1);
                if (p2->harmonize_2     != 0)   fprintf(fp, ",\"t%dc%d_h2\":%d",   t, c, p2->harmonize_2);
                if (p2->harmonize_3     != 0)   fprintf(fp, ",\"t%dc%d_h3\":%d",   t, c, p2->harmonize_3);
                if (p2->delay_time_idx  != DEFAULT_DELAY_TIME_IDX) fprintf(fp, ",\"t%dc%d_dt\":%d", t, c, p2->delay_time_idx);
                if (p2->delay_level     != 0)   fprintf(fp, ",\"t%dc%d_dl\":%d",   t, c, p2->delay_level);
                if (p2->repeat_times    != 0)   fprintf(fp, ",\"t%dc%d_dr\":%d",   t, c, p2->repeat_times);
                if (p2->fb_velocity     != 0)   fprintf(fp, ",\"t%dc%d_dvf\":%d",  t, c, p2->fb_velocity);
                if (p2->fb_note         != 0)   fprintf(fp, ",\"t%dc%d_dpf\":%d",  t, c, p2->fb_note);
                if (p2->fb_note_random  != 0)   fprintf(fp, ",\"t%dc%d_dpr\":%d",  t, c, p2->fb_note_random);
                if (p2->fb_note_random_mode != 2) fprintf(fp, ",\"t%dc%d_dpnm\":%d", t, c, p2->fb_note_random_mode);
                if (p2->fb_gate_time    != 0)    fprintf(fp, ",\"t%dc%d_dgf\":%d",  t, c, p2->fb_gate_time);
                if (p2->fb_clock        != 0)   fprintf(fp, ",\"t%dc%d_dcf\":%d",  t, c, p2->fb_clock);
                if (p2->delay_retrig    != 1)   fprintf(fp, ",\"t%dc%d_drt\":%d",  t, c, p2->delay_retrig);
                if (p2->note_random     != 0)   fprintf(fp, ",\"t%dc%d_nfrnd\":%d", t, c, p2->note_random);
                if (p2->note_random_mode != 2)  fprintf(fp, ",\"t%dc%d_nfrnm\":%d", t, c, p2->note_random_mode);
                /* SEQ ARP — sparse, only emit if non-default */
                if (p2->seq_arp_style     != 0)             fprintf(fp, ",\"t%dc%d_arst\":%d", t, c, p2->seq_arp_style);
                if (p2->seq_arp_rate      != ARP_RATE_DEFAULT) fprintf(fp, ",\"t%dc%d_arrt\":%d", t, c, p2->seq_arp_rate);
                if (p2->seq_arp_octaves   != 0)             fprintf(fp, ",\"t%dc%d_aroc\":%d", t, c, p2->seq_arp_octaves);
                if (p2->seq_arp_gate      != 100)           fprintf(fp, ",\"t%dc%d_argt\":%d", t, c, p2->seq_arp_gate);
                if (p2->seq_arp_steps_mode != 1)            fprintf(fp, ",\"t%dc%d_arsm\":%d", t, c, p2->seq_arp_steps_mode);
                if (p2->seq_arp_retrigger != 1)             fprintf(fp, ",\"t%dc%d_artg\":%d", t, c, p2->seq_arp_retrigger);
                if (p2->seq_arp_sync     != 1)              fprintf(fp, ",\"t%dc%d_arsy\":%d", t, c, p2->seq_arp_sync);
                {
                    int _i;
                    for (_i = 0; _i < 8; _i++) {
                        if (p2->seq_arp_step_vel[_i] != 255)
                            fprintf(fp, ",\"t%dc%d_arsv%d\":%d", t, c, _i, (int)p2->seq_arp_step_vel[_i]);
                    }
                    for (_i = 0; _i < 8; _i++) {
                        if (p2->seq_arp_step_int[_i] != 0)
                            fprintf(fp, ",\"t%dc%d_arsi%d\":%d", t, c, _i, (int)p2->seq_arp_step_int[_i]);
                    }
                }
                if (p2->seq_arp_step_loop_len != 8 && p2->seq_arp_step_loop_len != 0)
                    fprintf(fp, ",\"t%dc%d_arsll\":%d", t, c, (int)p2->seq_arp_step_loop_len);
                if (p2->note_length_mode != 0)
                    fprintf(fp, ",\"t%dc%d_nlen\":%d", t, c, (int)p2->note_length_mode);
                /* REMIX: sparse, all three default 0 */
                if (p2->rmx_on)   fprintf(fp, ",\"t%dc%d_rxo\":%d", t, c, (int)p2->rmx_on);
                if (p2->rmx_type) fprintf(fp, ",\"t%dc%d_rxt\":%d", t, c, (int)p2->rmx_type);
                if (p2->rmx_var)  fprintf(fp, ",\"t%dc%d_rxv\":%d", t, c, (int)p2->rmx_var);
                if (!p2->rmx_rvel) fprintf(fp, ",\"t%dc%d_rxr\":0", t, c);
                /* the dials: sparse against a fresh clip's (100 0 0 0 0 0) */
                if (p2->rmx_shuf != 100) fprintf(fp, ",\"t%dc%d_rxsh\":%d", t, c, (int)p2->rmx_shuf);
                if (p2->rmx_rev)  fprintf(fp, ",\"t%dc%d_rxre\":%d", t, c, (int)p2->rmx_rev);
                if (p2->rmx_roll) fprintf(fp, ",\"t%dc%d_rxro\":%d", t, c, (int)p2->rmx_roll);
                if (p2->rmx_brk)  fprintf(fp, ",\"t%dc%d_rxbr\":%d", t, c, (int)p2->rmx_brk);
                if (p2->rmx_pit)  fprintf(fp, ",\"t%dc%d_rxpi\":%d", t, c, (int)p2->rmx_pit);
                if (p2->rmx_rate) fprintf(fp, ",\"t%dc%d_rxra\":%d", t, c, (int)p2->rmx_rate);
                if (p2->rmx_bdep != 100) fprintf(fp, ",\"t%dc%d_rxbd\":%d", t, c, (int)p2->rmx_bdep);
            }
            /* note list: "tick:pitch:vel:gate;" for each active note */
            uint16_t saved_nc = clip_saved_note_count(cl);
            if (saved_nc > cv.ncap) saved_nc = cv.ncap;   /* bounded by the storage read above */
            if (saved_nc > 0) {
                uint16_t ni;
                int wrote = 0;
                for (ni = 0; ni < saved_nc; ni++) {
                    const note_t *n = &cv.notes[ni];
                    if (!n->active) continue;
                    if (!wrote) {
                        fprintf(fp, ",\"t%dc%d_n\":\"", t, c);
                        wrote = 1;
                    }
                    fprintf(fp, "%u:%d:%d:%d",
                            (unsigned)n->tick, (int)n->pitch,
                            (int)n->vel, (int)n->gate);
                    /* a written-in copy's note: how it is struck (FL_PAD_*,
                     * seq8_flatten.c) — a fifth field an older build skips */
                    if (n->pad[1] & (FL_PAD_KEY | FL_PAD_OWN)) { fprintf(fp, ":%d", (int)n->pad[1]); SER_V38(); }
                    else if (n->pad[0] && n->pad[0] <= cl->xs_n) { fprintf(fp, ":0"); SER_V38(); }
                    /* ...and a Slicer note's own sound (clip_t.xs): a sixth */
                    if (n->pad[0] && n->pad[0] <= cl->xs_n) fprintf(fp, ":%d", (int)n->pad[0]);
                    /* ...and a written-in copy's note of no strike, its off's
                     * place among the notes on its tick (own_due): a seventh */
                    else if ((n->pad[1] == FL_PAD_OWN || n->pad[1] == FL_PAD_OFF) && n->pad[0]) { fprintf(fp, ":0:%d", (int)n->pad[0]); SER_V38(); }
                    fputc(';', fp);
                }
                if (wrote) fputc('"', fp);
            }
            /* a written copy's notes' own sounds (clip_t.xs): "dir,semi,start,len,level;" */
            {
                const uint8_t xn = cl->xs_n <= CLIP_XS ? cl->xs_n : CLIP_XS;
                if (xn) {
                    fprintf(fp, ",\"t%dc%d_xs\":\"", t, c);
                    SER_V38();
                    for (uint8_t q = 0; q < xn; q++)
                        fprintf(fp, "%d,%d,%d,%d,%d;", (int)cl->xs[q][0], (int)(int8_t)cl->xs[q][1], (int)cl->xs[q][2], (int)cl->xs[q][3], (int)cl->xs[q][4]);
                    fputc('"', fp);
                }
            }
            /* v=34 per-step trig conditions (sparse at array level).
             * ⚠ Written whether or not the clip has notes: a condition can sit
             * on an empty step, and this block used to live inside the note
             * list's `note_count > 0`, so laying out ratchets and clearing the
             * notes to re-record lost them on the next save. The loader has
             * always read them unconditionally. */
            {
                char k[24];
                snprintf(k, sizeof(k), "t%dc%d_si", t, c);
                write_step_hex_arr(fp, k, cv.iter,    cl_cap);
                snprintf(k, sizeof(k), "t%dc%d_sr", t, c);
                write_step_hex_arr(fp, k, cv.rnd,  cl_cap);
                snprintf(k, sizeof(k), "t%dc%d_sx", t, c);
                write_step_hex_arr(fp, k, cv.ratch, cl_cap);
                snprintf(k, sizeof(k), "t%dc%d_sxr", t, c);
                write_step_hex_arr(fp, k, cv.xrev,  cl_cap);
                snprintf(k, sizeof(k), "t%dc%d_sxs", t, c);
                write_step_hex_arr(fp, k, cv.xsemi, cl_cap);
                snprintf(k, sizeof(k), "t%dc%d_sxa", t, c);
                write_step_hex_arr(fp, k, cv.xstart, cl_cap);
                snprintf(k, sizeof(k), "t%dc%d_sxl", t, c);
                write_step_hex_arr(fp, k, cv.xlen, cl_cap);
            }
        }
    }
    /* Drum lane data (sparse — only drum-mode tracks).
     *
     * ⭐ EMPTY LANES (2026-09-24): a lane with NO notes used to be skipped whole, so
     * its length, loop start, step size, direction, pad note and play-effects
     * settings were lost on reload — set a clip to 4 bars with ALL LANES, put
     * hits on the kick only, and every other lane came back as 1 bar. Now:
     *   - `tNcN_lg` "len:ls:tps" — the clip's BASE geometry, the triple most of
     *     its 32 lanes share (written only when it is not the default), so an
     *     ALL LANES edit costs one key per clip, not 32;
     *   - a lane with notes writes `_len`/`_ls`/`_tps` only where it differs
     *     from that base;
     *   - a lane with no notes writes `_g` "len:ls:tps" (its geometry, and the
     *     marker that the lane exists) only when it differs from the base or
     *     carries another non-default setting.
     * Size: `_g` is ~28 bytes, so even every empty lane of every clip of 8 drum
     * tracks at a distinct geometry stays well inside state_buf —
     * test_drum_lane_geometry_survives_load.c pins the worst case. */
    for (t = 0; t < NUM_TRACKS; t++) {
        if (inst->tracks[t].pad_mode != PAD_MODE_DRUM) continue;
        /* The note each lane plays — the TRACK's, for every clip (sparse:
         * only a lane off its default). The per-clip `_mn` and `_g` note
         * below carry the same value: what the previous release reads. */
        uint8_t lnote[DRUM_LANES];
        for (int l = 0; l < DRUM_LANES; l++) {
            lnote[l] = __atomic_load_n(&inst->tracks[t].drum_lane_note[l], __ATOMIC_RELAXED);
            if (lnote[l] != (uint8_t)(DRUM_BASE_NOTE + l))
                fprintf(fp, ",\"t%dl%dmn\":%d", t, l, (int)lnote[l]);
        }
        const int lac = (int)__atomic_load_n(&inst->tracks[t].active_clip, __ATOMIC_RELAXED);
        FOR_CLIPS_IN(c, song_save_mask(&inst->song)) {
            int l;
            /* drum_clips[c] is legitimately NULL for empty slots even on a
             * drum-mode track (cleared/freed at runtime). Serializing such a
             * slot must skip it — dereferencing NULL here crashed the host
             * (SIGSEGV) on the next state_full poll after a clip clear. */
            const drum_clip_t *sdc = __atomic_load_n(&inst->tracks[t].drum_clips[c], __ATOMIC_ACQUIRE);
            if (!sdc) continue;
            int bl, bs, bt;
            drum_clip_base_geom(sdc, &bl, &bs, &bt);
            if (bl != SEQ_STEPS_DEFAULT || bs != 0 || bt != TICKS_PER_STEP)
                fprintf(fp, ",\"t%dc%d_lg\":\"%d:%d:%d\"", t, c, bl, bs, bt);
            for (l = 0; l < DRUM_LANES; l++) {
                const drum_lane_t *dl = dl_saved(sdc, l);
                const clip_t *dlc = aud_saved_clip(inst, t, c, l, &dl->clip);
                /* a grown lane: its storage read ONCE (as a melodic clip's) */
                clip_view_t lv;
                clip_view(dlc, &lv);
                uint16_t dl_nc = clip_saved_note_count(dlc);
                if (dl_nc > lv.ncap) dl_nc = lv.ncap;
                uint16_t ni;
                int has_active = 0;
                for (ni = 0; ni < dl_nc; ni++)
                    if (lv.notes[ni].active) { has_active = 1; break; }
                /* its size before the rest, so a load grows it first */
                if (lv.cap > SEQ_STEPS) { fprintf(fp, ",\"t%dc%dl%d_cap\":%d", t, c, l, (int)lv.cap); SER_V38(); }
                const int geom_differs = dlc->length != bl || dlc->loop_start != bs
                                      || dlc->ticks_per_step != bt;
                if (!has_active) {
                    /* (an empty lane of the ACTIVE clip off its default note
                     * is written too: the previous release takes the lane's
                     * note from it, as a file from before per-track notes
                     * does here — its pads play that clip's lanes) */
                    if (!geom_differs && !drum_lane_extras_nondefault(dl)
                        && !(c == lac && lnote[l] != (uint8_t)(DRUM_BASE_NOTE + l))) continue;
                    /* One packed key: "len:ls:tps:mn:pd:par" — a separate key
                     * per field cost twice the bytes, and in the worst case
                     * (every empty lane distinct) that is the difference
                     * between fitting state_buf and a refused save. */
                    fprintf(fp, ",\"t%dc%dl%d_g\":\"%d:%d:%d:%d:%d:%d\"", t, c, l,
                            (int)dlc->length, (int)dlc->loop_start, (int)dlc->ticks_per_step,
                            (int)lnote[l], (int)dlc->playback_dir,
                            (int)dlc->playback_audio_reverse);
                }
                if (has_active && lnote[l] != (uint8_t)(DRUM_BASE_NOTE + l))
                    fprintf(fp, ",\"t%dc%dl%d_mn\":%d", t, c, l, (int)lnote[l]);
                if (has_active && dlc->length != bl)
                    fprintf(fp, ",\"t%dc%dl%d_len\":%d", t, c, l, (int)dlc->length);
                if (has_active && dlc->loop_start != bs)
                    fprintf(fp, ",\"t%dc%dl%d_ls\":%d", t, c, l, (int)dlc->loop_start);
                /* Playback direction (v=35); sparse: 0=Forward = default, omitted. */
                if (has_active && dlc->playback_dir != 0)
                    fprintf(fp, ",\"t%dc%dl%d_pd\":%d", t, c, l, (int)dlc->playback_dir);
                if (has_active && dlc->playback_audio_reverse != 0)
                    fprintf(fp, ",\"t%dc%dl%d_par\":%d", t, c, l, (int)dlc->playback_audio_reverse);
                if (has_active && dlc->ticks_per_step != bt)
                    fprintf(fp, ",\"t%dc%dl%d_tps\":%d", t, c, l, (int)dlc->ticks_per_step);
                int wrote = 0;
                for (ni = 0; ni < dl_nc; ni++) {
                    const note_t *n = &lv.notes[ni];
                    if (!n->active) continue;
                    if (!wrote) { fprintf(fp, ",\"t%dc%dl%d_n\":\"", t, c, l); wrote = 1; }
                    fprintf(fp, "%u:%d:%d:%d",
                            (unsigned)n->tick, (int)n->pitch,
                            (int)n->vel, (int)n->gate);
                    if (n->pad[1] & (FL_PAD_KEY | FL_PAD_OWN)) { fprintf(fp, ":%d", (int)n->pad[1]); SER_V38(); }   /* (as a melodic note's) */
                    fputc(';', fp);
                }
                if (wrote) fputc('"', fp);
                /* v=34 per-step trig conditions (sparse at array level) */
                {
                    char k[28];
                    snprintf(k, sizeof(k), "t%dc%dl%d_si", t, c, l);
                    write_step_hex_arr(fp, k, lv.iter,  lv.cap);   /* every step it holds, as melodic; trailing zeros trimmed */
                    snprintf(k, sizeof(k), "t%dc%dl%d_sr", t, c, l);
                    write_step_hex_arr(fp, k, lv.rnd,   lv.cap);
                    snprintf(k, sizeof(k), "t%dc%dl%d_sx", t, c, l);
                    write_step_hex_arr(fp, k, lv.ratch, lv.cap);
                }
                /* Per-lane drum pfx params (sparse — only non-default).
                 * ⚠ Empty lanes: "default" differs by lane kind for delay_level. A
                 * lane with notes has always been read with an absent `_dpdl`
                 * = 0 (so its untouched 127 is written); an EMPTY lane (`_g`,
                 * new) is read against the init value 127, so an untouched one
                 * writes nothing — ~17 bytes on every empty lane otherwise. */
                {
                    const drum_pfx_params_t *dp = &dl->pfx_params;
                    const int dl_default = has_active ? 0 : drum_lane_init_delay_level();
                    if (dp->gate_time       != 100) fprintf(fp, ",\"t%dc%dl%d_dpg\":%d",   t, c, l, dp->gate_time);
                    if (dp->velocity_offset != 0)   fprintf(fp, ",\"t%dc%dl%d_dpvo\":%d",  t, c, l, dp->velocity_offset);
                    if (dp->quantize        != 0)   fprintf(fp, ",\"t%dc%dl%d_dpq\":%d",   t, c, l, dp->quantize);
                    if (dp->delay_time_idx  != DEFAULT_DRUM_DELAY_TIME_IDX) fprintf(fp, ",\"t%dc%dl%d_dpdt\":%d", t, c, l, dp->delay_time_idx);
                    if (dp->delay_level     != dl_default) fprintf(fp, ",\"t%dc%dl%d_dpdl\":%d",  t, c, l, dp->delay_level);
                    if (dp->repeat_times    != 0)   fprintf(fp, ",\"t%dc%dl%d_dpdr\":%d",  t, c, l, dp->repeat_times);
                    if (dp->fb_velocity     != 0)   fprintf(fp, ",\"t%dc%dl%d_dpfbv\":%d", t, c, l, dp->fb_velocity);
                    if (dp->fb_gate_time    != 0)   fprintf(fp, ",\"t%dc%dl%d_dpfbg\":%d", t, c, l, dp->fb_gate_time);
                    if (dp->fb_clock        != 0)   fprintf(fp, ",\"t%dc%dl%d_dpfbc\":%d", t, c, l, dp->fb_clock);
                    if (dp->delay_retrig    != 1)   fprintf(fp, ",\"t%dc%dl%d_dpdrt\":%d", t, c, l, dp->delay_retrig);
                    if (dp->note_length_mode != 0)  fprintf(fp, ",\"t%dc%dl%d_dpnl\":%d",  t, c, l, (int)dp->note_length_mode);
                }
            }
        }
    }
    /* Mute/solo state */
    fprintf(fp, ",\"mute\":\"");
    for (t = 0; t < NUM_TRACKS; t++) fputc(inst->mute[t] ? '1' : '0', fp);
    fputc('"', fp);
    fprintf(fp, ",\"solo\":\"");
    for (t = 0; t < NUM_TRACKS; t++) fputc(inst->solo[t] ? '1' : '0', fp);
    fputc('"', fp);
    /* Conductor role (sparse — only when a Conductor exists) */
    if (inst->conductor_track >= 0)
        fprintf(fp, ",\"cndt\":%d", inst->conductor_track);
    /* Snapshots — only emit occupied slots */
    {
        int n;
        for (n = 0; n < 16; n++) {
            if (!inst->snap_valid[n]) continue;
            fprintf(fp, ",\"sn%d_m\":\"", n);
            for (t = 0; t < NUM_TRACKS; t++) fputc(inst->snap_mute[n][t] ? '1' : '0', fp);
            fputc('"', fp);
            fprintf(fp, ",\"sn%d_s\":\"", n);
            for (t = 0; t < NUM_TRACKS; t++) fputc(inst->snap_solo[n][t] ? '1' : '0', fp);
            fputc('"', fp);
            for (t = 0; t < NUM_TRACKS; t++) {
                if (inst->snap_drum_eff_mute[n][t])
                    fprintf(fp, ",\"sn%dde%d\":%u", n, t, inst->snap_drum_eff_mute[n][t]);
            }
        }
    }
    /* Per-track: pad_mode (route saved above with channel) */
    for (t = 0; t < NUM_TRACKS; t++)
        fprintf(fp, ",\"t%d_pm\":%d", t, (int)inst->tracks[t].pad_mode);
    /* Audio: each clip's sample + settings, sparse. */
    au_save_state(inst, fp);
    /* Per-track: drum lane mute/solo bitmasks (sparse; omit if zero) */
    for (t = 0; t < NUM_TRACKS; t++) {
        if (inst->tracks[t].drum_lane_mute)
            fprintf(fp, ",\"t%ddlm\":%u", t, inst->tracks[t].drum_lane_mute);
        if (inst->tracks[t].drum_lane_solo)
            fprintf(fp, ",\"t%ddls\":%u", t, inst->tracks[t].drum_lane_solo);
    }
    /* Per-track: drum input quantize (sparse; omit if Off) */
    for (t = 0; t < NUM_TRACKS; t++) {
        if (inst->tracks[t].drum_inp_quant)
            fprintf(fp, ",\"t%ddiq\":%d", t, (int)inst->tracks[t].drum_inp_quant);
    }
    /* Per-track: drum repeat sync. Non-sparse — must persist explicit OFF
     * state, otherwise default (1) overrides the user's choice on reload. */
    for (t = 0; t < NUM_TRACKS; t++) {
        fprintf(fp, ",\"t%ddsy\":%d", t, (int)inst->tracks[t].drum_repeat_sync);
    }
    /* Per-track: drum repeat gate/vel_scale/nudge (sparse — only non-default) */
    { int l, s;
      for (t = 0; t < NUM_TRACKS; t++) {
          const seq8_track_t *tr_r = &inst->tracks[t];
          /* Rpt1 last-selected rate (per-track, sparse; default 2 = 1/8) */
          if (tr_r->drum_repeat_rate_idx != 2)
              fprintf(fp, ",\"t%d_drrt\":%d", t, (int)tr_r->drum_repeat_rate_idx);
          for (l = 0; l < DRUM_LANES; l++) {
              if (tr_r->drum_repeat_gate[l] != 0xFF)
                  fprintf(fp, ",\"t%dl%drg\":%d", t, l, (int)tr_r->drum_repeat_gate[l]);
              if (tr_r->drum_repeat_gate_len[l] != 8)
                  fprintf(fp, ",\"t%dl%drgl\":%d", t, l, (int)tr_r->drum_repeat_gate_len[l]);
              /* Rpt2 per-lane rate (sparse; default 2 = 1/8) */
              if (tr_r->drum_repeat2_rate_idx[l] != 2)
                  fprintf(fp, ",\"t%dl%dr2rt\":%d", t, l, (int)tr_r->drum_repeat2_rate_idx[l]);
              for (s = 0; s < 8; s++) {
                  if (tr_r->drum_repeat_vel_scale[l][s] != 255)
                      fprintf(fp, ",\"t%dl%drvs%d\":%d", t, l, s, (int)tr_r->drum_repeat_vel_scale[l][s]);
                  if (tr_r->drum_repeat_nudge[l][s] != 0)
                      fprintf(fp, ",\"t%dl%drn%d\":%d", t, l, s, (int)(int8_t)tr_r->drum_repeat_nudge[l][s]);
              }
          }
      }
    }
    /* Pad-pressure aftertouch automation (melodic clips, sparse per track/clip/lane).
     * Value = "<pitch>|<tick>:<val>;..." — pitch 0-127 poly, 255 channel-wide. */
    { int _ta, _ca2, _la, _ia;
      for (_ta = 0; _ta < NUM_TRACKS; _ta++)
          FOR_CLIPS_IN(_ca2, song_save_mask(&inst->song)) {
              const at_auto_t *_ata = at_r(&inst->tracks[_ta], _ca2);
              for (_la = 0; _la < AT_MAX_LANES; _la++) {
                  int _nat = __atomic_load_n(&_ata->count[_la], __ATOMIC_RELAXED);
                  if (_nat > AT_MAX_POINTS) _nat = AT_MAX_POINTS;
                  if (_ata->pitch[_la] == AT_LANE_FREE || _nat == 0) continue;
                  fprintf(fp, ",\"t%dc%dat%d\":\"%d|", _ta, _ca2, _la, (int)_ata->pitch[_la]);
                  for (_ia = 0; _ia < _nat; _ia++)
                      fprintf(fp, "%d:%d;",
                              (int)_ata->ticks[_la][_ia], (int)_ata->vals[_la][_ia]);
                  fputc('"', fp);
              }
              const uint32_t _atw = __atomic_load_n(&_ata->loop_len, __ATOMIC_RELAXED);
              if (_atw && at_auto_has_data(_ata)) { fprintf(fp, ",\"t%dc%datw\":%u", _ta, _ca2, (unsigned)_atw); SER_V38(); }
          }
    }
    /* Global settings */
    fprintf(fp, ",\"key\":%d,\"scale\":%d,\"lq\":%d",
            (int)inst->pad_key, (int)inst->pad_scale, (int)inst->launch_quant);
    fprintf(fp, ",\"bpm\":%.0f", inst->tracks[0].pfx.cached_bpm > 0
            ? inst->tracks[0].pfx.cached_bpm : (double)BPM_DEFAULT);
    fprintf(fp, ",\"saw\":%d", (int)inst->scale_aware);
    fprintf(fp, ",\"iq\":%d",  (int)inst->inp_quant);
    fprintf(fp, ",\"mic\":%d", (int)inst->midi_in_channel);
    if (inst->metro_on != 1)   fprintf(fp, ",\"metro_on\":%d", (int)inst->metro_on);
    if (inst->metro_vol != 80) fprintf(fp, ",\"metro_vol\":%d", (int)inst->metro_vol);
    /* Groove. _swa/_swr are the two swings under their old keys, still written
     * so a build from before the groove reads the same feel. */
    {
        /* while a trial plays, the groove that was CHOSEN is the one saved */
        groove_t gsave = inst->groove_backup_valid ? inst->groove_backup : inst->groove;
        gsave.amt = inst->groove.amt;
        /* a private copy, so these two make it safe however it was torn */
        if (gsave.n_slots > GROOVE_MAX_SLOTS) gsave.n_slots = GROOVE_MAX_SLOTS;
        gsave.name[sizeof(gsave.name) - 1] = '\0';
        const groove_t *g = &gsave;
        if (groove_is_swing(g) && g->amt != 0) fprintf(fp, ",\"_swa\":%d", (int)g->amt);
        if (g->kind == GROOVE_SWING_8)         fprintf(fp, ",\"_swr\":1");
        if (g->kind != GROOVE_SWING_16) fprintf(fp, ",\"_gk\":%d", (int)g->kind);
        if (g->amt != 0)      fprintf(fp, ",\"_ga\":%d", (int)g->amt);
        if (g->timing != 100) fprintf(fp, ",\"_gt\":%d", (int)g->timing);
        if (g->quantize != 0) fprintf(fp, ",\"_gq\":%d", (int)g->quantize);
        if (g->random != 0)   fprintf(fp, ",\"_gr\":%d", (int)g->random);
        if (g->velocity != 0) fprintf(fp, ",\"_gv\":%d", (int)g->velocity);
        /* The table travels WITH the project, so it survives the groove file
         * it came from being renamed or deleted. Kept while a swing is
         * selected too: switching back needs no file. */
        if (groove_has_table(g)) {
            char tab[2 + 8 + GROOVE_MAX_SLOTS * 12];
            groove_table_print(g, tab, (int)sizeof(tab));
            fprintf(fp, ",\"_gtab\":\"%s\"", tab);
            if (g->name[0]) fprintf(fp, ",\"_gn\":\"%s\"", g->name);
        }
    }
    if (inst->clock_follow_on)  fprintf(fp, ",\"_cf\":%d", (int)inst->clock_follow_on);
    if (inst->clock_send_on)    fprintf(fp, ",\"_cs\":%d", (int)inst->clock_send_on);
    /* Per-parameter automation. Sparse: a project with none writes no key, so
     * it reads back identically to every project written before automation
     * existed — which is why this needs no version bump and no migration. */
    if (off_thread) pa_serialize_locked(inst, fp);
    else            pa_serialize(inst, fp);
    /* The song: the same rule, every key absent without one. */
    song_serialize(inst, fp);
    fprintf(fp, "}");
    if (ser_v38 && !v38) __atomic_add_fetch(&ser_v38_missed, 1u, __ATOMIC_RELAXED);   /* (a racing edit can too: tests hold it at 0) */
}

static void seq8_do_serialize(seq8_instance_t *inst, FILE *fp) {
    seq8_serialize_body(inst, fp, 0);
}

/* ------------------------------------------------------------------ */
/* The save worker                                                      */
/*                                                                      */
/* Serializing on the SPI thread cost 4 ms at 122 KB against a 2.9 ms   */
/* frame. So chunk 0 only ASKS, and the lane feeder thread does the     */
/* work, into state_buf, while the SPI thread goes on changing what it  */
/* is reading. Three things make that safe:                             */
/*                                                                      */
/* MEMORY. Nothing the serializer reaches is freed while the instance   */
/* lives (drum clips and lanes are monotonic; notes, automation, song   */
/* and audio settings are inline) and destroy_instance stops this       */
/* thread first. Counts and indexes are read once and bounded.          */
/*                                                                      */
/* TEARS. A result is accepted only if ALL of these hold:               */
/*   - save_gen did not move and was even: no set_param, on_midi or     */
/*     slot hand-off overlapped the attempt, and no render marked the   */
/*     state dirty;                                                     */
/*   - the automation seqlock did not move;                             */
/*   - no render block was in progress between the two passes;          */
/*   - TWO full passes produced the same bytes. This is what catches a  */
/*     render-thread write that announces itself nowhere: any field     */
/*     that changed during the attempt differs between the passes,      */
/*     unless it changed and changed back inside it.                    */
/*                                                                      */
/* STARVATION. After SAVE_MAX_ATTEMPTS it gives up and the next chunk 0 */
/* serializes inline, as it always did: a late frame, never a lost save.*/
/*                                                                      */
/* The second pass needs no second buffer: only its hash is compared.   */
/* ------------------------------------------------------------------ */
/* Patient on purpose: giving up costs a late frame, so a burst of edits should
 * have ended by the last attempt (16 x 1 ms, plus the passes). */
#define SAVE_MAX_ATTEMPTS 16
#define SAVE_RETRY_US     1000

static uint64_t save_hash(const char *p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;              /* FNV-1a */
    for (size_t i = 0; i < n; i++) { h ^= (uint8_t)p[i]; h *= 0x100000001b3ull; }
    return h;
}

/* More keys than the loader's index holds? A file like that would still load,
 * through a full-file search per key on the SPI thread: minutes of silence. */
#ifdef SEQ8_TESTING
static int save_key_limit = JIDX_MAX_KEYS;      /* a test cannot write 65k real keys */
#else
#define save_key_limit JIDX_MAX_KEYS
#endif
static int save_keys_over(const char *p) {
    int keys = 0;
    for (; *p; p++)
        if (p[0] == '"' && p[1] == ':' && ++keys > save_key_limit) return 1;
    return 0;
}

/* save_keys_over for a file just written (open for reading too): the same
 * count, read back in pieces, a key's `":` split between two pieces included. */
static int save_file_keys_over(FILE *fp) {
    char b[4096];
    int keys = 0, prev_q = 0;
    size_t n;
    if (fseek(fp, 0, SEEK_SET) != 0) return 1;
    while ((n = fread(b, 1, sizeof b, fp)) > 0) {
        for (size_t i = 0; i < n; i++) {
            if (prev_q && b[i] == ':' && ++keys > save_key_limit) return 1;
            prev_q = b[i] == '"';
        }
    }
    return ferror(fp) ? 1 : 0;
}

/* One pass into state_buf. Returns its length, SAVE_PASS_TOOBIG, or
 * SAVE_PASS_FAILED. */
#define SAVE_PASS_FAILED  (-1)
#define SAVE_PASS_TOOBIG  (-2)
static long save_pass(seq8_instance_t *inst, uint64_t *hash) {
    FILE *fp = fmemopen(inst->state_buf, SEQ8_STATE_MAX - 1, "w");
    if (!fp) return SAVE_PASS_FAILED;
    seq8_serialize_body(inst, fp, 1);
    long pos = ftell(fp);
    fclose(fp);
    if (pos < 0) return SAVE_PASS_FAILED;
    if (pos >= (long)(SEQ8_STATE_MAX - 1)) {
        __atomic_store_n(&inst->save_over_keys, 0, __ATOMIC_RELAXED);
        return SAVE_PASS_TOOBIG;
    }
    inst->state_buf[pos] = '\0';
    state_buf_lock(inst, (size_t)pos);    /* before the SPI thread reads a chunk */
    if (save_keys_over(inst->state_buf)) {
        __atomic_store_n(&inst->save_over_keys, 1, __ATOMIC_RELAXED);
        return SAVE_PASS_TOOBIG;
    }
    __atomic_store_n(&inst->save_over_keys, 0, __ATOMIC_RELAXED);
    *hash = save_hash(inst->state_buf, (size_t)pos);
    return pos;
}

/* The stable snapshot, on the feeder thread: `pass` serializes into its
 * buffer and returns the length (or SAVE_PASS_*), and is run until two passes
 * agree with no edit, automation write, project change or render block
 * between them (see above). Returns the length, SAVE_PASS_TOOBIG,
 * SNAP_GAVE_UP; *ep the project it is of. A save's, and an offline take's
 * (seq8_resample.c). */
#define SNAP_GAVE_UP (-3)
static long snap_stable(seq8_instance_t *inst, long (*pass)(seq8_instance_t *, uint64_t *), uint32_t *ep_out) {
    for (int attempt = 0; attempt < SAVE_MAX_ATTEMPTS; attempt++) {
        if (attempt) usleep(SAVE_RETRY_US);          /* let the edit finish */
#ifdef SEQ8_TESTING
        __atomic_add_fetch(&g_save_test_attempts, 1, __ATOMIC_RELAXED);
#endif
        /* This is the lane feeder thread: a long run must not leave the live
         * recording path without spare lanes (a write finding none is dropped). */
        if (inst->lane_feeder_started) lane_pool_refill(inst);
        /* destroy_instance is waiting to join this thread */
        if (inst->lane_feeder_started && !__atomic_load_n(&inst->lane_feeder_run, __ATOMIC_ACQUIRE)) break;
        const uint32_t g0  = __atomic_load_n(&inst->save_gen, __ATOMIC_ACQUIRE);
        const uint32_t pa0 = pa_read_seq(inst);
        const uint32_t ep  = __atomic_load_n(&inst->save_epoch, __ATOMIC_ACQUIRE);
        if ((g0 & 1u) || (pa0 & 1u)) continue;       /* an edit is running now */

        uint64_t h1 = 0, h2 = 0;
        const long n1 = pass(inst, &h1);
        SAVE_TEST_HOOK(inst, 1);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&inst->save_gen, __ATOMIC_ACQUIRE) != g0 ||
            pa_read_seq_after(inst) != pa0 ||
            __atomic_load_n(&inst->save_epoch, __ATOMIC_ACQUIRE) != ep) continue;
        if (n1 == SAVE_PASS_FAILED) break;
        if (n1 == SAVE_PASS_TOOBIG) { *ep_out = ep; return SAVE_PASS_TOOBIG; }
        /* The moment between the passes must not be inside a render block: one
         * that wrote x before pass 1 read it and y after pass 2 read it would
         * leave both passes agreeing on a state that never existed. */
        if (__atomic_load_n(&inst->save_render_seq, __ATOMIC_ACQUIRE) & 1u) continue;

        if (inst->lane_feeder_started) lane_pool_refill(inst);
        const long n2 = pass(inst, &h2);
        SAVE_TEST_HOOK(inst, 2);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (n2 != n1 || h2 != h1) continue;
        if (__atomic_load_n(&inst->save_gen, __ATOMIC_ACQUIRE) != g0 ||
            pa_read_seq_after(inst) != pa0 ||
            __atomic_load_n(&inst->save_epoch, __ATOMIC_ACQUIRE) != ep) continue;
        *ep_out = ep;
        return n2;
    }
    return SNAP_GAVE_UP;
}

/* Runs on the feeder thread, a few hundred times a second: one atomic load
 * unless a save was asked for. */
static void save_worker_poll(seq8_instance_t *inst) {
    uint8_t want = SAVE_REQUESTED;
    uint32_t ep = 0;
    if (!__atomic_compare_exchange_n(&inst->save_phase, &want, SAVE_WORKING, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
    const long n = snap_stable(inst, save_pass, &ep);
    if (n == SAVE_PASS_TOOBIG) {
        /* Said here, on the edge, so the SPI thread never logs for it. */
        if (!__atomic_load_n(&inst->save_refused, __ATOMIC_RELAXED)) {
            char m[96];
            snprintf(m, sizeof(m),
                     "state_chunk: serialization exceeded state_buf (over %u bytes); refusing",
                     (unsigned)(SEQ8_STATE_MAX - 1));
            seq8_ilog(inst, m);
        }
        inst->save_ready_epoch = ep;
        __atomic_store_n(&inst->save_phase, SAVE_TOOBIG, __ATOMIC_RELEASE);
        return;
    }
    if (n >= 0) {
        inst->state_buf[n] = '\0';
        inst->save_ready_len   = (uint32_t)n;
        inst->save_ready_epoch = ep;
        __atomic_store_n(&inst->save_phase, SAVE_READY, __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(&inst->save_phase, SAVE_GAVE_UP, __ATOMIC_RELEASE);
}

/* The inline serialization chunk 0 has always done: for an instance with no
 * worker (offline copies), and for a worker that was starved. */
static int state_chunk_inline(seq8_instance_t *inst) {
#ifdef SEQ8_TESTING
    g_save_test_inline++;
#endif
    inst->state_snap_len = 0;
    FILE *_fp = fmemopen(inst->state_buf, SEQ8_STATE_MAX - 1, "w");
    if (!_fp) return SAVE_CK_NONE;
    seq8_do_serialize(inst, _fp);
    long _pos = ftell(_fp);
    fclose(_fp);
    {
        int _over = 0;
        if (_pos > 0 && _pos < (long)(SEQ8_STATE_MAX - 1)) {
            inst->state_buf[_pos] = '\0';
            _over = save_keys_over(inst->state_buf);
        }
        inst->save_over_keys = (uint8_t)_over;
        if (_over) _pos = (long)(SEQ8_STATE_MAX - 1);
    }
    if (_pos < 0 || _pos >= (long)(SEQ8_STATE_MAX - 1)) {
        /* Refuse rather than serve a prefix: a cut blob loads as a
         * silently smaller project. state_dirty stays set — nothing was
         * saved — and save_refused tells JS WHY chunk 0 came back empty,
         * which it otherwise cannot tell from "nothing to save".
         * Logged on the EDGE only: JS may ask again before the user has
         * shrunk anything. The size is the LIMIT: fmemopen stops counting
         * at its buffer, so the real length is unknown here, only that it
         * is larger. */
        if (!inst->save_refused) {
            char _m[96];
            snprintf(_m, sizeof(_m),
                     "state_chunk: serialization exceeded state_buf (over %u bytes); refusing",
                     (unsigned)(SEQ8_STATE_MAX - 1));
            seq8_ilog(inst, _m);
        }
        inst->save_refused = 1;
        inst->state_buf[0] = '\0';
        return SAVE_CK_NONE;
    }
    inst->save_refused = 0;
    inst->state_buf[_pos] = '\0';
    inst->state_snap_len = (uint32_t)_pos;
    if (inst->state_dirty) inst->state_dirty = SAVE_DIRTY_PARKED;   /* this thread: no edit can have landed */
    return SAVE_CK_SERVE;
}

/* SPI thread, chunk 0, the refusals already passed. Never serializes unless
 * there is no worker or the worker gave up. */
static int state_chunk_prepare(seq8_instance_t *inst) {
    if (!save_async(inst)) return state_chunk_inline(inst);
    const uint8_t ph = __atomic_load_n(&inst->save_phase, __ATOMIC_ACQUIRE);
    switch (ph) {
    case SAVE_REQUESTED:
    case SAVE_WORKING:
        return SAVE_CK_PENDING;
    case SAVE_GAVE_UP:
        __atomic_store_n(&inst->save_phase, SAVE_IDLE, __ATOMIC_RELEASE);
        return state_chunk_inline(inst);
    case SAVE_TOOBIG:
        __atomic_store_n(&inst->save_phase, SAVE_IDLE, __ATOMIC_RELEASE);
        if (inst->save_ready_epoch != inst->save_epoch) break;   /* the old project's verdict */
        inst->save_refused = 1;
        inst->state_snap_len = 0;
        inst->state_buf[0] = '\0';
        save_unpark(inst);
        return SAVE_CK_NONE;
    case SAVE_READY:
        __atomic_store_n(&inst->save_phase, SAVE_IDLE, __ATOMIC_RELEASE);
        if (inst->save_ready_epoch != inst->save_epoch) break;   /* the old project's blob */
        inst->save_refused = 0;
        inst->state_snap_len = inst->save_ready_len;
        return SAVE_CK_SERVE;
    default:
        break;
    }
    inst->state_snap_len = 0;                        /* state_buf is about to be the worker's */
    if (inst->state_dirty == 1) inst->state_dirty = SAVE_DIRTY_PARKED;   /* before the worker can start */
    __atomic_store_n(&inst->save_phase, SAVE_REQUESTED, __ATOMIC_RELEASE);
    return SAVE_CK_PENDING;
}

static void seq8_save_state(seq8_instance_t *inst) {
    /* SELECT-BEFORE-LOAD: nothing is loaded, so this instance holds defaults —
     * serializing them would overwrite a real project's state file with an
     * empty one. Every save path funnels through here; refuse them all until a
     * load has happened. (The JS deferred-save path is gated separately, on the
     * same flag read back via get_param, so it never even fetches state_full.) */
    if (inst->awaiting_select) return;
    /* An offline copy plays a snapshot: it never writes a project. */
    if (inst->offline) return;

    char dest[sizeof(inst->state_path)];
    /* NO DESTINATION AT ALL — no identity and no explicitly named path. There
     * is no fallback file to fall back to any more (deleting it is the point:
     * it let a session with no project save "somewhere"), so this save has
     * nowhere it is entitled to go.
     *
     * Under the identity design this is UNREACHABLE: the instance is dirty only
     * after a load, and a load only happens on a Move-confirmed project. It is
     * written anyway because "unreachable" has been wrong here twice, and
     * because a parked file can still be recovered while a refused save is gone
     * forever. Per-instance name, timestamped, never overwritten and never read
     * back by anything — recovery is a decision for a human, not an inference.
     *
     * Defaults are not work: a CLEAN instance simply returns, which is the
     * crash-before-init case and has nothing worth keeping. */
    if (!inst->state_uuid[0] && !inst->state_path[0]) {
        if (!inst->state_dirty) return;
        int pn = snprintf(dest, sizeof(dest),
                          SEQ8_QUARANTINE_DIR "/" SEQ8_STATE_PREFIX "-%u-%lld.json",
                          (unsigned)inst->instance_nonce, (long long)time(NULL));
        if (pn < 0 || (size_t)pn >= sizeof(dest)) return;
        seq8_ilog(inst, "SAVE WITH NO IDENTITY — PARKED, not written to any project:");
        seq8_ilog(inst, dest);
    } else {
        /* Re-resolve per save, WITH the chooser: the state dir may not exist yet
         * (a project's first save), and a plain ensure_parent_dir would make a
         * `dAVEBOx/` that can list before Move's song folder — the set-folder
         * order bug. A raw state_path (no uuid) is left as given. */
        if (inst->state_uuid[0])
            seq8_set_state_path(inst->state_path, sizeof(inst->state_path), inst->state_uuid, 1);
        snprintf(dest, sizeof(dest), "%s", inst->state_path);
    }
    ensure_parent_dir(dest);
    /* Temp sibling + fsync + rename, never a truncating write to the live path:
     * the serialize below is thousands of fprintf calls, so writing in place
     * would leave the only on-disk copy a fragment for the whole of it. The
     * loader parses with strstr and would accept such a fragment as a real
     * project, quietly missing whatever the cut removed. Same contract as the
     * host's host_write_file — either the old state or the new one, never a
     * blend of the two. */
    char tmp_path[sizeof(dest) + 8];
    int _n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", dest);
    if (_n < 0 || (size_t)_n >= sizeof(tmp_path)) return;
    /* ⚠ A failure SAYS so. This used to return or remove the temp file with no
     * trace, so a suspend / quit / project-switch save that never reached the
     * disk looked exactly like one that did (2026-10-04 review). Only the
     * failure path logs; the save itself already does file I/O. */
    FILE *fp = fopen(tmp_path, "w+");
    if (!fp) {
        seq8_ilog(inst, "SAVE FAILED: cannot open temp file:");
        seq8_ilog(inst, tmp_path);
        return;
    }
    seq8_do_serialize(inst, fp);
    int ok = (fflush(fp) == 0);
    /* The same limits as every other save (state_chunk_): a file over 4 MiB
     * cannot come back through state_buf, and one over the load index's keys
     * loads by a whole-file search per key on the SPI thread — minutes of
     * silence. Refused here too, so the project file keeps its last good
     * version; save_refused says why, as for the deferred save. */
    if (ok) {
        const long sz = ftell(fp);
        const int too_big = sz < 0 || sz >= (long)(SEQ8_STATE_MAX - 1);
        const int over_keys = !too_big && save_file_keys_over(fp);
        if (too_big || over_keys) {
            fclose(fp);
            remove(tmp_path);
            if (!inst->save_refused)
                seq8_ilog(inst, over_keys ? "SAVE REFUSED: over the load index's keys; the file keeps its last save"
                                          : "SAVE REFUSED: over the state size; the file keeps its last save");
            inst->save_over_keys = (uint8_t)over_keys;
            inst->save_refused = 1;
            return;
        }
    }
    ok = ok && (fsync(fileno(fp)) == 0);
    if (fclose(fp) != 0) ok = 0;
    if (!ok || rename(tmp_path, dest) != 0) {
        remove(tmp_path);
        seq8_ilog(inst, ok ? "SAVE FAILED: rename onto the project file failed:"
                           : "SAVE FAILED: write/fsync of the temp file failed:");
        seq8_ilog(inst, dest);
        return;
    }
    inst->save_refused = 0;              /* it fits again: as the deferred save says */
    inst->save_over_keys = 0;
}

/* A load that finds NO project data — no file, an empty one, a Clear Session
 * sentinel (v=0) or a file of another version, deleted — opens a brand-new
 * project, and a brand-new project starts with track 1 in DRUM mode, as a new
 * instance does (create_instance). `state_load` has just reset every track to
 * melodic so the previous project's drum tracks cannot leak; without this the
 * drum default came back only if the UI later pushed `t0_pad_mode`, which it
 * does only when it finds no UI sidecar — and the UI reads pad modes BACK from
 * here. `state_load` also cleared every allocated drum clip, so the lanes this
 * brings up are empty. */
static void seq8_fresh_project_defaults(seq8_instance_t *inst) {
    /* Unconditional: the only caller is `state_load`, which has just set every
     * track melodic. */
    inst->tracks[0].pad_mode = PAD_MODE_DRUM;
    drum_clips_alloc(inst, &inst->tracks[0]);
}

#ifdef SEQ8_TESTING
/* Test hook: cap the bytes seq8_load_state may read (-1 = no cap), so a short
 * read can be driven without a faulty disk. */
static long seq8_test_read_cap = -1;
#endif

static void seq8_load_state(seq8_instance_t *inst) {
    /* A preview never outlives the project it was previewing in: the clips it
     * would restore are about to be replaced. */
    inst->aud.active = 0;
    inst->aud.pending = 0;
    inst->aud.n = 0;
    inst->aud.sn = 0;
    /* A load is the selection: from here on a project IS live and saving is
     * allowed again. Cleared up front, not on success — a missing/empty state
     * file is a legitimate brand-new project, and leaving the flag set would
     * silently discard everything the user then recorded into it. */
    inst->load_short = 0;                /* a new load: saving on until it is cut short */
    inst->load_short_t = -1;
    inst->awaiting_select = 0;
    /* "Too big to save" described the project being replaced, not this one. */
    inst->save_refused = 0;
    /* The samples belong to the project being left, whatever happens next. */
    au_reset_all(inst);
    FILE *fp = fopen(inst->state_path, "r");
    if (!fp) { seq8_fresh_project_defaults(inst); return; }
    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsz <= 0) { fclose(fp); remove(inst->state_path); seq8_fresh_project_defaults(inst); return; }
    /* ⚠ A file that EXISTS but cannot be read IN FULL is a load that did not
     * happen — never a brand-new project. These used to return silently on a
     * malloc failure, accept a short read as the whole file, and treat a
     * zero-byte read of a non-empty file as empty AND DELETE IT. Each left the
     * instance (already reset by state_load) blank or partial with saving
     * armed, so the next edit saved that over the real file (2026-10-04
     * review). Now: log, re-arm awaiting_select so every save path refuses,
     * and leave the file alone. */
    char *buf = (char *)malloc((size_t)fsz + 1);
    if (!buf) {
        fclose(fp);
        seq8_ilog(inst, "LOAD FAILED: no memory for the state file; saving stays off");
        inst->awaiting_select = 1;
        return;
    }
    size_t want = (size_t)fsz;
#ifdef SEQ8_TESTING
    if (seq8_test_read_cap >= 0 && (size_t)seq8_test_read_cap < want) want = (size_t)seq8_test_read_cap;
#endif
    size_t n = want ? fread(buf, 1, want, fp) : 0;
    fclose(fp);
    if (n != (size_t)fsz) {
        seq8_load_buf_free(buf);
        seq8_ilog(inst, "LOAD FAILED: short read of the state file; saving stays off:");
        seq8_ilog(inst, inst->state_path);
        inst->awaiting_select = 1;
        return;
    }
    buf[n] = '\0';
    /* One pass, so the ~15k getter lookups below stop rescanning the file. */
    jidx_build(buf);

    /* Version gate: v=36, v=37 (SEQ8_STATE_V: Audio and Slicer tracks) and
     * v=38 (the same, with a song) load. A file from a NEWER build is refused and never deleted: the flag
     * reads 2 and the UI says so (an older build would have read it wrong).
     * Clear Session sentinel (v=0) is silently wiped. Genuine old-format files
     * (0 < v < 36) defer deletion behind a JS confirm dialog — flag 1 is set
     * on first encounter, consumed on re-entry (only flag 1: a newer file's
     * flag 2 left over must not turn the next old file's question into a
     * silent delete).
     *
     * ⚠ Every exit from here is a load that did NOT happen, so the automation
     * the instance is holding belongs to whatever was loaded BEFORE. Clearing
     * it is not tidiness: without this, Clear Session wipes the notes and the
     * automation plays on over an empty project, and the next save writes it
     * back into the cleared file. */
    {
        int sv = json_get_int(buf, "v", -1);
        if (sv > SEQ8_STATE_V_SONG) {
            seq8_load_buf_free(buf);
            pa_reset_all(inst);
            song_reset(inst);
            inst->state_version_mismatch = 2;
            seq8_ilog(inst, "SEQ8 state: made by a newer dAVEBOx, not loaded");
            return;
        }
        if (sv != 36 && sv != SEQ8_STATE_V && sv != SEQ8_STATE_V_SONG) {
            seq8_load_buf_free(buf);
            pa_reset_all(inst);
            song_reset(inst);
            if (sv > 0 && inst->state_version_mismatch != 1) {
                inst->state_version_mismatch = 1;
                seq8_ilog(inst, "SEQ8 state: version mismatch, awaiting JS confirm");
                return;
            }
            inst->state_version_mismatch = 0;
            remove(inst->state_path);
            seq8_ilog(inst, "SEQ8 state: wrong version, deleted");
            seq8_fresh_project_defaults(inst);
            return;
        }
    }
    /* A kind of track this build does not know (a pad mode past
     * PAD_MODE_MAX) can only come from a newer build: refused as one, before
     * anything is applied — clamped, it would load as another kind of track
     * and the next save would lose what it was. */
    {
        int _t;
        char _k[16];
        for (_t = 0; _t < NUM_TRACKS; _t++) {
            int pm;
            snprintf(_k, sizeof _k, "t%d_pm", _t);
            pm = json_get_int(buf, _k, 0);
            if (pm < 0 || pm > PAD_MODE_MAX) {
                seq8_load_buf_free(buf);
                pa_reset_all(inst);
                song_reset(inst);
                inst->state_version_mismatch = 2;
                seq8_ilog(inst, "SEQ8 state: a track kind this build does not know, not loaded");
                return;
            }
        }
    }
    /* A song in any format but the one song_parse reads (SONG_SGV): a newer
     * one, a development one, or song keys with no format at all. The
     * project is refused as a newer one is, never loaded without its song —
     * the next save would write the project back with the song gone. */
    if (json_get_int(buf, "sgv", 0) != SONG_SGV
        && (strstr(buf, "\"sgv\":") || strstr(buf, "\"sgr\":") || strstr(buf, "\"sgw\":")
            || strstr(buf, "\"sgl\":") || strstr(buf, "\"sgm\":") || strstr(buf, "\"sga\":")
            || strstr(buf, "\"sgp\":"))) {
        seq8_load_buf_free(buf);
        pa_reset_all(inst);
        song_reset(inst);
        inst->state_version_mismatch = 2;
        seq8_ilog(inst, "SEQ8 state: a song format this build does not know, not loaded");
        return;
    }
    inst->state_version_mismatch = 0;

    /* The song, before the clip loops. Resets first, so a file without one
     * leaves no song behind. */
    song_parse(inst, buf);

    /* AT automation: clear all lanes before the sparse parse below (frees lanes
     * to 254 and prevents append-on-reload). */
    { int _rt, _rc;
      for (_rt = 0; _rt < NUM_TRACKS; _rt++)
          for (_rc = 0; _rc < NUM_CLIPS; _rc++)
              at_clear(&inst->tracks[_rt], _rc);
    }

    int t, c;
    char key[32];
    for (t = 0; t < NUM_TRACKS; t++) {
        snprintf(key, sizeof(key), "t%d_ac", t);
        {   /* a hidden row only while the song in this file owns it */
            const int _ac = json_get_int(buf, key, 0);
            inst->tracks[t].active_clip = (uint8_t)(clip_row_live(_ac, song_hid_mask(&inst->song)) ? _ac
                                                    : _ac >= NUM_CLIPS ? 0 : clamp_i(_ac, 0, NUM_CLIPS - 1));
        }

        snprintf(key, sizeof(key), "t%d_wr", t);
        inst->tracks[t].will_relaunch = (uint8_t)clamp_i(
            json_get_int(buf, key, 0), 0, 1);

        snprintf(key, sizeof(key), "t%d_ch", t);
        /* Fallback when the key is absent (older v=36 sets): track N → ch N
         * (tracks 1-4 → ch 1-4 for Move, tracks 5-8 → ch 5-8 for Schwung). */
        inst->tracks[t].channel = (uint8_t)clamp_i(
            json_get_int(buf, key, t), 0, 15);

        snprintf(key, sizeof(key), "t%d_rt", t);
        /* ⚠ The upper bound is the LAST route, ROUTE_NONE — a clamp to
         * ROUTE_EXTERNAL here turned a saved NONE track into an EXTERNAL one on
         * load, silently (the one data-losing edge of adding a route). */
        inst->tracks[t].pfx.route = track_route_allowed(inst, (uint8_t)clamp_i(
            json_get_int(buf, key, ROUTE_SCHWUNG), ROUTE_SCHWUNG, ROUTE_NONE));
        /* ⚠ A track's route lives in TWO places, and a drum track is emitted
         * from the SECOND one. Every drum note -- pad press and sequencer
         * playback alike -- goes out through drum_lane_pfx[lane], which carries
         * its own `route`; tracks[t].pfx.route is what get_param answers and
         * what the Instrument row draws. Restoring only the track copy leaves
         * the lanes holding whatever create_instance put there, which for
         * tracks 1-4 is ROUTE_MOVE.
         *
         * That is a silent, load-only split-brain: the editor opens the right
         * Schwung instrument and the row reads correctly, while the pads and the
         * sequencer keep playing the Move instrument -- and nothing logs. It
         * survived a long hunt because it needs a RELOAD (the live setter in
         * sp_track_config.c DOES fan out, so picking an instrument looks fine),
         * a track in DRUM mode, and one of tracks 1-4.
         *
         * Diagnosed on hardware 2026-09-08 from a project whose t0_rt was a
         * correctly-saved 0 while the shim logged MIDI injections to Move.
         *
         * `slot` needs no such line: it is never loaded here (see below), so the
         * lanes keep the init value the track itself still has. `midi_to` is
         * fanned out at its own load below -- the asymmetry between those two
         * and this one IS the bug. Keep all three together. */
        { int _rl; for (_rl = 0; _rl < DRUM_LANES; _rl++)
            inst->tracks[t].drum_lane_pfx[_rl].route = inst->tracks[t].pfx.route; }

        /* The slot is NOT loaded. It is the track index, set at init and never
         * varied, so a stored `t%d_sl` can only disagree with the model — and
         * projects written before this carry exactly such a value (tracks 5-8
         * pointing at slots A-D, from when the count was 4). Ignoring it is the
         * migration: those tracks move to their own chains, which are empty in
         * those projects. Deliberate, and signed off — the alternative is
         * honouring a mapping the UI can no longer show or edit.
         * ⚠ SEQ8_LEGACY_CHAIN_SLOTS is now unused by this file. It is left
         * defined on purpose: one behaviour move at a time. */

        /* `MIDI to Track N` (0 = own instrument). Absent = 0, which is what
         * every set written before this existed means. */
        /* What the old project had in its module, and sounding from it. */
        post_release_all(inst, &inst->tracks[t]);
        snprintf(key, sizeof(key), "t%d_fo", t);
        inst->tracks[t].fx_post = json_get_int(buf, key, 0) ? 1 : 0;
        snprintf(key, sizeof(key), "t%d_fp", t);
        inst->tracks[t].fx_pre = json_get_int(buf, key, 0) ? 1 : 0;

        snprintf(key, sizeof(key), "t%d_mt", t);
        {
            uint8_t mt = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, NUM_TRACKS);
            /* A track cannot play its OWN instrument through the follow path —
             * that is what midi_to=0 already means, and allowing it would make
             * the same destination expressible two ways. */
            if (mt == (uint8_t)(t + 1)) mt = 0;
            inst->tracks[t].pfx.midi_to = mt;
            { int _sl; for (_sl = 0; _sl < DRUM_LANES; _sl++) inst->tracks[t].drum_lane_pfx[_sl].midi_to = mt; }
        }

        snprintf(key, sizeof(key), "t%d_lp", t);
        inst->tracks[t].pfx.looper_on = (uint8_t)(json_get_int(buf, key, 1) ? 1 : 0);
        snprintf(key, sizeof(key), "t%d_ma", t);
        inst->mute_audio[t] = (uint8_t)(json_get_int(buf, key, 0) ? 1 : 0);
        /* this project's buses are its own: re-assert from what it says */
        inst->amute_tgt[t] = -1;

        {
            play_fx_t *gfx = &inst->tracks[t].pfx;
            snprintf(key, sizeof(key), "t%d_goa", t);
            gfx->g_amt      = (int8_t)clamp_i(json_get_int(buf, key, -1), -1, 100);
            snprintf(key, sizeof(key), "t%d_got", t);
            gfx->g_timing   = (int8_t)clamp_i(json_get_int(buf, key, -1), -1, 100);
            snprintf(key, sizeof(key), "t%d_gov", t);
            gfx->g_velocity = (int8_t)clamp_i(json_get_int(buf, key, -1), -1, 100);
            snprintf(key, sizeof(key), "t%d_gor", t);
            gfx->g_random   = (int8_t)clamp_i(json_get_int(buf, key, -1), -1, 100);
            /* the switch this replaced: Groove Off was written as tN_gon 0 */
            snprintf(key, sizeof(key), "t%d_gon", t);
            if (gfx->g_amt < 0 && json_get_int(buf, key, 1) == 0) gfx->g_amt = 0;
        }

        FOR_LIVE_CLIPS(inst, c) {
            clip_t *cl = &inst->tracks[t].clips[c];

            /* A grown clip's size first (absent = 256). A load grows it here,
             * synchronously, as it reads the file (a load already reads and
             * parses files where it runs). A clip left grown by the project
             * before lets its block go through the feeder (which may be
             * working on it), and a size that differs takes a fresh block.
             * Refused (over the song's budget) it loads its first 256 steps
             * and says the song is full. */
            snprintf(key, sizeof(key), "t%dc%d_cap", t, c);
            {
                int want = json_get_int(buf, key, SEQ_STEPS);
                want = want / SEQ_STEPS * SEQ_STEPS;
                if (want > CLIP_CAP_MAX) want = CLIP_CAP_MAX;
                /* a song row's clip only where this track has a region on it */
                if (c >= CLIP_HID0 && !(song_track_rows(&inst->song, t) & (1ull << (c - CLIP_HID0))))
                    want = SEQ_STEPS;
                if (want <= SEQ_STEPS) { if (cl->ext) clip_release_request(inst, t, c); }
                else if (want != (int)cl->cap) {
                    clip_release_request(inst, t, c);
                    if (!clip_grow(cl, (uint32_t)want)) {
                        /* loaded cut to 256 steps: saving it would lose the rest */
                        inst->cb_full = 1;
                        if (!inst->load_short) inst->load_short_t = (int8_t)t;
                        inst->load_short = 1;
                        seq8_ilog(inst, "LOAD: a long clip did not fit the song's memory; saving stays off");
                    }
                }
            }

            snprintf(key, sizeof(key), "t%dc%d_len", t, c);
            cl->length = (uint16_t)clamp_i(
                json_get_int(buf, key, SEQ_STEPS_DEFAULT), 1, (int)cl->cap);

            snprintf(key, sizeof(key), "t%dc%d_ls", t, c);
            cl->loop_start = (uint16_t)clamp_i(
                json_get_int(buf, key, 0), 0, (int)cl->cap - (int)cl->length);

            /* Playback direction (v=35); default 0=Forward when sparse-absent. */
            snprintf(key, sizeof(key), "t%dc%d_pd", t, c);
            cl->playback_dir = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 3);
            snprintf(key, sizeof(key), "t%dc%d_pg", t, c);
            cl->program  = (int16_t)clamp_i(json_get_int(buf, key, -1), -1, 127);
            snprintf(key, sizeof(key), "t%dc%d_bm", t, c);
            cl->bank_msb = (int16_t)clamp_i(json_get_int(buf, key, -1), -1, 127);
            snprintf(key, sizeof(key), "t%dc%d_bl", t, c);
            cl->bank_lsb = (int16_t)clamp_i(json_get_int(buf, key, -1), -1, 127);
            cl->pp_dir_state = initial_pp_dir(cl->playback_dir);
            snprintf(key, sizeof(key), "t%dc%d_par", t, c);
            cl->playback_audio_reverse = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 1);

            snprintf(key, sizeof(key), "t%dc%d_se", t, c);
            cl->stretch_exp = (int8_t)clamp_i(json_get_int(buf, key, 0), -8, 8);

            snprintf(key, sizeof(key), "t%dc%d_cs", t, c);
            cl->clock_shift_pos = (uint16_t)clamp_i(
                json_get_int(buf, key, 0), 0, (int)cl->length - 1);

            snprintf(key, sizeof(key), "t%dc%d_tps", t, c);
            {
                int raw_tps = json_get_int(buf, key, (int)TICKS_PER_STEP);
                /* Validate: must be one of the six allowed values */
                int vi, valid = 0;
                for (vi = 0; vi < 6; vi++)
                    if (raw_tps == (int)TPS_VALUES[vi]) { valid = 1; break; }
                cl->ticks_per_step = valid ? (uint16_t)raw_tps : TICKS_PER_STEP;
            }

            /* note list: "tick:pitch:vel:gate[:strike];" (strike: a written-in
             * copy's note_t pad[1], FL_PAD_*) */
            {
                char nkey[32];
                snprintf(nkey, sizeof(nkey), "t%dc%d_n", t, c);
                const char *p = json_str_at(buf, nkey);
                if (p) {
                    /* Accept any tick within storage capacity. Notes outside the
                     * loop window are preserved; clip_len bound would drop them. */
                    uint32_t max_tick = (uint32_t)cl->cap * cl->ticks_per_step;
                    while (*p && *p != '"') {
                        unsigned long tick_val = 0;
                        while (*p >= '0' && *p <= '9')
                            tick_val = tick_val * 10 + (unsigned long)(*p++ - '0');
                        if (*p != ':') { while (*p && *p != ';' && *p != '"') p++; if (*p==';') p++; continue; }
                        p++;
                        int pitch_val = 0;
                        while (*p >= '0' && *p <= '9') pitch_val = pitch_val*10 + (*p++ - '0');
                        if (*p != ':') { while (*p && *p != ';' && *p != '"') p++; if (*p==';') p++; continue; }
                        p++;
                        int vel_val = 0;
                        while (*p >= '0' && *p <= '9') vel_val = vel_val*10 + (*p++ - '0');
                        if (*p != ':') { while (*p && *p != ';' && *p != '"') p++; if (*p==';') p++; continue; }
                        p++;
                        int gate_val = 0;
                        while (*p >= '0' && *p <= '9') gate_val = gate_val*10 + (*p++ - '0');
                        int strike = 0, snd = 0, rank = 0;
                        if (*p == ':') { p++; while (*p >= '0' && *p <= '9') strike = strike*10 + (*p++ - '0'); }
                        if (*p == ':') { p++; while (*p >= '0' && *p <= '9') snd = snd*10 + (*p++ - '0'); }   /* (its own sound: clip_t.xs) */
                        if (*p == ':') { p++; while (*p >= '0' && *p <= '9') rank = rank*10 + (*p++ - '0'); }   /* (its off's place: own_due) */
                        while (*p && *p != ';' && *p != '"') p++;
                        if (*p == ';') p++;
                        if ((uint32_t)tick_val < max_tick) {
                            int gmax_ld = (int)cl->cap * cl->ticks_per_step; if (gmax_ld > 65535) gmax_ld = 65535;
                            const int ni = clip_insert_note(cl, (uint32_t)tick_val,
                                             (uint16_t)clamp_i(gate_val, strike == FL_PAD_OWN ? 0 : 1, gmax_ld),
                                             (uint8_t)clamp_i(pitch_val, 0, 127),
                                             (uint8_t)clamp_i(vel_val, 0, 127));
                            if (ni >= 0 && (strike & (FL_PAD_KEY | FL_PAD_OWN)) && strike < 256) cl->notes[ni].pad[1] = (uint8_t)strike;
                            if (ni >= 0 && snd >= 1 && snd <= CLIP_XS) cl->notes[ni].pad[0] = (uint8_t)snd;
                            else if (ni >= 0 && (strike == FL_PAD_OWN || strike == FL_PAD_OFF) && rank > 0 && rank < 256) cl->notes[ni].pad[0] = (uint8_t)rank;
                        }
                    }
                }
            }
        }
    }
    /* Mute/solo state */
    json_get_steps(buf, "mute", inst->mute, NUM_TRACKS);
    json_get_steps(buf, "solo", inst->solo, NUM_TRACKS);
    /* Snapshots */
    {
        int n;
        char skey[12];
        for (n = 0; n < 16; n++) {
            snprintf(skey, sizeof(skey), "sn%d_m", n);
            if (!json_str_at(buf, skey)) continue;
            json_get_steps(buf, skey, inst->snap_mute[n], NUM_TRACKS);
            snprintf(skey, sizeof(skey), "sn%d_s", n);
            json_get_steps(buf, skey, inst->snap_solo[n], NUM_TRACKS);
            for (t = 0; t < NUM_TRACKS; t++) {
                snprintf(key, sizeof(key), "sn%dde%d", n, t);
                inst->snap_drum_eff_mute[n][t] = json_get_uint(buf, key, 0);
            }
            inst->snap_valid[n] = 1;
        }
    }
    /* Per-track: pad_mode (route/channel already loaded above) */
    for (t = 0; t < NUM_TRACKS; t++) {
        snprintf(key, sizeof(key), "t%d_pm", t);
        /* every kind up to PAD_MODE_MAX survives a reload (one past it was
         * refused at the gate); clamping to 0..1 once silently turned a saved
         * Conductor into a Drum track. */
        inst->tracks[t].pad_mode = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, PAD_MODE_MAX);
        if (inst->tracks[t].pad_mode == PAD_MODE_DRUM)
            drum_clips_alloc(inst, &inst->tracks[t]);
        /* An Audio clip has no steps (the sample is the clip): becoming Audio
         * wipes them, so a file's are left over from another format and would
         * show a clip with no sample on the grid. */
        if (inst->tracks[t].pad_mode == PAD_MODE_AUDIO && json_get_int(buf, "cndt", -1) != t) {
            int c;
            FOR_LIVE_CLIPS(inst, c) clip_wipe_notes(&inst->tracks[t].clips[c]);
        }
    }
    /* Audio and Slicer (after pad_mode): asks the loader for every sample. */
    au_load_state(inst, buf);
    /* Per-track: drum lane mute/solo bitmasks */
    for (t = 0; t < NUM_TRACKS; t++) {
        snprintf(key, sizeof(key), "t%ddlm", t);
        inst->tracks[t].drum_lane_mute = json_get_uint(buf, key, 0);
        snprintf(key, sizeof(key), "t%ddls", t);
        inst->tracks[t].drum_lane_solo = json_get_uint(buf, key, 0);
    }
    /* Per-track: drum input quantize */
    for (t = 0; t < NUM_TRACKS; t++) {
        snprintf(key, sizeof(key), "t%ddiq", t);
        inst->tracks[t].drum_inp_quant = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 8);
    }
    /* Per-track: drum repeat sync */
    for (t = 0; t < NUM_TRACKS; t++) {
        snprintf(key, sizeof(key), "t%ddsy", t);
        inst->tracks[t].drum_repeat_sync = (uint8_t)clamp_i(json_get_int(buf, key, 1), 0, 1);
    }
    /* Drum repeat gate/vel_scale/nudge + Rpt1/Rpt2 rates (sparse; missing = defaults set by drum_repeat_init_defaults) */
    { int l, s;
      for (t = 0; t < NUM_TRACKS; t++) {
          seq8_track_t *tr_r = &inst->tracks[t];
          snprintf(key, sizeof(key), "t%d_drrt", t);
          tr_r->drum_repeat_rate_idx = (uint8_t)clamp_i(json_get_int(buf, key, 2), 0, 7);
          for (l = 0; l < DRUM_LANES; l++) {
              snprintf(key, sizeof(key), "t%dl%drg", t, l);
              tr_r->drum_repeat_gate[l] = (uint8_t)(json_get_int(buf, key, 255) & 0xFF);
              snprintf(key, sizeof(key), "t%dl%drgl", t, l);
              tr_r->drum_repeat_gate_len[l] = (uint8_t)clamp_i(json_get_int(buf, key, 8), 1, 8);
              snprintf(key, sizeof(key), "t%dl%dr2rt", t, l);
              tr_r->drum_repeat2_rate_idx[l] = (uint8_t)clamp_i(json_get_int(buf, key, 2), 0, 7);
              for (s = 0; s < 8; s++) {
                  kb(key, "t", t, "l", l, "rvs", s, NULL);
                  /* Absolute 1..127, 255 = Thru (default). */
                  {
                      int _gl = json_get_int(buf, key, 255);
                      if (_gl > 127) _gl = 255;                       /* Thru */
                      else _gl = clamp_i(_gl, 1, 127);
                      tr_r->drum_repeat_vel_scale[l][s] = (uint8_t)_gl;
                  }
                  kb(key, "t", t, "l", l, "rn", s, NULL);
                  tr_r->drum_repeat_nudge[l][s] = (int8_t)clamp_i(json_get_int(buf, key, 0), -50, 50);
              }
          }
      }
    }
    /* TRACK ARP — per-track params (sparse; missing = defaults) */
    for (t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr2 = &inst->tracks[t];
        snprintf(key, sizeof(key), "t%d_tast", t);
        tr2->tarp.style = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 9);
        tr2->tarp_on    = tr2->tarp.style != 0 ? 1 : 0;
        snprintf(key, sizeof(key), "t%d_tart", t);
        tr2->tarp.rate_idx = (uint8_t)clamp_i(json_get_int(buf, key, ARP_RATE_DEFAULT), 0, 9);
        snprintf(key, sizeof(key), "t%d_taoc", t);
        {
            /* Audio's Step reaches 15 (a chop per repeat); a pitched track's
             * octaves stop at 4 (t%d_pm is read above) */
            int lim = pad_mode_sampled(tr2->pad_mode) ? 15 : 4;
            tr2->tarp.octaves = (int8_t)clamp_i(json_get_int(buf, key, 0), -lim, lim);
        }
        snprintf(key, sizeof(key), "t%d_tagt", t);
        tr2->tarp.gate_pct = (uint16_t)clamp_i(json_get_int(buf, key, 100), 1, 200);
        snprintf(key, sizeof(key), "t%d_tasm", t);
        tr2->tarp.steps_mode = (uint8_t)clamp_i(json_get_int(buf, key, 1), 1, 2);
        snprintf(key, sizeof(key), "t%d_tasy", t);
        tr2->tarp_sync = (uint8_t)(json_get_int(buf, key, 1) ? 1 : 0);
        /* LIVE ARP latch (saved since 2026-11-21; a file without it: off).
         * Only the latch flag — no held notes come back, so nothing sounds. */
        snprintf(key, sizeof(key), "t%d_talt", t);
        tr2->tarp_latch = (uint8_t)(json_get_int(buf, key, 0) ? 1 : 0);
        snprintf(key, sizeof(key), "t%d_targ", t);
        tr2->tarp.retrigger = (uint8_t)(json_get_int(buf, key, 0) ? 1 : 0);
        {
            int _i;
            for (_i = 0; _i < 8; _i++) {
                snprintf(key, sizeof(key), "t%d_tasv%d", t, _i);
                /* Absolute velocity 0..127, 255 = Thru (default). */
                {
                    int _lv = json_get_int(buf, key, 255);
                    if (_lv < 0 || _lv > 127) _lv = 255;
                    tr2->tarp.step_vel[_i] = (uint8_t)_lv;
                }
                snprintf(key, sizeof(key), "t%d_tasi%d", t, _i);
                tr2->tarp.step_int[_i] = (int8_t)clamp_i(json_get_int(buf, key, 0), -24, 24);
            }
        }
        snprintf(key, sizeof(key), "t%d_tasll", t);
        tr2->tarp.step_loop_len = (uint8_t)clamp_i(json_get_int(buf, key, 8), 1, 8);
    }
    /* Vel Override — per-track, sparse (missing = 0 = Global) */
    for (t = 0; t < NUM_TRACKS; t++) {
        snprintf(key, sizeof(key), "t%d_tvo", t);
        { int _v = clamp_i(json_get_int(buf, key, 0), 0, 128);
          inst->tracks[t].track_vel_override = (uint8_t)(_v == 128 ? 0 : _v); }
    }
    /* Track transpose — per-track, sparse (missing = 0 = no offset) */
    for (t = 0; t < NUM_TRACKS; t++) {
        snprintf(key, sizeof(key), "t%d_tr", t);
        inst->tracks[t].transpose = (int8_t)clamp_i(json_get_int(buf, key, 0), -24, 24);
    }
    /* Pad-pressure aftertouch automation (melodic clips, sparse per lane slot).
     * Value = "<pitch>|<tick>:<val>;...". Lanes were cleared above. */
    { int _ta, _ca2, _la;
      char _ats[40];
      for (_ta = 0; _ta < NUM_TRACKS; _ta++)
          FOR_LIVE_CLIPS(inst, _ca2) {
              at_auto_t *_ata = NULL;   /* its block is made by the first lane found */
              for (_la = 0; _la < AT_MAX_LANES; _la++) {
                  kb(_ats, "t", _ta, "c", _ca2, "at", _la, NULL);
                  const char *_qp = json_str_at(buf, _ats);
                  if (!_qp) continue;
                  int _pp = 0;
                  while (*_qp >= '0' && *_qp <= '9') _pp = _pp * 10 + (*_qp++ - '0');
                  if (*_qp != '|') continue;
                  _qp++;
                  if (!_ata) _ata = at_w(inst, &inst->tracks[_ta], _ca2);
                  if (!_ata) continue;
                  _ata->pitch[_la] = (uint8_t)clamp_i(_pp, 0, 255);
                  _ata->count[_la] = 0;
                  while (*_qp && *_qp != '"' && _ata->count[_la] < AT_MAX_POINTS) {
                      int _tv = 0, _vv = 0;
                      while (*_qp >= '0' && *_qp <= '9') { if (_tv < 100000000) _tv = _tv * 10 + (*_qp - '0'); _qp++; }   /* saturate, never wrap */
                      if (*_qp != ':') {
                          while (*_qp && *_qp != ';' && *_qp != '"') _qp++;
                          if (*_qp == ';') _qp++;
                          continue;
                      }
                      _qp++;
                      while (*_qp >= '0' && *_qp <= '9') _vv = _vv * 10 + (*_qp++ - '0');
                      if (*_qp == ';') _qp++;
                      uint16_t _idx = _ata->count[_la]++;
                      _ata->ticks[_la][_idx] = (uint32_t)clamp_i(_tv, 0, 0x7FFFFFFF);
                      _ata->vals[_la][_idx]  = (uint8_t)clamp_i(_vv, 0, 127);
                  }
              }
              if (_ata) {   /* its window (written by Unroll) */
                  char _atk[40];
                  snprintf(_atk, sizeof _atk, "t%dc%datw", _ta, _ca2);
                  _ata->loop_len = (uint32_t)clamp_i(json_get_int(buf, _atk, 0), 0, 0x7FFFFFFF);
              }
          }
    }
    /* Per-clip play-effect params (sparse — missing keys default to neutral) */
    for (t = 0; t < NUM_TRACKS; t++) {
        FOR_LIVE_CLIPS(inst, c) {
            clip_pfx_params_t *p2 = &inst->tracks[t].clips[c].pfx_params;
            snprintf(key, sizeof(key), "t%dc%d_nfo",  t, c);
            p2->octave_shift    = clamp_i(json_get_int(buf, key,   0),    -4,  4);
            snprintf(key, sizeof(key), "t%dc%d_nfof", t, c);
            p2->note_offset     = clamp_i(json_get_int(buf, key,   0),   -24, 24);
            snprintf(key, sizeof(key), "t%dc%d_nfg",  t, c);
            p2->gate_time       = clamp_i(json_get_int(buf, key, 100),     0, 400);
            snprintf(key, sizeof(key), "t%dc%d_nfv",  t, c);
            p2->velocity_offset = clamp_i(json_get_int(buf, key,   0),  -127, 127);
            snprintf(key, sizeof(key), "t%dc%d_qnt",  t, c);
            p2->quantize        = clamp_i(json_get_int(buf, key,   0),     0, 100);
            snprintf(key, sizeof(key), "t%dc%d_ho",   t, c);
            p2->octaver         = clamp_i(json_get_int(buf, key,   0),    -4,   4);
            snprintf(key, sizeof(key), "t%dc%d_h1",   t, c);
            p2->harmonize_1     = clamp_i(json_get_int(buf, key,   0),   -24,  24);
            snprintf(key, sizeof(key), "t%dc%d_h2",   t, c);
            p2->harmonize_2     = clamp_i(json_get_int(buf, key,   0),   -24,  24);
            snprintf(key, sizeof(key), "t%dc%d_h3",   t, c);
            p2->harmonize_3     = clamp_i(json_get_int(buf, key,   0),   -24,  24);
            snprintf(key, sizeof(key), "t%dc%d_dt",   t, c);
            p2->delay_time_idx  = clamp_i(json_get_int(buf, key, DEFAULT_DELAY_TIME_IDX), 0, NUM_CLOCK_VALUES - 1);
            snprintf(key, sizeof(key), "t%dc%d_dl",   t, c);
            p2->delay_level     = clamp_i(json_get_int(buf, key,   0),     0, 127);
            snprintf(key, sizeof(key), "t%dc%d_dr",   t, c);
            p2->repeat_times    = clamp_i(json_get_int(buf, key,   0),     0, MAX_REPEATS);
            snprintf(key, sizeof(key), "t%dc%d_dvf",  t, c);
            p2->fb_velocity     = clamp_i(json_get_int(buf, key,   0),  -127, 127);
            snprintf(key, sizeof(key), "t%dc%d_dpf",  t, c);
            p2->fb_note         = clamp_i(json_get_int(buf, key,   0),   -24,  24);
            snprintf(key, sizeof(key), "t%dc%d_dpr",  t, c);
            p2->fb_note_random  = clamp_i(json_get_int(buf, key, 0), 0, 24);
            snprintf(key, sizeof(key), "t%dc%d_dpnm", t, c);
            p2->fb_note_random_mode = clamp_i(json_get_int(buf, key, 2), 0, 2);
            snprintf(key, sizeof(key), "t%dc%d_dgf",  t, c);
            p2->fb_gate_time    = clamp_i(json_get_int(buf, key,   0),     0,  10);
            snprintf(key, sizeof(key), "t%dc%d_dcf",  t, c);
            p2->fb_clock        = clamp_i(json_get_int(buf, key,   0),  -100, 100);
            snprintf(key, sizeof(key), "t%dc%d_drt",  t, c);
            p2->delay_retrig    = clamp_i(json_get_int(buf, key,   1),     0,   1);
            snprintf(key, sizeof(key), "t%dc%d_nfrnd", t, c);
            p2->note_random     = clamp_i(json_get_int(buf, key,   0),     0,  24);
            snprintf(key, sizeof(key), "t%dc%d_nfrnm", t, c);
            p2->note_random_mode = clamp_i(json_get_int(buf, key,  2),     0,   2);
            /* SEQ ARP */
            snprintf(key, sizeof(key), "t%dc%d_arst", t, c);
            p2->seq_arp_style     = clamp_i(json_get_int(buf, key, 0), 0, 9);
            snprintf(key, sizeof(key), "t%dc%d_arrt", t, c);
            p2->seq_arp_rate      = clamp_i(json_get_int(buf, key, ARP_RATE_DEFAULT), 0, 9);
            snprintf(key, sizeof(key), "t%dc%d_aroc", t, c);
            p2->seq_arp_octaves = clamp_i(json_get_int(buf, key, 0), -ARP_MAX_OCTAVES, ARP_MAX_OCTAVES);
            snprintf(key, sizeof(key), "t%dc%d_argt", t, c);
            p2->seq_arp_gate      = clamp_i(json_get_int(buf, key, 100), 1, 200);
            snprintf(key, sizeof(key), "t%dc%d_arsm", t, c);
            p2->seq_arp_steps_mode = clamp_i(json_get_int(buf, key, 1), 1, 2);
            snprintf(key, sizeof(key), "t%dc%d_artg", t, c);
            p2->seq_arp_retrigger = json_get_int(buf, key, 1) ? 1 : 0;
            snprintf(key, sizeof(key), "t%dc%d_arsy", t, c);
            p2->seq_arp_sync = json_get_int(buf, key, 1) ? 1 : 0;
            {
                int _i;
                for (_i = 0; _i < 8; _i++) {
                    kb(key, "t", t, "c", c, "_arsv", _i, NULL);
                    /* Absolute velocity 0..127, 255 = Thru (see tasv). */
                    {
                        int _lv = json_get_int(buf, key, 255);
                        if (_lv < 0 || _lv > 127) _lv = 255;
                        p2->seq_arp_step_vel[_i] = (uint8_t)_lv;
                    }
                    kb(key, "t", t, "c", c, "_arsi", _i, NULL);
                    p2->seq_arp_step_int[_i] = (int8_t)clamp_i(json_get_int(buf, key, 0), -24, 24);
                }
            }
            snprintf(key, sizeof(key), "t%dc%d_arsll", t, c);
            p2->seq_arp_step_loop_len = (uint8_t)clamp_i(json_get_int(buf, key, 8), 1, 8);
            snprintf(key, sizeof(key), "t%dc%d_nlen", t, c);
            p2->note_length_mode = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 8);
            snprintf(key, sizeof(key), "t%dc%d_rxo", t, c);
            p2->rmx_on   = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 1);
            snprintf(key, sizeof(key), "t%dc%d_rxt", t, c);
            p2->rmx_type = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, RMX_TYPES - 1);
            snprintf(key, sizeof(key), "t%dc%d_rxv", t, c);
            p2->rmx_var  = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, RMX_SETTINGS - 1);
            snprintf(key, sizeof(key), "t%dc%d_rxr", t, c);
            p2->rmx_rvel = (uint8_t)clamp_i(json_get_int(buf, key, 1), 0, 1);
            snprintf(key, sizeof(key), "t%dc%d_rxsh", t, c); p2->rmx_shuf = (uint8_t)clamp_i(json_get_int(buf, key, 100), 0, 100);
            snprintf(key, sizeof(key), "t%dc%d_rxre", t, c); p2->rmx_rev  = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 100);
            snprintf(key, sizeof(key), "t%dc%d_rxro", t, c); p2->rmx_roll = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 100);
            snprintf(key, sizeof(key), "t%dc%d_rxbr", t, c); p2->rmx_brk  = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 100);
            snprintf(key, sizeof(key), "t%dc%d_rxpi", t, c); p2->rmx_pit  = (int8_t)clamp_i(json_get_int(buf, key, 0), -24, 24);
            snprintf(key, sizeof(key), "t%dc%d_rxra", t, c); p2->rmx_rate = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 2);
            snprintf(key, sizeof(key), "t%dc%d_rxbd", t, c); p2->rmx_bdep = (uint8_t)clamp_i(json_get_int(buf, key, 100), 0, 100);
            /* v=34 per-step trig conditions (iter/random/ratchet hex blobs) */
            {
                clip_t *_cl = &inst->tracks[t].clips[c];
                char k[24];
                snprintf(k, sizeof(k), "t%dc%d_si", t, c);
                parse_step_hex_arr(buf, k, _cl->step_iter,    _cl->cap, 255);
                sanitize_step_iter_arr(_cl->step_iter, _cl->cap);
                snprintf(k, sizeof(k), "t%dc%d_sr", t, c);
                parse_step_hex_arr(buf, k, _cl->step_random,  _cl->cap, 100);
                snprintf(k, sizeof(k), "t%dc%d_sx", t, c);
                parse_step_hex_arr(buf, k, _cl->step_ratchet, _cl->cap, 4);
                snprintf(k, sizeof(k), "t%dc%d_sxr", t, c);
                parse_step_hex_arr(buf, k, _cl->step_xrev,  _cl->cap, AU_SDIR_REV);   /* a Slicer step's Dir: Slice / Fwd / Rev */
                snprintf(k, sizeof(k), "t%dc%d_sxs", t, c);
                parse_step_hex_arr(buf, k, _cl->step_xsemi, _cl->cap, 255);   /* int8 bits */
                snprintf(k, sizeof(k), "t%dc%d_sxa", t, c);
                parse_step_hex_arr(buf, k, _cl->step_xstart, _cl->cap, 99);
                snprintf(k, sizeof(k), "t%dc%d_sxl", t, c);
                parse_step_hex_arr(buf, k, _cl->step_xlen, _cl->cap, 99);
                /* its notes' own sounds (clip_t.xs) */
                _cl->xs_n = 0;
                snprintf(k, sizeof(k), "t%dc%d_xs", t, c);
                const char *xp = json_str_at(buf, k);
                while (xp && *xp && *xp != '"' && _cl->xs_n < CLIP_XS) {
                    int v[5] = { 0, 0, 0, 0, 0 };
                    for (int q = 0; q < 5 && *xp != ';'; q++) {
                        int sg = 1, a = 0;
                        if (*xp == '-') { sg = -1; xp++; }
                        while (*xp >= '0' && *xp <= '9') a = a * 10 + (*xp++ - '0');
                        v[q] = a * sg;
                        if (*xp == ',') xp++;
                    }
                    if (*xp == ';') xp++; else break;
                    _cl->xs[_cl->xs_n][0] = (uint8_t)clamp_i(v[0], 0, AU_SDIR_REV);
                    _cl->xs[_cl->xs_n][1] = (uint8_t)(int8_t)clamp_i(v[1], -48, 48);
                    _cl->xs[_cl->xs_n][2] = (uint8_t)clamp_i(v[2], 0, 99);
                    _cl->xs[_cl->xs_n][3] = (uint8_t)clamp_i(v[3], 0, 99);
                    _cl->xs[_cl->xs_n][4] = (uint8_t)clamp_i(v[4], 0, 127);
                    _cl->xs_n++;
                }
            }
        }
    }
    /* Drum lane data (v=14 only; v=13 files have no drum keys, loops are no-ops) */
    for (t = 0; t < NUM_TRACKS; t++) {
        drum_lane_notes_default(&inst->tracks[t]);
        if (inst->tracks[t].pad_mode != PAD_MODE_DRUM) continue;
        /* The track's lane notes: `tNlLmn`; a file from before lane notes
         * were per track has only per-clip ones, so each lane takes the
         * ACTIVE clip's (its `_mn` when it has notes, else the note in its
         * `_g`); nothing saved: the default. */
        {
            const int ac = (int)inst->tracks[t].active_clip;
            for (int l = 0; l < DRUM_LANES; l++) {
                char nk[48];
                kb(nk, "t", t, "l", l, "mn", -1, NULL);
                int v = json_get_int(buf, nk, -1);
                if (v < 0) {
                    kb(nk, "t", t, "c", ac, "l", l, "_mn");
                    v = json_get_int(buf, nk, -1);
                }
                if (v < 0) {
                    kb(nk, "t", t, "c", ac, "l", l, "_g");
                    const char *g = json_str_at(buf, nk);
                    if (g) { int gv[4] = { 0, 0, 0, -1 }; drum_parse_ints(g, gv, 4); v = gv[3]; }
                }
                if (v >= 0) inst->tracks[t].drum_lane_note[l] = (uint8_t)clamp_i(v, 0, 127);
            }
        }
        FOR_LIVE_CLIPS(inst, c) {
            int l;
            if (!inst->tracks[t].drum_clips[c]) continue;  /* empty slot — nullable */
            /* The clip's base lane geometry ("len:ls:tps"); absent =
             * the defaults, which is exactly what every older file means. */
            int bl = SEQ_STEPS_DEFAULT, bs = 0, bt = TICKS_PER_STEP;
            {
                char lgk[24];
                kb(lgk, "t", t, "c", c, "", -1, "_lg");
                const char *lg = json_str_at(buf, lgk);
                if (lg) { int v[3] = { bl, bs, bt }; drum_parse_ints(lg, v, 3); bl = v[0]; bs = v[1]; bt = v[2]; }
            }
            for (l = 0; l < DRUM_LANES; l++) {
                drum_clip_t *ldc = inst->tracks[t].drum_clips[c];
                drum_lane_t *dl;
                clip_t *dlc;
                char search[48];
                const char *lane_notes, *lane_geom;
                kb(search, "t", t, "c", c, "l", l, "_n");
                lane_notes = json_str_at(buf, search);
                kb(search, "t", t, "c", c, "l", l, "_g");
                lane_geom = lane_notes ? NULL : json_str_at(buf, search);
                if (!lane_notes && !lane_geom) {
                    /* Nothing else was saved for this lane: it is the base.
                     * A lane still on the shared defaults is given memory only
                     * when the base geometry differs from them. */
                    clip_t g;
                    g.ext = NULL;           /* a fresh clip: its own grid */
                    clip_copy(&g, &dl_r(ldc, l)->clip);
                    drum_lane_set_geom(&g, bl, bs, bt);
                    if (!dl_owned(ldc, l) && g.length == dl_r(ldc, l)->clip.length
                        && g.loop_start == dl_r(ldc, l)->clip.loop_start
                        && g.ticks_per_step == dl_r(ldc, l)->clip.ticks_per_step) continue;
                    dl = dl_w(inst, ldc, l);
                    if (dl) {
                        if (dl->clip.ext) lane_release(inst, dl);   /* a lane left grown by the project before */
                        drum_lane_set_geom(&dl->clip, bl, bs, bt);
                    }
                    continue;
                }
                dl = dl_w(inst, ldc, l);
                if (!dl) continue;              /* out of memory: as drum_clips_alloc */
                dlc = &dl->clip;
                /* A grown lane's size first (absent = 256), as a melodic clip's:
                 * grown here, synchronously, before its length, notes and
                 * conditions are read into it. A song row's lane only where
                 * this track has a region on the row. Refused (the song's
                 * budget): its first 256 steps load, and saving stays off. */
                {
                    kb(search, "t", t, "c", c, "l", l, "_cap");
                    int want = json_get_int(buf, search, SEQ_STEPS);
                    want = want / SEQ_STEPS * SEQ_STEPS;
                    if (want > CLIP_CAP_MAX) want = CLIP_CAP_MAX;
                    if (c >= CLIP_HID0 && !(song_track_rows(&inst->song, t) & (1ull << (c - CLIP_HID0))))
                        want = SEQ_STEPS;
                    if (want <= SEQ_STEPS) { if (dlc->ext) lane_release(inst, dl); }
                    else if (want != (int)dlc->cap) {
                        lane_release(inst, dl);
                        if (!clip_grow(dlc, (uint32_t)want)) {
                            inst->cb_full = 1;
                            if (!inst->load_short) inst->load_short_t = (int8_t)t;
                            inst->load_short = 1;
                            seq8_ilog(inst, "LOAD: a long drum lane did not fit the song's memory; saving stays off");
                        }
                    }
                }
                /* An empty lane (`_g`) carries len:ls:tps:mn:pd:par in one key;
                 * a lane with notes, its sparse per-field keys as always.
                 * (Its note, `mn` / `_mn`, is the track's: read above.) */
                int gv[6] = { bl, bs, bt, DRUM_BASE_NOTE + l, 0, 0 };
                if (lane_geom) drum_parse_ints(lane_geom, gv, 6);
                {
                    int gl = gv[0], gs = gv[1], gt = gv[2];
                    if (!lane_geom) {
                        snprintf(key, sizeof(key), "t%dc%dl%d_len", t, c, l);
                        gl = json_get_int(buf, key, bl);
                        snprintf(key, sizeof(key), "t%dc%dl%d_ls", t, c, l);
                        gs = json_get_int(buf, key, bs);
                        snprintf(key, sizeof(key), "t%dc%dl%d_tps", t, c, l);
                        gt = json_get_int(buf, key, bt);
                    }
                    drum_lane_set_geom(dlc, gl, gs, gt);
                }
                /* Playback direction (v=35); default 0=Forward when sparse-absent. */
                if (!lane_geom) {
                    snprintf(key, sizeof(key), "t%dc%dl%d_pd", t, c, l);
                    gv[4] = json_get_int(buf, key, 0);
                    snprintf(key, sizeof(key), "t%dc%dl%d_par", t, c, l);
                    gv[5] = json_get_int(buf, key, 0);
                }
                dlc->playback_dir = (uint8_t)clamp_i(gv[4], 0, 3);
                dlc->pp_dir_state = initial_pp_dir(dlc->playback_dir);
                dlc->playback_audio_reverse = (uint8_t)clamp_i(gv[5], 0, 1);
                if (lane_notes) {
                    /* Reuse the pointer the presence probe above already found.
                     * The old code re-scanned and then dereferenced WITHOUT a
                     * NULL check, safe only because the probe guaranteed a hit. */
                    const char *p = lane_notes;
                    /* Accept any tick within storage capacity. Notes outside the
                     * loop window are preserved; length bound would drop them. */
                    uint32_t max_tick = (uint32_t)dlc->cap * dlc->ticks_per_step;
                    while (*p && *p != '"') {
                        unsigned long tick_val = 0;
                        while (*p >= '0' && *p <= '9')
                            tick_val = tick_val * 10 + (unsigned long)(*p++ - '0');
                        if (*p != ':') { while (*p && *p != ';' && *p != '"') p++; if (*p==';') p++; continue; }
                        p++;
                        int pitch_val = 0;
                        while (*p >= '0' && *p <= '9') pitch_val = pitch_val*10 + (*p++ - '0');
                        if (*p != ':') { while (*p && *p != ';' && *p != '"') p++; if (*p==';') p++; continue; }
                        p++;
                        int vel_val = 0;
                        while (*p >= '0' && *p <= '9') vel_val = vel_val*10 + (*p++ - '0');
                        if (*p != ':') { while (*p && *p != ';' && *p != '"') p++; if (*p==';') p++; continue; }
                        p++;
                        int gate_val = 0;
                        while (*p >= '0' && *p <= '9') gate_val = gate_val*10 + (*p++ - '0');
                        int strike = 0;
                        if (*p == ':') { p++; while (*p >= '0' && *p <= '9') strike = strike*10 + (*p++ - '0'); }
                        if (*p == ';') p++;
                        if ((uint32_t)tick_val < max_tick) {
                            int gmax_ld = (int)dlc->cap * dlc->ticks_per_step;
                            if (gmax_ld > 65535) gmax_ld = 65535;
                            const int ni = clip_insert_note(dlc, (uint32_t)tick_val,
                                             (uint16_t)clamp_i(gate_val, 1, gmax_ld),
                                             (uint8_t)clamp_i(pitch_val, 0, 127),
                                             (uint8_t)clamp_i(vel_val, 0, 127));
                            if (ni >= 0 && (strike & (FL_PAD_KEY | FL_PAD_OWN)) && strike < 256) dlc->notes[ni].pad[1] = (uint8_t)strike;
                        }
                    }
                }
                /* Per-lane drum pfx params (sparse — missing = default) */
                {
                    drum_pfx_params_t *dp = &dl->pfx_params;
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpg",   t, c, l);
                    dp->gate_time       = clamp_i(json_get_int(buf, key, 100), 0, 400);
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpvo",  t, c, l);
                    dp->velocity_offset = clamp_i(json_get_int(buf, key, 0), -127, 127);
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpq",   t, c, l);
                    dp->quantize        = clamp_i(json_get_int(buf, key, 0), 0, 100);
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpdt",  t, c, l);
                    dp->delay_time_idx  = clamp_i(json_get_int(buf, key, DEFAULT_DRUM_DELAY_TIME_IDX), 0, NUM_CLOCK_VALUES - 1);
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpdl",  t, c, l);
                    /* ⚠ Empty lanes: an empty lane's absent `_dpdl` is the init value
                     * (see the writer); a lane with notes keeps its old default 0. */
                    dp->delay_level     = clamp_i(json_get_int(buf, key,
                                              lane_geom ? drum_lane_init_delay_level() : 0), 0, 127);
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpdr",  t, c, l);
                    dp->repeat_times    = clamp_i(json_get_int(buf, key, 0), 0, MAX_REPEATS);
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpfbv", t, c, l);
                    dp->fb_velocity     = clamp_i(json_get_int(buf, key, 0), -127, 127);
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpfbg", t, c, l);
                    dp->fb_gate_time    = clamp_i(json_get_int(buf, key, 0), 0, 10);
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpfbc", t, c, l);
                    dp->fb_clock        = clamp_i(json_get_int(buf, key, 0), -100, 100);
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpdrt", t, c, l);
                    dp->delay_retrig    = clamp_i(json_get_int(buf, key, 1), 0, 1);
                    snprintf(key, sizeof(key), "t%dc%dl%d_dpnl",  t, c, l);
                    dp->note_length_mode = (uint8_t)clamp_i(json_get_int(buf, key, 0), 0, 8);
                    drum_pfx_apply_params(&inst->tracks[t].drum_lane_pfx[l], dp);
                }
                /* v=34 per-step trig conditions (drum lane) */
                {
                    char k[28];
                    snprintf(k, sizeof(k), "t%dc%dl%d_si", t, c, l);
                    parse_step_hex_arr(buf, k, dlc->step_iter,    dlc->cap, 255);   /* every step: conditions past the lane length are kept */
                    sanitize_step_iter_arr(dlc->step_iter, dlc->cap);
                    snprintf(k, sizeof(k), "t%dc%dl%d_sr", t, c, l);
                    parse_step_hex_arr(buf, k, dlc->step_random,  dlc->cap, 100);
                    snprintf(k, sizeof(k), "t%dc%dl%d_sx", t, c, l);
                    parse_step_hex_arr(buf, k, dlc->step_ratchet, dlc->cap, 4);
                }
            }
        }
    }
    /* Global settings */
    inst->pad_key      = (uint8_t)clamp_i(json_get_int(buf, "key",   9), 0, 11);
    inst->pad_scale    = (uint8_t)clamp_i(json_get_int(buf, "scale", 1), 0, 13);
    /* Conductor role (sparse; default -1 = none). Validate range; out-of-range → none. */
    inst->conductor_track = -1;
    {
        int cndt = json_get_int(buf, "cndt", -1);
        if (cndt >= 0 && cndt < NUM_TRACKS)
            inst->conductor_track = (int8_t)cndt;
    }
    /* Reconcile: conductor_track is authoritative for the role. If pad_mode and
     * cndt disagree (e.g. a file saved by a build that clamped pad_mode to 0..1),
     * force the Conductor track to PAD_MODE_CONDUCT and drop any drum clips that
     * an erroneous Drum load allocated for it. */
    if (inst->conductor_track >= 0) {
        seq8_track_t *_ctr = &inst->tracks[inst->conductor_track];
        if (_ctr->pad_mode != PAD_MODE_CONDUCT) {
            /* Clear-and-keep, NOT free (snapshot may read concurrently —
             * monotonic allocation, see drum_clips_free in seq8.c). */
            if (_ctr->pad_mode == PAD_MODE_DRUM) drum_clips_reset(inst, _ctr);
            /* a file that called it Audio or Slicer asked the loader for
             * samples a Conductor never plays or saves */
            if (pad_mode_sampled(_ctr->pad_mode)) au_track_release(inst, inst->conductor_track);
            _ctr->pad_mode = PAD_MODE_CONDUCT;
        }
        /* Conductor per-clip control banks (sparse; absent keys keep clip_init
         * defaults: resp=1, oct=0, when=0). Validate ranges on load. */
        {
            int t = inst->conductor_track, c, ci;
            FOR_LIVE_CLIPS(inst, c) {
                clip_t *_cl = &_ctr->clips[c];
                char k[24];
                /* responder mask: 8 chars '0'/'1' */
                snprintf(k, sizeof(k), "t%dc%d_crsp", t, c);
                json_get_steps(buf, k, _cl->cond_resp, NUM_TRACKS);
                /* when: 8 chars '0'/'1' */
                snprintf(k, sizeof(k), "t%dc%d_cwhn", t, c);
                json_get_steps(buf, k, _cl->cond_when, NUM_TRACKS);
                /* octave: 8 space-separated signed ints, clamp -4..+4 */
                snprintf(k, sizeof(k), "t%dc%d_coct", t, c);
                {
                    const char *p = json_str_at(buf, k);
                    if (p) {
                        for (ci = 0; ci < NUM_TRACKS && *p && *p != '"'; ci++) {
                            while (*p == ' ') p++;
                            int sign = 1;
                            if (*p == '-') { sign = -1; p++; }
                            int val = 0;
                            while (*p >= '0' && *p <= '9') val = val * 10 + (*p++ - '0');
                            _cl->cond_oct[ci] = (int8_t)clamp_i(val * sign, -4, 4);
                        }
                    }
                }
                /* CdLk lock: single 0/1, default Off. */
                snprintf(k, sizeof(k), "t%dc%d_clk", t, c);
                _cl->cond_lock = json_get_int(buf, k, 0) ? 1 : 0;
            }
        }
    }
    /* A Slicer that a file from before RESPONDER governed it kept off the
     * Conductor (its own switch, cond=0, the default then): off in RESPONDER,
     * so it sounds as it did. Once — the switch is not saved any more. */
    for (t = 0; t < NUM_TRACKS; t++) {
        if (inst->tracks[t].pad_mode == PAD_MODE_SLICER && !inst->au_trk[t].cond_on)
            cond_resp_off_track(inst, t);
        inst->au_trk[t].cond_on = 1;
    }
    inst->xpose_preview_active = 0;  /* transient — never persisted; clear on (re)load */
    inst->launch_quant = (uint8_t)clamp_i(json_get_int(buf, "lq",    0), 0,  5);
    {
        int saved_bpm = json_get_int(buf, "bpm", BPM_DEFAULT);
        if (saved_bpm >= 40 && saved_bpm <= 250) {
            double bpm = (double)saved_bpm;
            int _bl;
            inst->tick_delta = (uint32_t)((double)MOVE_FRAMES_PER_BLOCK * bpm * (double)PPQN);
            for (t = 0; t < NUM_TRACKS; t++) {
                inst->tracks[t].pfx.cached_bpm = bpm;
                for (_bl = 0; _bl < DRUM_LANES; _bl++)
                    inst->tracks[t].drum_lane_pfx[_bl].cached_bpm = bpm;
            }
        }
    }
    inst->scale_aware = (uint8_t)(json_get_int(buf, "saw", 0) != 0);
    inst->inp_quant      = (uint8_t)(json_get_int(buf, "iq", 0) != 0);
    inst->midi_in_channel = (uint8_t)clamp_i(json_get_int(buf, "mic", 0), 0, 16);
    inst->metro_on  = (uint8_t)clamp_i(json_get_int(buf, "metro_on", 1), 0, 3);
    inst->metro_vol = (uint8_t)clamp_i(json_get_int(buf, "metro_vol", 80), 0, 150);
    /* Groove. A project saved before the groove has only _swa/_swr; reading
     * them as the matching swing IS the migration. */
    {
        groove_t *g = &inst->groove;
        int gk = json_get_int(buf, "_gk", -1);
        int ga = json_get_int(buf, "_ga", -1);
        groove_reset(g);
        inst->groove_backup_valid = 0;
        inst->groove_stage_open   = 0;
        {
            /* json_str_value, like every other key: a literal "_gtab":" search
             * missed the table in a file written with a space after the colon
             * (a template's state.json), and the groove came back Off. */
            const char *tp = NULL, *np = NULL;
            if (json_str_value(buf, "_gtab", &tp) && !groove_table_parse(g, tp)) { g->base = 0; g->n_slots = 0; }
            if (json_str_value(buf, "_gn", &np) && groove_has_table(g)) {
                char nm[sizeof(g->name)];
                size_t k = 0;
                for (; *np && *np != '"' && k + 1 < sizeof(nm); np++) nm[k++] = *np;
                nm[k] = '\0';
                groove_set_name(g, nm);
            }
        }
        /* a table kind with no table to go with it has nothing to play */
        if (gk < 0) g->kind = clamp_i(json_get_int(buf, "_swr", 0), 0, 1) ? GROOVE_SWING_8 : GROOVE_SWING_16;
        else if (gk == GROOVE_TABLE && groove_has_table(g)) g->kind = GROOVE_TABLE;
        else        g->kind = (gk == GROOVE_SWING_16 || gk == GROOVE_SWING_8) ? (uint8_t)gk : GROOVE_OFF;
        if (ga < 0) ga = json_get_int(buf, "_swa", 0);
        g->amt = (uint8_t)clamp_i(ga, 0, 100);
        g->timing   = (uint8_t)clamp_i(json_get_int(buf, "_gt", 100), 0, 100);
        g->quantize = (uint8_t)clamp_i(json_get_int(buf, "_gq", 0), 0, 100);
        g->random   = (uint8_t)clamp_i(json_get_int(buf, "_gr", 0), 0, 100);
        g->velocity = (uint8_t)clamp_i(json_get_int(buf, "_gv", 0), 0, 100);
    }
    /* Clock-follow persists, but never auto-drives Move on load: ext_transport_*
     * stay zero (cleared at create), so nothing injects until transport runs.
     * Fall back to the legacy "_csl" key for sets saved during early dev. */
    inst->clock_follow_on = (uint8_t)(!inst->native_mode &&
        (json_get_int(buf, "_cf", 0) || json_get_int(buf, "_csl", 0)) ? 1 : 0);
    /* Clock OUT toggle persists; emission is suppressed while following and never
     * auto-starts on load (gated on transport actually running in render). */
    inst->clock_send_on = (uint8_t)(json_get_int(buf, "_cs", 0) ? 1 : 0);
    /* Automation. Resets the store first, so a project without a "pa" section
     * ends up with no automation rather than inheriting the last project's. */
    pa_parse(inst, buf, n);
    song_pa_parse(inst, buf);     /* after the store: its targets are interned there */
    seq8_load_buf_free(buf);
    /* Build step arrays from loaded notes[] for display/edit compat */
    for (t = 0; t < NUM_TRACKS; t++)
        FOR_LIVE_CLIPS(inst, c)
            clip_build_steps_from_notes(&inst->tracks[t].clips[c]);
    for (t = 0; t < NUM_TRACKS; t++) {
        if (inst->tracks[t].pad_mode != PAD_MODE_DRUM) continue;
        FOR_LIVE_CLIPS(inst, c) {
            int l;
            if (!inst->tracks[t].drum_clips[c]) continue;  /* empty slot — nullable */
            for (l = 0; l < DRUM_LANES; l++) {
                /* an unowned lane has no notes and already reads as built */
                drum_lane_t *bdl = dl_rt(inst->tracks[t].drum_clips[c], l);
                if (bdl) clip_build_steps_from_notes(&bdl->clip);
            }
        }
    }
    /* Sync each track's tr->pfx params from its active clip's pfx_params */
    for (t = 0; t < NUM_TRACKS; t++)
        pfx_sync_from_clip(&inst->tracks[t]);
    seq8_ilog(inst, "SEQ8 state restored from file");
}
