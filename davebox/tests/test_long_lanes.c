/* tests/test_long_lanes.c — automation lanes that grow past 512 points.
 *
 * A lane keeps 512 points in itself. On a long song region it can fill them:
 * the feeder thread sees a lane three quarters full and makes it a block with
 * twice the room (up to PA_POINTS_MAX), which the SPI thread adopts under the
 * writer lock. Checked:
 *   - a lane written to 3,000 points grows as it fills, keeping every point
 *     in order, and plays from its block
 *   - the automation file saves all of them and a load grows the lane to fit
 *   - Undo holds 512 points per lane: an edit to a lane past that is not
 *     snapshot (the step is refused whole, not half restored)
 *   - freeing the lane gives its block back */
#include "harness.h"

static const pa_entry_t *find(seq8_instance_t *inst, int t, int c, const char *tgt) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && !strcmp(inst->pa_targets[e->target], tgt)) return e;
    }
    return NULL;
}
static char g_buf[1 << 21];

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    clip_t *cl = &inst->tracks[1].clips[0];
    HX_ASSERT(clip_grow(cl, 16384), "a long clip");
    hx_set_param(h, "t1_c0_length", "16384");
    const size_t base = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED);

    /* ---- write 3,000 points, letting the feeder run between batches ---- */
    char kv[64];
    for (int k = 0; k < 3000; k++) {
        snprintf(kv, sizeof kv, "0 cc:9 %d %d", k * 24, (k * 37) % 16000);
        hx_set_param(h, "t1_pa_set", kv);
        if (k % 64 == 63) hx_render(h, 1);
    }
    hx_render(h, 2);
    const pa_entry_t *e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(e && e->count == 3000, "every one of 3,000 points is held");
    HX_ASSERT(e->pblk && e->pcap >= 3000 && e->points != e->pts_inl, "the lane grew onto its own block");
    int sorted = 1;
    for (int i = 1; i < e->count; i++) if (e->points[i].tick <= e->points[i - 1].tick) sorted = 0;
    HX_ASSERT(sorted && e->points[2999].tick == 2999 * 24 && e->points[2999].val == (2999 * 37) % 16000,
              "in order, the last at tick 71,976");
    HX_ASSERT(__atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) > base, "its block is counted against the budget");

    /* ---- it plays from the block ---- */
    {
        uint16_t v = 0;
        HX_ASSERT(pa_eval_from(e, 2500 * 24, 0, 16384 * 24, 1, &v) && v == (2500 * 37) % 16000,
                  "the value at point 2,500 reads from the block");
    }

    /* ---- Undo holds 512 points per lane. A clear that wrote no automation:
     *      the notes come back, the long lane (untouched) stays as it is ---- */
    hx_set_param(h, "t1_c0_step_7_toggle", "60 100");
    hx_set_param(h, "t1_c0_clear", "1");
    HX_ASSERT(inst->undo_pa_partial[0] && inst->undo_pa_long, "the automation snapshot of a 3,000-point lane is partial");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(cl->steps[7] && e->count == 3000, "no automation written since: the notes came back, the lane as it was");
    /* ...but once automation has been written since, the step is refused whole */
    hx_set_param(h, "t1_c0_step_8_toggle", "60 100");
    hx_set_param(h, "t1_c0_clear", "1");
    hx_set_param(h, "t1_pa_set", "0 cc:9 24 1");      /* the long lane changes after the snapshot */

    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!cl->steps[8] && !strcmp(inst->last_restore_info, "none"), "automation written since: refused whole, not notes alone");

    /* ---- export holds the whole lane ---- */
    hx_set_param(h, "t1_c0_length", "16384");        /* the clear put the loop back to 16 steps */
    {
        static pa_point_t xp[2 * PA_POINTS_MAX + 2];
        int xn = pa_export_points(&inst->tracks[1], e, 1, xp, 2 * PA_POINTS_MAX + 2);
        if (getenv("LL_DUMP")) printf("xn=%d last=%u count=%d len=%d steps7=%d\n", xn, xn ? xp[xn-1].tick : 0, e->count, cl->length, cl->steps[7]);
        HX_ASSERT(xn >= 3000 && xp[xn - 1].tick >= 2999 * 24, "export writes all 3,000 points");
    }

    /* ---- a rotate of a long lane keeps it sorted (merge sort) ---- */
    {
        pa_entry_t *ew = (pa_entry_t *)e;
        pa_link_op_t op; memset(&op, 0, sizeof op);
        op.op = PA_LINK_ROTATE; op.d = 24 * 100; op.base = 0; op.w = 3000 * 24;
        pa_lock(inst); pa_write_begin(inst);
        HX_ASSERT(pa_link_entry(ew, &op, 1), "rotated");
        pa_write_end(inst); pa_unlock(inst);
        int ok = ew->count == 3000;
        for (int i = 1; i < ew->count; i++) if (ew->points[i].tick < ew->points[i - 1].tick) ok = 0;
        HX_ASSERT(ok && ew->points[0].tick == 0 && ew->points[0].val == (2900 * 37) % 16000,
                  "3,000 points rotated by 100 steps, in order");
    }

    /* ---- a clip with a lane past 512 is not cut or copied (the lane would be lost) ---- */
    {
        hx_set_param(h, "t1_c1_step_0_toggle", "60 100");
        static pa_entry_t keep; memset(&keep, 0, sizeof keep);
        HX_ASSERT(clip_release_request(inst, 1, 0), "control: the clip back to 256 steps (the lane stays long)");
        hx_set_param(h, "t1_c0_step_9_toggle", "60 100");
        hx_set_param(h, "clip_cut", "1 0 1 4");
        HX_ASSERT(inst->tracks[1].clips[0].steps[9] && !inst->tracks[1].clips[4].steps[9],
                  "the cut is refused whole: the notes stay with their automation");
        hx_set_param(h, "clip_copy", "1 0 1 5");
        const pa_entry_t *src = find(inst, 1, 0, "cc:9");
        HX_ASSERT(src && src->count == 3000 && !find(inst, 1, 4, "cc:9") && !find(inst, 1, 5, "cc:9"),
                  "cut and copy refused: the 3,000-point lane stays where it is");
    }

    /* ---- the file keeps them; a load grows the lane ---- */
    {
        FILE *fp = fmemopen(g_buf, sizeof g_buf, "w");
        pa_serialize(inst, fp);
        fclose(fp);
    }
    hx_destroy(h);
    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    pa_parse(inst, g_buf, strlen(g_buf));
    e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(e && e->count == 3000 && e->pcap >= 3000 && e->points[2999].tick == 2999 * 24,
              "loaded: all 3,000 points, the lane grown to fit");

    /* ---- a wiped lane never has a null points pointer (the save worker reads without the lock) ---- */
    pa_reset_all(inst);
    {
        int null_pts = 0;
        for (int i = 0; i < PA_MAX_ENTRIES; i++) if (!inst->pa_entries[i].points) null_pts++;
        HX_ASSERT(!null_pts, "after a reset every lane points at its own storage");
    }
    pa_parse(inst, g_buf, strlen(g_buf));
    e = find(inst, 1, 0, "cc:9");

    /* ---- freed, its block goes back ---- */
    const size_t held = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED);
    hx_set_param(h, "t1_pa_clear", "0");
    hx_set_param(h, "t1_pa_remove", "0 cc:9");
    pa_entry_t *ew = (pa_entry_t *)find(inst, 1, 0, "cc:9");
    if (ew) { pa_lock(inst); pa_write_begin(inst); pa_entry_free(inst, ew); pa_write_end(inst); pa_unlock(inst); }
    hx_render(h, 2);
    HX_ASSERT(__atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) < held, "a freed lane's block is given back");
    hx_destroy(h);

    /* ---- a load the budget cannot hold: cut, says so, saving off ---- */
    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    {
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 1;
        pa_parse(inst, g_buf, strlen(g_buf));
        g_cb_budget = saved;
        e = find(inst, 1, 0, "cc:9");
        HX_ASSERT(e && e->count == PA_ENTRY_POINTS && inst->cb_full && inst->load_short && !inst->awaiting_select,
                  "the lane loaded cut to 512, the song says it is full, saving stays off");
        char v[16] = "";
        hx_get_param(h, "load_short_t", v, sizeof v);
        HX_ASSERT(!strcmp(v, "1"), "the load names the track whose lane it cut (index 1)");
    }
    /* ---- ...and the feeder does not retry every pass while nothing is freed ---- */
    {
        pa_entry_t *ew = (pa_entry_t *)e;
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 1;
        hx_render(h, 1);
        const uint32_t answers = inst->pg_done_head;
        hx_render(h, 200);
        HX_ASSERT(inst->pg_done_head - answers <= 1 && ew->pcap == PA_ENTRY_POINTS,
                  "a refused growth is not retried 200 times");
        g_cb_budget = saved;
    }
    hx_destroy(h);
    printf("PASS: long lanes (3,000 points: grown by the feeder, in order, played; saved and loaded; "
           "Undo refuses past 512; freed gives the block back)\n");
    return 0;
}
