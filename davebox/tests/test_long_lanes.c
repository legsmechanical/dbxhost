/* tests/test_long_lanes.c — automation lanes that grow past 512 points.
 *
 * A lane keeps 512 points in itself. On a long song region it can fill them:
 * the feeder thread sees a lane three quarters full and makes it a block with
 * twice the room (up to PA_POINTS_MAX), which the SPI thread adopts under the
 * writer lock. Checked:
 *   - a lane written to 3,000 points grows as it fills, keeping every point
 *     in order, and plays from its block
 *   - the automation file saves all of them and a load grows the lane to fit;
 *     such a project saves as v38 (2.0.1 would keep 512 points)
 *   - Undo and Redo hold such a lane whole (on Undo blocks the feeder makes)
 *   - a held-step write edits it like any other lane
 *   - copy, cut and row copy of its clip, once their room is asked ahead
 *     (copy_prep): the lane goes with the notes, whole, Undo and Redo each
 *   - freeing the lane gives its block back */
#include "harness.h"

static const pa_entry_t *find(seq8_instance_t *inst, int t, int c, const char *tgt) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && !strcmp(inst->pa_targets[e->target], tgt)) return e;
    }
    return NULL;
}
static char g_buf[1 << 21], g_buf2[1 << 21];
/* (t,c)'s cc:9 points (0: no lane, or an empty one — nothing plays) */
static int pts(seq8_instance_t *inst, int t, int c) {
    const pa_entry_t *e = find(inst, t, c, "cc:9");
    return e ? e->count : 0;
}
/* the lane's value from tick t on: the last point there, a jump pair's
 * second (-1: no point there) */
static int val_at(const pa_entry_t *e, uint32_t t) {
    int v = -1;
    for (int i = 0; e && i < e->count; i++) if (e->points[i].tick == t) v = e->points[i].val;
    return v;
}
static unsigned g_seq;
/* ask ahead, then wait for the answer: 1 ready, -1 refused, 0 never answered */
static int prep(hx_t *h, const char *req) {
    char v[64], want_ok[32], want_no[32];
    snprintf(v, sizeof v, "%u %s", ++g_seq, req);
    hx_set_param(h, "copy_prep", v);
    snprintf(want_ok, sizeof want_ok, "%u 1", g_seq);
    snprintf(want_no, sizeof want_no, "%u -1", g_seq);
    for (int k = 0; k < 400; k++) {
        hx_get_param(h, "copy_ready", v, sizeof v);
        if (!strcmp(v, want_ok)) return 1;
        if (!strcmp(v, want_no)) return -1;
        hx_render(h, 1);
    }
    return 0;
}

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

    /* ---- Undo and Redo hold the whole lane: a clear, then the lane
     *      written since — Undo puts both back ---- */
    hx_set_param(h, "t1_c0_step_7_toggle", "60 100");
    hx_set_param(h, "t1_c0_clear", "1");
    HX_ASSERT(!inst->undo_pa_partial[0] && !inst->undo_pa_long, "the 3,000-point lane is in the Undo step whole");
    hx_set_param(h, "t1_pa_set", "0 cc:9 24 1");      /* the long lane changes after the snapshot */
    HX_ASSERT(val_at(find(inst, 1, 0, "cc:9"), 24) == 1, "control: the lane written since");
    hx_set_param(h, "undo_restore", "1");
    e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(cl->steps[7] && e && e->count == 3000 && val_at(e, 24) == 37 && val_at(e, 2999 * 24) == (2999 * 37) % 16000,
              "Undo: the notes back and the lane as it was, all 3,000 points");
    hx_set_param(h, "redo_restore", "1");
    e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(!cl->steps[7] && e && e->count == 3000 && val_at(e, 24) == 1, "Redo: cleared again, the lane as written since");
    hx_set_param(h, "undo_restore", "1");
    e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(cl->steps[7] && e && e->count == 3000 && val_at(e, 24) == 37, "...and Undo once more");
    hx_render(h, 4);                                  /* the feeder makes the Undo blocks again */
    hx_set_param(h, "t1_c0_step_8_toggle", "60 100");
    hx_set_param(h, "t1_c0_clear", "1");
    HX_ASSERT(!inst->undo_pa_partial[0], "a second edit's Undo holds the lane whole too");
    hx_set_param(h, "undo_restore", "1");
    e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(cl->steps[8] && e && e->count == 3000 && val_at(e, 24) == 37, "...and its Undo puts it back");

    /* ---- export holds the whole lane ---- */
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

    /* ---- a held-step write edits the long lane ---- */
    hx_set_param(h, "t1_c0_length", "16384");
    const int last_before = val_at(find(inst, 1, 0, "cc:9"), 2999 * 24);
    HX_ASSERT(last_before >= 0, "control: a point at step 2,999");
    hx_set_param(h, "t1_pa_hold_write", "0 cc:9 100 100 24 9000 1 0");
    e = find(inst, 1, 0, "cc:9");
    {
        int ok = e && e->count >= 3000;
        for (int i = 1; ok && i < e->count; i++) if (e->points[i].tick < e->points[i - 1].tick) ok = 0;
        HX_ASSERT(ok && val_at(e, 100 * 24) == 9000 && val_at(e, 2999 * 24) == last_before,
                  "held step 100 written on the 3,000-point lane, every other point kept");
    }

    /* ---- a clip with a lane past 512: copied and cut whole once asked ahead ---- */
    {
        clip_t *c0 = &inst->tracks[1].clips[0], *c4 = &inst->tracks[1].clips[4], *c5 = &inst->tracks[1].clips[5];
        HX_ASSERT(clip_release_request(inst, 1, 0), "control: the clip back to 256 steps (the lane stays long)");
        hx_render(h, CB_GRACE_PASSES + 4);
        hx_set_param(h, "t1_c0_step_9_toggle", "60 100");
        HX_ASSERT(!c0->ext && c0->steps[9], "control: a 256-step clip holding a 3,000-point lane");
        const int N = find(inst, 1, 0, "cc:9")->count, VL = val_at(find(inst, 1, 0, "cc:9"), 2999 * 24);
        char v[16] = "";
        hx_get_param(h, "copy_need_1_0_1_0_1_5", v, sizeof v);
        HX_ASSERT(!strcmp(v, "1"), "its copy is asked ahead");
        hx_set_param(h, "clip_copy", "1 0 1 5");
        HX_ASSERT(!c5->steps[9] && !pts(inst, 1, 5), "without its room: refused whole, nothing changed");
        /* copy */
        HX_ASSERT(prep(h, "1 0 1 0 1 5") == 1, "the copy's room is made");
        hx_set_param(h, "clip_copy", "1 0 1 5");
        const pa_entry_t *x = find(inst, 1, 5, "cc:9");
        HX_ASSERT(c5->steps[9] && x && x->count == N && val_at(x, 2999 * 24) == VL
                  && find(inst, 1, 0, "cc:9")->count == N, "copied: the notes and all 3,000 points; the source as it was");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(!c5->steps[9] && !pts(inst, 1, 5), "Undo empties the destination, lane and all");
        hx_set_param(h, "redo_restore", "1");
        x = find(inst, 1, 5, "cc:9");
        HX_ASSERT(c5->steps[9] && x && x->count == N, "Redo copies it again");
        /* cut */
        HX_ASSERT(prep(h, "1 1 1 0 1 4") == 1, "the cut's room is made");
        hx_set_param(h, "clip_cut", "1 0 1 4");
        x = find(inst, 1, 4, "cc:9");
        HX_ASSERT(c4->steps[9] && !c0->steps[9] && x && x->count == N && !pts(inst, 1, 0),
                  "cut: the notes and the whole lane moved");
        hx_set_param(h, "undo_restore", "1");
        x = find(inst, 1, 0, "cc:9");
        HX_ASSERT(c0->steps[9] && !c4->steps[9] && x && x->count == N && val_at(x, 100 * 24) == 9000
                  && !pts(inst, 1, 4), "Undo puts both back where they were, whole");
        hx_set_param(h, "redo_restore", "1");
        x = find(inst, 1, 4, "cc:9");
        HX_ASSERT(c4->steps[9] && x && x->count == N && !pts(inst, 1, 0), "Redo cuts it again");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(find(inst, 1, 0, "cc:9") && find(inst, 1, 0, "cc:9")->count == N, "...and Undo once more");
        /* row copy */
        HX_ASSERT(prep(h, "2 0 0 7") == 1, "the row copy's room is made");
        hx_set_param(h, "row_copy", "0 7");
        x = find(inst, 1, 7, "cc:9");
        HX_ASSERT(inst->tracks[1].clips[7].steps[9] && x && x->count == N, "a row copy carries the lane whole");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(!pts(inst, 1, 7) && find(inst, 1, 0, "cc:9")->count == N, "Undo empties the row again");
        /* refused: the song's memory full */
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 1;
        HX_ASSERT(prep(h, "1 0 1 0 1 6") == -1, "no memory for the lane: copy_ready says -1");
        hx_set_param(h, "copy_cancel", "1");
        g_cb_budget = saved;
        hx_set_param(h, "clip_copy", "1 0 1 6");
        HX_ASSERT(!inst->tracks[1].clips[6].steps[9] && !find(inst, 1, 6, "cc:9"),
                  "...and the copy refused whole, no empty lane left behind");
    }

    /* ---- the file keeps them; a load grows the lane ---- */
    const int saved_n = pts(inst, 1, 0);
    const uint32_t saved_last = find(inst, 1, 0, "cc:9")->points[saved_n - 1].tick;
    HX_ASSERT(saved_n >= 3000, "control: the lane saved holds 3,000 points or more");
    {
        FILE *fp = fmemopen(g_buf, sizeof g_buf, "w");
        pa_serialize(inst, fp);
        fclose(fp);
    }
    {   /* a lane past 512 points: the project saves as v38 (2.0.1 would keep 512) */
        FILE *fp = fmemopen(g_buf2, sizeof g_buf2 - 1, "w");
        seq8_serialize_body(inst, fp, 0);
        const long n = ftell(fp);
        fclose(fp);
        g_buf2[n] = '\0';
        HX_ASSERT(!strncmp(g_buf2, "{\"v\":38,", 8) && ser_v38_missed == 0, "a lane past 512 points did not make the project v38");
    }
    hx_destroy(h);
    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    pa_parse(inst, g_buf, strlen(g_buf));
    e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(e && e->count == saved_n && e->pcap >= (uint32_t)saved_n && e->points[saved_n - 1].tick == saved_last,
              "loaded: every point, the lane grown to fit");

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
    hx_render(h, CB_GRACE_PASSES + 4);               /* the Undo blocks for the long lanes made first */
    const size_t held = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED);
    hx_set_param(h, "t1_pa_clear", "0");
    hx_set_param(h, "t1_pa_remove", "0 cc:9");
    pa_entry_t *ew = (pa_entry_t *)find(inst, 1, 0, "cc:9");
    if (ew) { pa_lock(inst); pa_write_begin(inst); pa_entry_free(inst, ew); pa_write_end(inst); pa_unlock(inst); }
    hx_render(h, CB_GRACE_PASSES + 4);
    HX_ASSERT(__atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) < held, "a freed lane's block is given back");
    {
        int made = 0, left = 0;
        for (int i = 0; i < 2; i++) for (int k = 0; k < LUB_SLOTS; k++) for (int j = 0; j < PA_UNDO_ENTRIES; j++) made += !!inst->lub_blk[i][k][j];
        HX_ASSERT(made, "control: a long lane left (1,5), its Undo blocks made");
        pa_reset_all(inst);                            /* no long lane left at all */
        hx_render(h, CB_GRACE_PASSES + 4);
        for (int i = 0; i < 2; i++) for (int k = 0; k < LUB_SLOTS; k++) for (int j = 0; j < PA_UNDO_ENTRIES; j++) left += !!inst->lub_blk[i][k][j];
        HX_ASSERT(!left, "no long lane left: the lane Undo blocks given back");
    }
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
           "Undo/Redo, a held-step write, copy/cut/row copy whole; freed gives the block back)\n");
    return 0;
}
