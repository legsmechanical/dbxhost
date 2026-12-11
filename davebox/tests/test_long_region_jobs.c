/* tests/test_long_region_jobs.c — song copies that wait for memory.
 *
 * A copy of a long region (a grown clip, a lane past 512 points) — Make
 * unique's, a split's — waits while the feeder grows its destination.
 * Everything around that wait:
 *   - a job slot reused by the ring takes its own row, not the last job's
 *   - a refused growth does not stick to the row: the next copy into it is
 *     asked for again
 *   - a copy waiting on a lane is answered even when a larger lane growth
 *     elsewhere was refused (no queue stuck forever)
 *   - an edit whose copies the song cannot all afford is refused whole, on
 *     every track, and nothing stays promised
 *   - a copy with two long lanes and one free lane entry finishes
 *   - copying lanes across tracks with the parameter table full frees the
 *     destination's names first (as before)
 *   - an unaffordable split says FULL, not "no row"
 *   - a reset, or the region deleted, with a copy in flight lets the row it
 *     took go */
#include "song_test_util.h"

static void fill_lane(hx_t *h, int t, int c, int cc, int from, int n) {
    char k[24], kv[64];
    snprintf(k, sizeof k, "t%d_pa_set", t);
    for (int i = from; i < n; i++) {
        snprintf(kv, sizeof kv, "%d cc:%d %d 100", c, cc, i * 6);
        hx_set_param(h, k, kv);
        if (i % 32 == 31) hx_render(h, 1);
    }
    hx_render(h, 2);
}
static pa_entry_t *lane_of(seq8_instance_t *inst, int t, int c, const char *tgt) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && (!tgt || !strcmp(inst->pa_targets[e->target], tgt))) return e;
    }
    return NULL;
}
/* a grown Session clip on track t (clip 0), 1024 steps, a note at step 900 */
static void long_clip(hx_t *h, int t) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char k[48];
    HX_ASSERT(clip_grow(&inst->tracks[t].clips[0], 1024), "control: grown Session clip");
    snprintf(k, sizeof k, "t%d_c0_length", t); hx_set_param(h, k, "1024");
    snprintf(k, sizeof k, "t%d_c0_step_900_toggle", t); hx_set_param(h, k, "61 100");
}
/* track t's entry at start, its row's clip (NULL: none, or a link) */
static clip_t *entry_clip(hx_t *h, int t, uint32_t start, song_rb_entry_t *e) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    song_rb_entry_t x;
    if (!e) e = &x;
    if (song_entry_at(h, t, start, e) < 0 || e->slot >= 0) return NULL;
    return &inst->tracks[t].clips[CLIP_HID0 + e->row];
}
/* track t's clip 0 linked at 0 for 1024 steps, made unique: a long region */
static void long_region(hx_t *h, int t) {
    long_clip(h, t);
    HX_ASSERT(sv_link(h, 0, t, 0) == 0 && sv_unique(h, 0) == 0, "setup: a long unique region");
    const clip_t *c = entry_clip(h, t, 0, NULL);
    HX_ASSERT(c && c->ext && c->steps[900], "setup: its copy grown, step 900 in it");
}
static int n_entries(hx_t *h, int t) { static song_rb_entry_t l[SONG_RB_MAX]; return song_entries(h, t, l); }

int main(void) {
    /* ---- 1. a reused job slot takes its own row ---- */
    {
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t2_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t2_c1_step_0_toggle", "62 100");
        HX_ASSERT(sv_link(h, 0, 2, 0) == 0 && sv_unique(h, 0) == 0, "setup: a unique region at 0");
        for (int k = 0; k < SONG_JOBS / 2 + 2; k++) {        /* (each Make unique: a build and a swap) */
            HX_ASSERT(sv_link(h, 100, 2, 1) == 0 && sv_unique(h, 100) == 0 && sv_rm(h, 100, 16) == 0, "a region made unique, deleted");
        }
        HX_ASSERT(sv_link(h, 200, 2, 1) == 0 && sv_unique(h, 200) == 0, "the ring wrapped: another");
        song_rb_entry_t a, b;
        const clip_t *ca = entry_clip(h, 2, 0, &a), *cb = entry_clip(h, 2, 200, &b);
        HX_ASSERT(ca && cb && a.row != b.row, "the new region has a row of its own");
        HX_ASSERT(ca->step_notes[0][0] == 60 && cb->step_notes[0][0] == 62, "the first region still holds its own note");
        hx_destroy(h);
    }

    /* ---- 2. a refusal does not stick to the row ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_clip(h, 2);
        HX_ASSERT(sv_link(h, 0, 2, 0) == 0, "setup: linked");
        const size_t saved = g_cb_budget;
        hx_set_param(h, "song_unique", "0");
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 4096;   /* memory goes before the growth */
        song_jobs_wait(h);
        g_cb_budget = saved;
        song_rb_entry_t e;
        { char m[96]; snprintf(m, sizeof m, "control: refused once (err %d)", song_dg(h).err);
          HX_ASSERT(song_entry_at(h, 2, 0, &e) >= 0 && e.slot == 0 && song_dg(h).err == SONG_JOB_FULL, m); }
        HX_ASSERT(sv_unique(h, 0) == SONG_JOB_OK, "memory back: the same Make unique succeeds");
        const clip_t *cl = entry_clip(h, 2, 0, &e);
        HX_ASSERT(cl && cl->ext && cl->steps[900], "...grown, with step 900");
        (void)inst;
        hx_destroy(h);
    }

    /* ---- 3. a copy waiting on a lane is answered despite another lane's refusal ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t3_c0_length", "256");              /* the points inside the clip: a copy is written out over it */
        hx_set_param(h, "t3_c0_step_0_toggle", "60 100");
        fill_lane(h, 3, 0, 9, 0, 600);
        hx_set_param(h, "t3_c1_step_0_toggle", "60 100");
        fill_lane(h, 3, 1, 10, 0, 6000);
        HX_ASSERT(sv_link(h, 0, 3, 0) == 0, "setup: linked");
        const size_t cost = song_slot_cost(inst, 3, 0), saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + cost + 1024;   /* the big lane's doubling does not fit */
        fill_lane(h, 3, 1, 10, 6000, 6200);
        for (int i = 0; i < 10; i++) hx_render(h, 1);
        HX_ASSERT(g_memo_lane.failed, "control: the big lane's growth was refused");
        /* room for the copy (a written-out copy takes more than the clip's
         * own cost), the refusal still remembered */
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 16 * cost;
        HX_ASSERT(g_memo_lane.failed, "control: the refusal still remembered");
        hx_set_param(h, "song_unique", "0");
        for (int i = 0; i < 200; i++) hx_render(h, 1);
        g_cb_budget = saved;
        song_rb_entry_t e;
        HX_ASSERT(!song_jobs_busy(inst) && song_dg(h).err == SONG_JOB_OK && entry_clip(h, 3, 0, &e),
                  "the copy was made, the queue empty");
        const pa_entry_t *d = lane_of(inst, 3, CLIP_HID0 + e.row, "cc:9");
        { char m[96]; snprintf(m, sizeof m, "...with all 600 points (%d)", d ? d->count : -1);
          HX_ASSERT(d && d->count == 601, m); }   /* (and the value at its end) */
        hx_destroy(h);
    }

    /* ---- 4. copies the song cannot all afford: the edit refused whole ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_clip(h, 2);
        long_clip(h, 3);
        HX_ASSERT(sv_link(h, 0, 2, 0) == 0 && sv_link(h, 0, 3, 0) == 0, "setup: one region, two long clips linked");
        const song_uq_plan_t pl = song_uq_p(2, 0, 0, 1024, 0, 0, 2, SONG_UQR_MAIN);   /* (track 2's copy, written out) */
        const size_t one = song_uq_cost(inst, &pl), saved = g_cb_budget;
        HX_ASSERT(one > 0, "control: a long copy costs");
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + one + 4096;   /* room for ONE copy */
        const int err = sv_unique(h, 0);
        g_cb_budget = saved;
        song_rb_entry_t e2, e3;
        HX_ASSERT(err == SONG_JOB_FULL, "FULL");
        HX_ASSERT(song_entry_at(h, 2, 0, &e2) >= 0 && e2.slot == 0 && song_entry_at(h, 3, 0, &e3) >= 0 && e3.slot == 0,
                  "refused on every track: both still linked");
        HX_ASSERT(inst->song.promised == 0, "nothing still promised once the queue is empty");   /* internal: the memory promised to queued copies has no read-back */
        HX_ASSERT(sv_unique(h, 0) == SONG_JOB_OK && entry_clip(h, 2, 0, NULL) && entry_clip(h, 3, 0, NULL), "memory back: both copies");
        hx_destroy(h);
    }

    /* ---- 5. two long lanes, one free entry: the copy ends (no livelock) ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t3_c0_length", "256");
        hx_set_param(h, "t3_c0_step_0_toggle", "60 100");
        fill_lane(h, 3, 0, 9, 0, 600);
        fill_lane(h, 3, 0, 10, 0, 600);
        HX_ASSERT(sv_link(h, 0, 3, 0) == 0, "setup: linked");
        int used = 0;
        for (int i = 0; i < PA_MAX_ENTRIES; i++) used += inst->pa_entries[i].used;
        for (int k = 0; used < PA_MAX_ENTRIES - 1; k++) {   /* a busy project: one entry left */
            char nm[16]; snprintf(nm, sizeof nm, "cc:%d", 20 + k % 40);
            pa_entry_t *e = pa_get(inst, 4 + k / 640, k % 16, pa_target_id(inst, nm));
            if (!e) break;
            if (!e->count) { e->count = 1; e->points[0].tick = 0; e->points[0].val = 1; e->flags |= PA_FLAG_ACTIVE; }
            used = 0; for (int i = 0; i < PA_MAX_ENTRIES; i++) used += inst->pa_entries[i].used;
        }
        HX_ASSERT(used == PA_MAX_ENTRIES - 1, "control: one entry free");
        hx_set_param(h, "song_unique", "0");
        HX_ASSERT(song_jobs_wait_n(h, 400, 0) >= 0, "made, nothing waiting");
        song_rb_entry_t e;
        HX_ASSERT(entry_clip(h, 3, 0, &e), "...a copy of its own");
        const int c = CLIP_HID0 + e.row;
        const pa_entry_t *a = lane_of(inst, 3, c, "cc:9"), *b = lane_of(inst, 3, c, "cc:10");
        { char m[128]; snprintf(m, sizeof m, "the lane that had room copied whole, the other refused with the reason (%d %d full %d)",
                                a ? a->count : -1, b ? b->count : -1, inst->pa_store_full);
          HX_ASSERT(((a && a->count == 601) != (b && b->count == 601)) && inst->pa_store_full == PA_FULL_ENTRIES, m); }
        hx_destroy(h);
    }

    /* ---- 6. lanes across tracks with the parameter table full ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_pa_set", "0 1:synth:cutoff 0 100");
        hx_set_param(h, "t2_pa_set", "0 2:synth:res 0 200");
        for (int k = 0; inst->pa_targets[PA_MAX_TARGETS - 1][0] == 0 && k < PA_MAX_TARGETS; k++) {
            char kv[48]; snprintf(kv, sizeof kv, "%d cc:%d 0 5", k % 16, 30 + k);
            hx_set_param(h, "t5_pa_set", kv);
        }
        int n = 0;
        for (int t = 0; t < PA_MAX_TARGETS; t++) n += inst->pa_targets[t][0] != 0;
        HX_ASSERT(n == PA_MAX_TARGETS, "control: every parameter name taken");
        pa_copy_clip(inst, 1, 0, 2, 0);
        const pa_entry_t *d = lane_of(inst, 2, 0, "2:synth:cutoff");
        HX_ASSERT(d && d->count == 1 && d->points[0].val == 100, "the copy made it: track 3's cutoff lane");
        HX_ASSERT(!lane_of(inst, 2, 0, "2:synth:res"), "...replacing the destination's own lane");
        hx_destroy(h);
    }

    /* ---- 7. an unaffordable split says FULL ---- */
    {
        hx_t *h = hx_create(NULL);
        long_region(h, 2);
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 4096;
        HX_ASSERT(sv_clr(h, 16, 32) == SONG_JOB_FULL, "a clear: FULL");
        HX_ASSERT(sv_ins(h, 16, 16) == SONG_JOB_FULL, "an insert: FULL");
        g_cb_budget = saved;
        song_rb_entry_t e;
        HX_ASSERT(n_entries(h, 2) == 1 && entry_clip(h, 2, 0, &e) && e.len == 1024, "nothing changed");
        hx_destroy(h);
    }

    /* ---- 8. a reset with a copy in flight lets the row it took go ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_clip(h, 2);
        HX_ASSERT(sv_link(h, 0, 2, 0) == 0, "setup: linked");
        hx_set_param(h, "song_unique", "0");
        hx_render(h, 1);                                /* the copy takes a row and asks for growth */
        HX_ASSERT(song_jobs_busy(inst) && inst->song.hold[2], "control: a row held for a waiting copy");   /* internal: the rows a job holds have no read-back */
        const int row = __builtin_ctzll(inst->song.hold[2]);   /* internal: as above */
        hx_set_param(h, "song_clear", "1");
        for (int i = 0; i < 30; i++) hx_render(h, 1);
        HX_ASSERT(!song_jobs_busy(inst) && !inst->song.hold[2] && !inst->tracks[2].clips[CLIP_HID0 + row].ext,   /* internal: as above */
                  "the queue went, and the row holds no block");
        hx_destroy(h);
    }

    /* ---- 9. a held row goes when the copy it waited for is not wanted ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_clip(h, 2);
        HX_ASSERT(sv_link(h, 0, 2, 0) == 0, "setup: linked");
        hx_set_param(h, "song_unique", "0");
        hx_render(h, 1);
        HX_ASSERT(song_jobs_busy(inst) && inst->song.hold[2], "control: a row held for a waiting copy");   /* internal: the rows a job holds have no read-back */
        const int row = __builtin_ctzll(inst->song.hold[2]);   /* internal: as above */
        hx_set_param(h, "song_rm", "-1 0 1024");        /* the region goes before its copy is made */
        song_jobs_wait(h);
        HX_ASSERT(song_dg(h).err == SONG_JOB_MOVED, "Make unique answers: the region moved");
        HX_ASSERT(!n_entries(h, 2), "control: the region gone");
        HX_ASSERT(!inst->song.hold[2] && !inst->tracks[2].clips[CLIP_HID0 + row].ext,   /* internal: as above */
                  "the held row was let go, its block with it");
        hx_destroy(h);
    }

    printf("PASS: long region jobs (ring slot row, refusal not sticky, lane copy answered, refused whole and nothing "
           "promised, two long lanes, full name table, split FULL, reset in flight, region gone in flight)\n");
    return 0;
}
