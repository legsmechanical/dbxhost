/* tests/test_song_unique_written.c — a written copy sounds as its region did,
 * and the edits that make one are checked and applied whole:
 *   - Make unique of a linked region that carries on from the one before it
 *     (a split's second half) counts Iter from where the chain was launched,
 *     as the link played it, not from the region's own start.
 *   - Make unique's room check costs a long drum lane as the copy takes it,
 *     so an edit the budget cannot hold is refused up front (FULL), with
 *     nothing built.
 *   - a song-wide clear that crosses a unique region's start trims the region
 *     with its entries: what is left of it stays, as long as its entries. */
#include "song_test_util.h"

static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 40000, 0) >= 0, "the jobs never finished");
}
/* The song played from step 0 to step `end`: its note-ons in song_ons. */
static void take(hx_t *h, uint32_t end) {
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, end * TICKS_PER_STEP);
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note was left hanging");
}

/* ---- (1) Iter through a split link's second half, made unique ---------- */
static void iter_after_split(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    /* a 16-step clip, one note on step 12 playing every other pass (Iter 1:2) */
    song_note(h, 1, 0, 12, 60);
    I->tracks[1].clips[0].length = 16;
    I->tracks[1].clips[0].step_iter[12] = (uint8_t)(2 << 4 | 1);
    HX_ASSERT(sv_link_len(h, 0, 1, 0, 60) == 0, "setup: a link over 60 steps");
    take(h, 60);
    const song_on_t live[] = { { 12 * TICKS_PER_STEP, 60 }, { 44 * TICKS_PER_STEP, 60 } };
    song_expect(live, 2, "the link, played");
    HX_ASSERT(sv_split(h, 20) == 0, "split at 20");
    take(h, 60);
    song_expect(live, 2, "split: the second half carries the clip on");
    HX_ASSERT(sv_unique(h, 20) == 0, "Make unique of the second half");
    {
        song_rb_region_t w;
        HX_ASSERT(song_region_at(h, 20, &w) >= 0 && (w.flags & SONG_SR_UNIQUE) && w.start == 20,
                  "the second half is not unique");
    }
    take(h, 60);
    song_expect(live, 2, "the second half made unique: Iter counted as the link played it");
    hx_destroy(h);
}

/* ---- (6) Make unique's room check costs what the copy takes ------------ */
/* Track 1, linked over `len` steps at 0, from one of these: */
static void long_lane(hx_t *h) {     /* a 1000-point automation lane, cycled over 250 steps */
    song_note(h, 1, 0, 0, 60);
    char v[64];
    for (int k = 0; k < 1000; k++) {
        snprintf(v, sizeof v, "0 cc:21 %d %d", k * 6, (k * 37) % 16000);
        hx_set_param(h, "t1_pa_set", v);
        hx_render(h, 2);                                /* (the lane grows past 512 points as it fills) */
    }
    hx_set_param(h, "t1_pa_loop", "0 cc:21 6000 0 0");
}
static void drum_lanes(hx_t *h) {    /* three drum lanes, each grown in the copy */
    hx_set_param(h, "t1_l5_note_add", "0 100 12");
    hx_set_param(h, "t1_l9_note_add", "24 100 12");
    hx_set_param(h, "t1_l2_note_add", "48 100 12");
}
static void finer_step(hx_t *h) {    /* a clip on half steps: its copy is twice as many steps */
    song_note(h, 1, 0, 0, 60);
    ((seq8_instance_t *)h->inst)->tracks[1].clips[0].ticks_per_step = TICKS_PER_STEP / 2;
}
static void plain_clip(hx_t *h) { song_note(h, 1, 0, 0, 60); }
static hx_t *room_song(void (*setup)(hx_t *), int len) {
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    setup(h);
    HX_ASSERT(sv_link_len(h, 0, 1, 0, len) == 0, "setup: the link");
    return h;
}
static void room_case(const char *what, void (*setup)(hx_t *), int len) {
    char m[200];
    /* what the copy takes, made with room to spare: its clip or drum lanes'
     * blocks and its automation lanes' */
    size_t need;
    {
        hx_t *h = room_song(setup, len);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_ASSERT(sv_unique(h, 0) == 0, "with room: made unique");
        song_rb_entry_t e;
        HX_ASSERT(song_entry_at(h, 1, 0, &e) >= 0 && e.slot < 0, "with room: a copy");
        need = song_slot_cost(I, 1, CLIP_HID0 + e.row);   /* internal: the copy's blocks, as a Session copy costs them */
        snprintf(m, sizeof m, "%s: the copy took no grown storage (%zu)", what, need);
        HX_ASSERT(need > 0, m);
        hx_destroy(h);
    }
    const size_t saved = g_cb_budget;
    /* a byte short: refused at once (FULL), nothing queued, the region as it was */
    {
        hx_t *h = room_song(setup, len);
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + need - 1;
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_unique", "0");
        const song_dg_t d = song_dg(h);
        snprintf(m, sizeof m, "%s: a byte short of %zu: answered %u (err %d), jobs %d — not refused up front",
                 what, need, d.jseq - seq, d.err, (int)song_jobs_busy((seq8_instance_t *)h->inst));
        HX_ASSERT(d.jseq == seq + 1 && d.err == SONG_JOB_FULL && !song_jobs_busy((seq8_instance_t *)h->inst), m);
        song_rb_region_t w;
        HX_ASSERT(song_region_at(h, 0, &w) >= 0 && !(w.flags & SONG_SR_UNIQUE), "refused: the region changed");
        g_cb_budget = saved;
        hx_destroy(h);
    }
    /* exactly enough: made */
    {
        hx_t *h = room_song(setup, len);
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + need;
        const int err = sv_unique(h, 0);
        g_cb_budget = saved;
        song_rb_region_t w;
        snprintf(m, sizeof m, "%s: room for exactly the copy (%zu): err %d", what, need, err);
        HX_ASSERT(err == 0 && song_region_at(h, 0, &w) >= 0 && (w.flags & SONG_SR_UNIQUE), m);
        hx_destroy(h);
    }
}

/* ---- (8) a clear across a unique region's start trims the region before it */
static void clear_into_unique(void) {
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 0, 10, 62);                         /* (a 16-step clip) */
    HX_ASSERT(sv_link(h, 0, 1, 0) == 0 && sv_link(h, 16, 1, 0) == 0, "setup: two links");
    HX_ASSERT(sv_unique(h, 16) == 0, "setup: the second made unique");
    take(h, 32);
    {
        const song_on_t want[] = { { 0, 60 }, { 10 * TICKS_PER_STEP, 62 }, { 16 * TICKS_PER_STEP, 60 }, { 26 * TICKS_PER_STEP, 62 } };
        song_expect(want, 4, "setup, played");
    }
    HX_ASSERT(sv_clr(h, 8, 24) == 0, "the clear across both");
    {
        static song_rb_region_t l[SONG_RB_MAX];
        const int n = song_regions(h, l);
        char m[200];
        snprintf(m, sizeof m, "after the clear: %d regions, [%u +%u) [%u +%u) — want [0 +8) linked, [24 +8) unique",
                 n, n > 0 ? l[0].start : 0, n > 0 ? l[0].len : 0, n > 1 ? l[1].start : 0, n > 1 ? l[1].len : 0);
        HX_ASSERT(n == 2 && l[0].start == 0 && l[0].len == 8 && !(l[0].flags & SONG_SR_UNIQUE)
                  && l[1].start == 24 && l[1].len == 8 && (l[1].flags & SONG_SR_UNIQUE), m);
        song_rb_entry_t e;
        HX_ASSERT(song_entry_at(h, 1, 0, &e) >= 0 && e.len == 8 && e.id == l[0].id, "the first region's entry is not its region's");
        HX_ASSERT(song_entry_at(h, 1, 24, &e) >= 0 && e.len == 8 && e.id == l[1].id, "the second part's entry is not its region's");
    }
    take(h, 32);
    {
        const song_on_t want[] = { { 0, 60 }, { 26 * TICKS_PER_STEP, 62 } };
        song_expect(want, 2, "after the clear, played");
    }
    HX_ASSERT(sv_undo(h) == 0, "undone");
    take(h, 32);
    {
        const song_on_t want[] = { { 0, 60 }, { 10 * TICKS_PER_STEP, 62 }, { 16 * TICKS_PER_STEP, 60 }, { 26 * TICKS_PER_STEP, 62 } };
        song_expect(want, 4, "the clear undone, played");
    }
    hx_destroy(h);
}

int main(void) {
    clear_into_unique();
    iter_after_split();
    room_case("a long automation lane", long_lane, 1024);
    room_case("three drum lanes", drum_lanes, 600);
    room_case("a clip on half steps", finer_step, 300);
    room_case("a half-step copy exactly 256 steps", finer_step, 128);
    room_case("a region exactly 256 steps", plain_clip, 256);
    printf("PASS: written copies sound as their regions did; their edits checked and applied whole\n");
    return 0;
}
