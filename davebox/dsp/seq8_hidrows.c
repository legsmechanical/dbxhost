/* seq8_hidrows.c — the hidden rows: one row of clips per possible unique song
 * section, reserved (mapped, not resident) until a song needs it. The feeder
 * keeps two spare rows locked ahead of a claim; the SPI thread inits a row on
 * first use. Also the ring of drum clips the feeder makes for the SPI thread.
 * Included by seq8.c (one compile unit). */

/* ---- Hidden rows: reserved until a song needs them ---- */
#define HID_SPARE_ROWS 2
static void au_clip_defaults(au_clip_t *cl);

static void *hid_map(size_t n) {
    void *m = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    return m == MAP_FAILED ? NULL : m;
}

/* Page-rounded: only Linux accepts an unaligned address. */
static void hid_lock_range(void *p, size_t n) {
    long pg = sysconf(_SC_PAGESIZE);
    uintptr_t a, b;
    if (pg <= 0) pg = 4096;
    a = (uintptr_t)p & ~((uintptr_t)pg - 1);
    b = ((uintptr_t)p + n + (uintptr_t)pg - 1) & ~((uintptr_t)pg - 1);
    (void)mlock((void *)a, b - a);
}

static int hid_storage_init(seq8_instance_t *inst) {
    const size_t cn = sizeof(clip_t) * NUM_TRACKS * CLIP_SLOTS;
    const size_t an = sizeof(au_clip_t) * NUM_TRACKS * CLIP_SLOTS;
    const size_t wn = sizeof(au_clipw_t) * NUM_TRACKS * CLIP_SLOTS;
    int t;
    inst->clip_map = (clip_t *)hid_map(cn);
    inst->au_store = (au_clip_t (*)[CLIP_SLOTS])hid_map(an);
    inst->au_clipw = (au_clipw_t (*)[CLIP_SLOTS])hid_map(wn);
    if (!inst->clip_map || !inst->au_store || !inst->au_clipw) return 0;
    /* Move's mlockall(MCL_FUTURE) has just made all of it resident. */
    munlock(inst->clip_map, cn);    madvise(inst->clip_map, cn, MADV_DONTNEED);
    munlock(inst->au_store, an);    madvise(inst->au_store, an, MADV_DONTNEED);
    munlock(inst->au_clipw, wn);    madvise(inst->au_clipw, wn, MADV_DONTNEED);
    for (t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].clips = inst->clip_map + (size_t)t * CLIP_SLOTS;
        hid_lock_range(inst->tracks[t].clips, sizeof(clip_t) * CLIP_HID0);
        hid_lock_range(inst->au_store[t], sizeof(au_clip_t) * CLIP_HID0);
        hid_lock_range(inst->au_clipw[t], sizeof(au_clipw_t) * CLIP_HID0);
    }
    return 1;
}

static void hid_storage_free(seq8_instance_t *inst) {
    if (inst->clip_map) munmap(inst->clip_map, sizeof(clip_t) * NUM_TRACKS * CLIP_SLOTS);
    if (inst->au_store) munmap(inst->au_store, sizeof(au_clip_t) * NUM_TRACKS * CLIP_SLOTS);
    if (inst->au_clipw) munmap(inst->au_clipw, sizeof(au_clipw_t) * NUM_TRACKS * CLIP_SLOTS);
    inst->clip_map = NULL; inst->au_store = NULL; inst->au_clipw = NULL;
}

/* Any thread: idempotent, so the feeder and the SPI thread may both do it. */
static void hid_row_lock(seq8_instance_t *inst, int h) {
    const int c = CLIP_HID0 + h;
    for (int t = 0; t < NUM_TRACKS; t++) {
        hid_lock_range(&inst->tracks[t].clips[c], sizeof(clip_t));
        hid_lock_range(&inst->au_store[t][c], sizeof(au_clip_t));
        hid_lock_range(&inst->au_clipw[t][c], sizeof(au_clipw_t));
    }
    __atomic_fetch_or(&inst->hid_locked, 1ull << h, __ATOMIC_RELEASE);
}

static inline int hid_row_inited(const seq8_instance_t *inst, int c) {
    return c < CLIP_HID0 || ((inst->hid_inited >> (c - CLIP_HID0)) & 1u);
}

#ifdef SEQ8_TESTING
static unsigned g_hid_self_locks;      /* rows hid_row_ensure had to lock itself (an mlock on its thread) */
static int g_hid_refill_hold;          /* the feeder locks no song rows while set */
#endif

/* SPI thread or a load: row h is in RAM and holds defaults at the very least.
 * On the SPI thread the row is one the feeder has locked already (every
 * caller waits for it: an mlock there is a syscall and page faults); a load
 * may lock it here. */
static void hid_row_ensure(seq8_instance_t *inst, int h) {
    const uint64_t bit = 1ull << h;
    if (inst->hid_inited & bit) return;
    if (!(__atomic_load_n(&inst->hid_locked, __ATOMIC_ACQUIRE) & bit)) {
#ifdef SEQ8_TESTING
        g_hid_self_locks++;
#endif
        hid_row_lock(inst, h);
    }
    for (int t = 0; t < NUM_TRACKS; t++) {
        clip_init(&inst->tracks[t].clips[CLIP_HID0 + h]);
        au_clip_defaults(&inst->au_store[t][CLIP_HID0 + h]);
    }
    inst->hid_inited |= bit;
}

/* Feeder: a song in the project keeps two free rows locked ahead of a claim. */
static void hid_pool_refill(seq8_instance_t *inst) {
    uint64_t locked, owned;
    int spare = 0, h;
    /* drum clips ready for the SPI thread to take (a unique row's, a track
     * made a drum track): kept topped up whether or not there is a song */
    for (;;) {
        uint32_t ph = inst->dc_ring_head;
        drum_clip_t *dc;
        if (ph - __atomic_load_n(&inst->dc_ring_tail, __ATOMIC_ACQUIRE) >= DC_RING) break;
        dc = drum_clip_new();
        if (!dc) break;
        inst->dc_ring[ph % DC_RING] = dc;
        __atomic_store_n(&inst->dc_ring_head, ph + 1, __ATOMIC_RELEASE);
    }
    if (!song_rows_wanted(inst)) return;
#ifdef SEQ8_TESTING
    if (g_hid_refill_hold) return;
#endif
    locked = __atomic_load_n(&inst->hid_locked, __ATOMIC_ACQUIRE);
    owned = song_hid_mask(&inst->song);
    /* rows a job holds (a placement being built, a source kept for a copy)
     * are not spare: counting them as spare starved the jobs of rows */
    owned |= song_rows_held(inst);
    /* a row held for a unique edit's copies before it was locked: locked now */
    for (h = 0; h < SONG_ROWS; h++)
        if (((owned & ~locked) >> h) & 1u) { hid_row_lock(inst, h); locked |= 1ull << h; }
    for (h = 0; h < SONG_ROWS; h++)
        if (((locked & ~owned) >> h) & 1u) spare++;
    for (h = 0; h < SONG_ROWS && spare < HID_SPARE_ROWS; h++) {
        if (((locked | owned) >> h) & 1u) continue;
        hid_row_lock(inst, h);
        spare++;
    }
}

static drum_clip_t *dc_ring_take(seq8_instance_t *inst) {
    uint32_t t = inst->dc_ring_tail;
    drum_clip_t *dc;
    if (t == __atomic_load_n(&inst->dc_ring_head, __ATOMIC_ACQUIRE)) return NULL;
    dc = inst->dc_ring[t % DC_RING];
    __atomic_store_n(&inst->dc_ring_tail, t + 1, __ATOMIC_RELEASE);
    return dc;
}
