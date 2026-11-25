/* tests/test_long_region_jobs.c — song copies that wait for memory.
 *
 * A copy of a long region (a grown clip, a lane past 512 points) waits while
 * the feeder grows its destination. Everything around that wait:
 *   - a job slot reused by the ring takes its own row, not the last job's
 *   - a refused growth does not stick to the row: the next copy into it is
 *     asked for again (and a split later gets its right half)
 *   - a copy waiting on a lane is answered even when a larger lane growth
 *     elsewhere was refused (no queue stuck forever)
 *   - deleting the left half of a split while the right half's copy waits
 *     keeps the source until the copy is made
 *   - two edits in one block cannot both pass the budget check
 *   - a copy with two long lanes and one free lane entry finishes
 *   - copying lanes across tracks with the parameter table full frees the
 *     destination's names first (as before)
 *   - a scene the song cannot afford is refused on every track
 *   - an unaffordable split says FULL, not "no row" */
#include "harness.h"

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
static int jobs(const seq8_instance_t *inst) { return (uint8_t)(inst->song.job_head - inst->song.job_tail); }
static const song_rg_t *rg_at(seq8_instance_t *inst, int t, uint32_t start) {
    for (int i = 0; i < inst->song.rg_n[t]; i++) if (inst->song.rg[t][i].start == start) return &inst->song.rg[t][i];
    return NULL;
}
/* a grown region on track t, row `row`, 1024 steps, a note at step 900 */
static void long_region(hx_t *h, seq8_instance_t *inst, int t, int row) {
    char k[48];
    hid_row_ensure(inst, row);
    HX_ASSERT(clip_grow(&inst->tracks[t].clips[CLIP_HID0 + row], 1024), "control: grown");
    snprintf(k, sizeof k, "t%d_c%d_length", t, CLIP_HID0 + row); hx_set_param(h, k, "1024");
    snprintf(k, sizeof k, "t%d_c%d_step_900_toggle", t, CLIP_HID0 + row); hx_set_param(h, k, "61 100");
    inst->song.rg[t][inst->song.rg_n[t]++] = (song_rg_t){ .start = 0, .len = 1024, .row = (uint8_t)row, .loop = 0 };
}

int main(void) {
    /* ---- 1. a reused job slot takes its own row ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t2_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t2_c1_step_0_toggle", "62 100");
        hx_set_param(h, "song_put", "2 0 0 16 1");
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        for (int k = 0; k < SONG_JOBS - 1; k++) {
            hx_set_param(h, "song_put", "2 1 100 16 1");
            for (int i = 0; i < 6; i++) hx_render(h, 1);
        }
        hx_set_param(h, "song_put", "2 1 200 16 1");   /* the ring's slot 0 again */
        for (int i = 0; i < 6; i++) hx_render(h, 1);
        const song_rg_t *a = rg_at(inst, 2, 0), *b = rg_at(inst, 2, 200);
        HX_ASSERT(a && b && a->row != b->row, "the new region has a row of its own");
        HX_ASSERT(inst->tracks[2].clips[CLIP_HID0 + a->row].step_notes[0][0] == 60, "the first region still holds its own note");
        hx_destroy(h);
    }

    /* ---- 2. a refusal does not stick to the row ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_ASSERT(clip_grow(&inst->tracks[2].clips[0], 1024), "control: grown Session clip");
        hx_set_param(h, "t2_c0_length", "1024");
        hx_set_param(h, "t2_c0_step_900_toggle", "61 100");
        const size_t saved = g_cb_budget;
        hx_set_param(h, "song_put", "2 0 0 1024 1");
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 4096;   /* memory goes before the growth */
        for (int i = 0; i < 30; i++) hx_render(h, 1);
        g_cb_budget = saved;
        HX_ASSERT(inst->song.rg_n[2] == 0 && inst->song.job_err == SONG_JOB_FULL, "control: refused once");
        hx_set_param(h, "song_put", "2 0 0 1024 1");
        for (int i = 0; i < 30; i++) hx_render(h, 1);
        HX_ASSERT(inst->song.rg_n[2] == 1 && inst->song.job_err == SONG_JOB_OK, "memory back: the same placement succeeds");
        const clip_t *cl = &inst->tracks[2].clips[CLIP_HID0 + inst->song.rg[2][0].row];
        HX_ASSERT(cl->ext && cl->steps[900], "...grown, with step 900");
        hx_destroy(h);
    }

    /* ---- 3. a copy waiting on a lane is answered despite another lane's refusal ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t3_c0_step_0_toggle", "60 100");
        fill_lane(h, 3, 0, 9, 0, 600);
        hx_set_param(h, "t3_c1_step_0_toggle", "60 100");
        fill_lane(h, 3, 1, 10, 0, 6000);
        const size_t cost = song_slot_cost(inst, 3, 0), saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + cost + 1024;   /* the copy fits; the big lane's doubling does not */
        fill_lane(h, 3, 1, 10, 6000, 6200);
        for (int i = 0; i < 10; i++) hx_render(h, 1);
        HX_ASSERT(g_memo_lane.failed, "control: the big lane's growth was refused");
        hx_set_param(h, "song_put", "3 0 0 16 1");
        for (int i = 0; i < 200; i++) hx_render(h, 1);
        g_cb_budget = saved;
        HX_ASSERT(inst->song.rg_n[3] == 1 && !jobs(inst), "the placement was made, the queue empty");
        const pa_entry_t *d = lane_of(inst, 3, CLIP_HID0 + inst->song.rg[3][0].row, "cc:9");
        HX_ASSERT(d && d->count == 600, "...with all 600 points");
        hx_destroy(h);
    }

    /* ---- 4. the left half deleted while the right half's copy waits ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_region(h, inst, 2, 0);
        for (int i = 0; i < 5; i++) hx_render(h, 1);
        hx_set_param(h, "song_clr", "2 16 32");       /* [0,16) and [32,1024) */
        hx_set_param(h, "song_rgdel", "2 0");         /* the left half, before the copy is made */
        HX_ASSERT(inst->song.rel_after[2] & 1u, "control: the source row is kept for the copy");
        for (int i = 0; i < 40; i++) hx_render(h, 1);
        HX_ASSERT(inst->song.rg_n[2] == 1, "one region left: the right half");
        const clip_t *cl = &inst->tracks[2].clips[CLIP_HID0 + inst->song.rg[2][0].row];
        HX_ASSERT(cl->ext && cl->steps[900] && cl->step_notes[900][0] == 61, "the right half holds step 900");
        HX_ASSERT(!inst->song.rel_after[2] && !(inst->song.hold[2] & 1u) && !inst->tracks[2].clips[CLIP_HID0].ext,
                  "...and the source row was let go once copied");
        hx_destroy(h);
    }

    /* ---- 5. two edits in one block: the second is refused whole ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_region(h, inst, 2, 0);
        long_region(h, inst, 3, 0);
        for (int i = 0; i < 40; i++) hx_render(h, 1);
        const size_t one = song_slot_cost(inst, 2, CLIP_HID0), saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + one + 4096;   /* room for ONE copy */
        hx_set_param(h, "song_clr", "2 16 32");
        hx_set_param(h, "song_clr", "3 16 32");
        HX_ASSERT(inst->song.job_err == SONG_JOB_FULL, "the second says FULL");
        for (int i = 0; i < 60; i++) hx_render(h, 1);
        g_cb_budget = saved;
        HX_ASSERT(inst->song.rg_n[2] == 2 && inst->tracks[2].clips[CLIP_HID0 + rg_at(inst, 2, 32)->row].steps[900],
                  "track 3: split, its right half whole");
        HX_ASSERT(inst->song.rg_n[3] == 1 && inst->song.rg[3][0].len == 1024, "track 4: left as it was");
        HX_ASSERT(inst->song.promised == 0, "nothing still promised once the queue is empty");
        hx_destroy(h);
    }

    /* ---- 6. two long lanes, one free entry: the copy ends (no livelock) ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t3_c0_step_0_toggle", "60 100");
        fill_lane(h, 3, 0, 9, 0, 600);
        fill_lane(h, 3, 0, 10, 0, 600);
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
        hx_set_param(h, "song_put", "3 0 0 16 1");
        for (int i = 0; i < 400; i++) hx_render(h, 1);
        HX_ASSERT(inst->song.rg_n[3] == 1 && !jobs(inst), "placed, nothing waiting");
        const int c = CLIP_HID0 + inst->song.rg[3][0].row;
        const pa_entry_t *a = lane_of(inst, 3, c, "cc:9"), *b = lane_of(inst, 3, c, "cc:10");
        HX_ASSERT(((a && a->count == 600) != (b && b->count == 600)) && inst->pa_store_full == PA_FULL_ENTRIES,
                  "the lane that had room copied whole, the other refused with the reason");
        hx_destroy(h);
    }

    /* ---- 7. lanes across tracks with the parameter table full ---- */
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

    /* ---- 8. a scene the song cannot afford: no track placed ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        HX_ASSERT(clip_grow(&inst->tracks[2].clips[0], 1024), "control: a grown clip in the scene");
        hx_set_param(h, "t2_c0_step_900_toggle", "61 100");
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 4096;
        hx_set_param(h, "song_scene", "0 0 16");
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        g_cb_budget = saved;
        HX_ASSERT(inst->song.job_err == SONG_JOB_FULL && !inst->song.rg_n[1] && !inst->song.rg_n[2],
                  "refused on every track, with the reason");
        hx_destroy(h);
    }

    /* ---- 9. an unaffordable split says FULL ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_region(h, inst, 2, 0);
        for (int i = 0; i < 10; i++) hx_render(h, 1);
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 4096;
        hx_set_param(h, "song_clr", "2 16 32");
        HX_ASSERT(inst->song.job_err == SONG_JOB_FULL, "a clear: FULL");
        hx_set_param(h, "song_ins", "2 16 16");
        HX_ASSERT(inst->song.job_err == SONG_JOB_FULL, "an insert: FULL");
        g_cb_budget = saved;
        HX_ASSERT(inst->song.rg_n[2] == 1 && inst->song.rg[2][0].len == 1024, "nothing changed");
        hx_destroy(h);
    }

    /* ---- 10. a reset with a copy in flight lets the row it took go ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_ASSERT(clip_grow(&inst->tracks[2].clips[0], 1024), "control: grown Session clip");
        hx_set_param(h, "t2_c0_length", "1024");
        hx_set_param(h, "t2_c0_step_900_toggle", "61 100");
        hx_set_param(h, "song_put", "2 0 0 1024 1");
        hx_render(h, 1);                                /* the job takes a row and asks for growth */
        HX_ASSERT(jobs(inst) == 1 && inst->song.hold[2], "control: a row held for a waiting copy");
        const int row = __builtin_ctzll(inst->song.hold[2]);
        hx_set_param(h, "song_clear", "1");
        for (int i = 0; i < 30; i++) hx_render(h, 1);
        HX_ASSERT(!jobs(inst) && !inst->song.hold[2] && !inst->tracks[2].clips[CLIP_HID0 + row].ext,
                  "the queue went, and the row holds no block");
        hx_destroy(h);
    }

    /* ---- 11. a kept row goes when the copy it waited for is cancelled ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_region(h, inst, 2, 0);
        for (int i = 0; i < 5; i++) hx_render(h, 1);
        hx_set_param(h, "song_clr", "2 16 32");
        hx_set_param(h, "song_rgdel", "2 0");          /* the left half: its row kept for the copy */
        hx_set_param(h, "song_rgdel", "2 0");          /* the right half: the copy is not wanted now */
        for (int i = 0; i < 40; i++) hx_render(h, 1);
        HX_ASSERT(!inst->song.rg_n[2] && !jobs(inst), "control: both halves gone");
        HX_ASSERT(!inst->song.hold[2] && !inst->song.rel_after[2] && !inst->tracks[2].clips[CLIP_HID0].ext,
                  "the kept row was let go, its block with it");
        hx_destroy(h);
    }

    /* ---- 12. a split of a half still waiting for its copy ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_region(h, inst, 2, 0);
        for (int i = 0; i < 5; i++) hx_render(h, 1);
        hx_set_param(h, "song_clr", "2 16 32");        /* [32,1024) waits for its copy */
        hx_set_param(h, "song_clr", "2 100 116");      /* ...and is split again before it */
        hx_set_param(h, "song_rgdel", "2 1");          /* the middle piece goes */
        for (int i = 0; i < 60; i++) hx_render(h, 1);
        const song_rg_t *r = rg_at(inst, 2, 116);
        HX_ASSERT(r && inst->tracks[2].clips[CLIP_HID0 + r->row].steps[900], "the last piece holds step 900");
        HX_ASSERT(!inst->song.hold[2] && !inst->song.rel_after[2], "nothing left held");
        hx_destroy(h);
    }

    /* ---- 13. ...and the second split is costed from what it really copies ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_region(h, inst, 2, 0);
        for (int i = 0; i < 40; i++) hx_render(h, 1);
        const size_t one = song_slot_cost(inst, 2, CLIP_HID0), saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + one + 4096;
        hx_set_param(h, "song_clr", "2 16 32");
        hx_set_param(h, "song_clr", "2 100 116");
        HX_ASSERT(inst->song.job_err == SONG_JOB_FULL, "the second split is refused FULL");
        for (int i = 0; i < 60; i++) hx_render(h, 1);
        g_cb_budget = saved;
        const song_rg_t *r = rg_at(inst, 2, 32);
        HX_ASSERT(inst->song.rg_n[2] == 2 && r && r->len == 992 && inst->tracks[2].clips[CLIP_HID0 + r->row].steps[900],
                  "two pieces, the right one whole");
        hx_destroy(h);
    }

    /* ---- 14. a range copy's source deleted while the copy waits ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_region(h, inst, 2, 0);
        for (int i = 0; i < 5; i++) hx_render(h, 1);
        hx_set_param(h, "song_copy", "2 0 1024 2048 0");
        hx_render(h, 1);                               /* the copy has its row and asked for memory */
        hx_set_param(h, "song_rgdel", "2 0");
        for (int i = 0; i < 60; i++) hx_render(h, 1);
        const song_rg_t *r = rg_at(inst, 2, 2048);
        HX_ASSERT(inst->song.rg_n[2] == 1 && r && inst->tracks[2].clips[CLIP_HID0 + r->row].steps[900],
                  "the copy at 2,048 holds step 900");
        HX_ASSERT(!inst->song.hold[2] && !inst->song.rel_after[2] && !inst->tracks[2].clips[CLIP_HID0].ext,
                  "...and the source row went once copied");
        hx_destroy(h);
    }

    /* ---- 15. a full queue whose first placement needs a split drains ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t2_c0_step_0_toggle", "60 100");
        hx_set_param(h, "song_put", "2 0 0 64 1");
        for (int i = 0; i < 10; i++) hx_render(h, 1);
        for (int k = 0; k < SONG_JOBS; k++) hx_set_param(h, "song_put", "2 0 16 16 1");
        HX_ASSERT(jobs(inst) == SONG_JOBS / 2 && inst->song.job_err == SONG_JOB_QUEUE,
                  "each placement keeps a slot for its split: half the queue, the rest refused QUEUE");
        hx_set_param(h, "t3_c0_step_0_toggle", "60 100");
        hx_set_param(h, "song_put", "3 0 0 16 1");          /* refused: the queue is reserved */
        inst->song.rg[3][0] = (song_rg_t){ .start = 0, .len = 16, .row = 0, .loop = 1 };
        inst->song.rg_n[3] = 1;
        hid_row_ensure(inst, 0);
        hx_set_param(h, "song_unroll", "3 0");
        HX_ASSERT(!inst->song.ur.busy && inst->song.job_err == SONG_JOB_QUEUE, "an Unroll does not take a reserved slot");
        for (int i = 0; i < 2000 && jobs(inst); i++) hx_render(h, 1);
        HX_ASSERT(!jobs(inst) && !inst->song.hold[2], "the queue drained, nothing held");
        hx_destroy(h);
    }

    /* ---- 16. rows held for waiting jobs are not counted as spare ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t2_c0_step_0_toggle", "60 100");
        hx_set_param(h, "song_put", "2 0 0 16 1");
        hx_set_param(h, "song_put", "2 0 100 16 1");
        for (int i = 0; i < 30; i++) hx_render(h, 1);
        hx_set_param(h, "song_put", "2 0 300 16 1");
        hx_set_param(h, "song_put", "2 0 400 16 1");
        hx_set_param(h, "song_copy", "2 0 116 1000 0");
        hx_set_param(h, "song_clr", "2 0 116");
        for (int i = 0; i < 3000 && jobs(inst); i++) hx_render(h, 1);
        HX_ASSERT(!jobs(inst) && !inst->song.hold[2] && !inst->song.rel_after[2], "every job ran, nothing held");
        HX_ASSERT(rg_at(inst, 2, 300) && rg_at(inst, 2, 400) && rg_at(inst, 2, 1000) && rg_at(inst, 2, 1100),
                  "...and every placement and copy is there");
        hx_destroy(h);
    }

    /* ---- 17. a copy of a split's right half, once that half is filled, is that half's ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_region(h, inst, 2, 0);
        for (int i = 0; i < 5; i++) hx_render(h, 1);
        hx_set_param(h, "song_clr", "2 16 32");
        hx_set_param(h, "song_copy", "2 32 1024 2048 0");
        for (int i = 0; i < 6 && inst->song.job[inst->song.job_tail % SONG_JOBS].kind == SONG_JOB_FILL; i++) hx_render(h, 1);
        HX_ASSERT(jobs(inst) >= 1, "control: the copy is still waiting");
        const int right = rg_at(inst, 2, 32)->row;
        char k[48];
        hx_set_param(h, "t2_c17_step_5_toggle", "70 100");      /* an edit to the left half */
        snprintf(k, sizeof k, "t2_c%d_step_905_toggle", CLIP_HID0 + right);
        hx_set_param(h, k, "71 100");                           /* ...and one to the right half */
        for (int i = 0; i < 60 && jobs(inst); i++) hx_render(h, 1);
        const song_rg_t *c = rg_at(inst, 2, 2048);
        HX_ASSERT(c, "control: copied");
        const clip_t *cl = &inst->tracks[2].clips[CLIP_HID0 + c->row];
        HX_ASSERT(cl->steps[905] && !cl->steps[5], "the copy has the right half's edit, not the left half's");
        hx_destroy(h);
    }

    /* ---- 18. a range copy of a half still waiting for its copy is costed from the root ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        long_region(h, inst, 2, 0);
        for (int i = 0; i < 40; i++) hx_render(h, 1);
        const size_t one = song_slot_cost(inst, 2, CLIP_HID0), saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + one + 4096;
        hx_set_param(h, "song_clr", "2 16 32");
        hx_set_param(h, "song_copy", "2 32 1024 2048 1");      /* insert: would shift first */
        HX_ASSERT(inst->song.job_err == SONG_JOB_FULL, "refused FULL up front");
        for (int i = 0; i < 60; i++) hx_render(h, 1);
        g_cb_budget = saved;
        HX_ASSERT(inst->song.rg_n[2] == 2 && !rg_at(inst, 2, 2048) && song_length(&inst->song) == 1024,
                  "nothing shifted, nothing placed");
        hx_destroy(h);
    }

    printf("PASS: long region jobs (ring slot row, refusal not sticky, lane copy answered, source kept for a "
           "waiting copy, budget promised, two long lanes, full name table, scene / split FULL, reset in flight, cancelled copy, chained split, range-copy source, full queue, held rows not spare, edit after a fill, rooted copy cost)\n");
    return 0;
}
