/* tests/test_drum_lane_grow.c — a drum lane grows past 256 steps, as a
 * melodic clip does: the SPI thread asks, the feeder makes the block, the SPI
 * thread adopts it. Checked:
 *   - a lane grows, keeps what it held, and is counted against the budget
 *   - every path that resets or recycles a lane lets its block go: a drum
 *     clip reset, a lane reset key, a song row released by Clear Song (the
 *     lane block recycled), a new project (a CLEAR keeps the block, as a melodic clear)
 *   - a lane block re-owned by the same container and lane before the answer
 *     lands does not adopt it (only the lane's generation can tell)
 *   - Session copies sent without their room refuse a grown lane rather than
 *     write one past its storage (with it: test_copy_grown_drum; Make unique
 *     and a split copy it whole, into a lane grown as far): row copy, clip
 *     copy, lane copy; and a several-lane phrase preview puts it back whole
 *   - an answer for a lane let go before it arrived is not adopted (nor by
 *     the next owner of a recycled block)
 *   - an unowned lane is never grown
 *   - the Undo blocks are not committed for a grown lane (drum Undo does not
 *     use them yet), and a lane's pending flag clears with its answer
 *   (converting a track with a grown lane: test_convert_grown,
 *   test_convert_grown_undo) */
#include "song_test_util.h"

static size_t bytes(void) { return __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED); }
/* drum track 2, clip 0, lane 5 owned, a note at step 3 */
static drum_lane_t *setup(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t2_l5_note_add", "72 100 12");   /* makes track 3 a drum track, owns lane 5 */
    drum_clip_t *dc = inst->tracks[2].drum_clips[0];
    HX_ASSERT(dc && dl_owned(dc, 5), "control: lane 5 owned");
    return dc->lane_p[5];
}
/* track 2's Session clip 0 linked at 0 (len steps; 0: the clip's length) and
 * made unique: the hidden clip its copy is in */
static int unique_row(hx_t *h, int len) {
    HX_ASSERT(sv_link_len(h, 0, 2, 0, len) == 0 && sv_unique(h, 0) == 0, "control: linked, made unique");
    song_rb_entry_t e;
    HX_ASSERT(song_entry_at(h, 2, 0, &e) >= 0 && e.slot < 0, "control: a copy of its own");
    return CLIP_HID0 + e.row;
}
static void grow(hx_t *h, int t, int c, int l, uint32_t cap) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_ASSERT(lane_grow_request(inst, t, c, l, cap), "asked");
    hx_render(h, 3);
}

int main(void) {
    /* ---- grows, keeps its note, counted ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        drum_lane_t *dl = setup(h);
        const size_t b0 = bytes();
        grow(h, 2, 0, 5, 1024);
        HX_ASSERT(dl->clip.ext && dl->clip.cap == 1024 && clip_bound_ok(&dl->clip), "lane 5 grew to 1,024 steps");
        HX_ASSERT(dl->clip.note_count == 1 && dl->clip.steps[3], "...keeping its note");
        HX_ASSERT(bytes() > b0, "...counted against the budget");
        /* (converting a track with a grown lane: tests/test_convert_grown.c) */
        for (int i = 0; i < 40; i++) hx_render(h, 1);
        HX_ASSERT(!inst->ub_blk[0][0] && !inst->ub_blk[1][0], "no Undo blocks committed for a grown lane");
        HX_ASSERT(!dl->cb_pending, "the lane's pending flag cleared with its answer");
        /* a step past 256 */
        dl->clip.length = 1024;
        clip_insert_note(&dl->clip, 900u * dl->clip.ticks_per_step, 12, inst->tracks[2].drum_lane_note[5], 100);
        clip_build_steps_from_notes(&dl->clip);
        HX_ASSERT(dl->clip.steps[900], "a note at step 900");
        /* ---- the lane reset key lets the block go; the Undo blocks with it ---- */
        hx_set_param(h, "t2_l5_hard_reset", "1");
        hx_render(h, 40);
        HX_ASSERT(!dl->clip.ext && dl->clip.cap == SEQ_STEPS && clip_bound_ok(&dl->clip), "reset: back on its grid");
        HX_ASSERT(bytes() <= b0, "every byte back");
        /* ...and its Undo, which held the lane grown, is refused whole: never
         * a window past the grid it is back on */
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(!dl->clip.ext && dl->clip.loop_start + dl->clip.length <= dl->clip.cap && !dl->clip.steps[900],
                  "Undo of the reset: refused, the lane inside its grid");
        hx_destroy(h);
    }

    /* ---- each reset path lets the block go ---- */
    /* (a CLEAR keeps a grown block, as a melodic clear does; a RESET lets it go) */
    const char *keys[][2] = { { "t2_c0_drum_reset", "1" }, { "t2_l5_hard_reset", "1" } };
    for (int k = 0; k < 2; k++) {
        hx_t *h = hx_create(NULL);
        drum_lane_t *dl = setup(h);
        grow(h, 2, 0, 5, 512);
        HX_ASSERT(dl->clip.ext, "control: grown");
        hx_set_param(h, keys[k][0], keys[k][1]);
        hx_render(h, 2);
        char m[96]; snprintf(m, sizeof m, "%s: the lane let its block go", keys[k][0]);
        HX_ASSERT(!dl->clip.ext && clip_bound_ok(&dl->clip), m);
        hx_destroy(h);
    }

    /* ---- a new project lets every grown lane go ---- */
    {
        hx_t *h = hx_create(NULL);
        drum_lane_t *dl = setup(h);
        grow(h, 2, 0, 5, 512);
        HX_ASSERT(dl->clip.ext, "control: grown");
        hx_set_param(h, "state_load", "0b0b0b0b-0000-4000-8000-00000000c0de");
        hx_render(h, 2);
        HX_ASSERT(!dl->clip.ext && clip_bound_ok(&dl->clip), "a new project: the lane on its grid");
        hx_destroy(h);
    }

    /* ---- an answer for a lane let go meanwhile is not adopted ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        drum_lane_t *dl = setup(h);
        const size_t b0 = bytes();
        HX_ASSERT(lane_grow_request(inst, 2, 0, 5, 1024), "asked");
        hx_set_param(h, "t2_l5_hard_reset", "1");          /* let go before the answer */
        hx_render(h, 40);
        HX_ASSERT(!dl->clip.ext && bytes() <= b0, "the late block was given back, not adopted");
        hx_destroy(h);
    }

    /* ---- a song row released recycles its lanes: blocks go, no stale adoption ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        setup(h);
        const int c = unique_row(h, 16);
        drum_clip_t *dc = inst->tracks[2].drum_clips[c];
        HX_ASSERT(dc && dl_owned(dc, 5), "control: the region's lane 5 owned");
        drum_lane_t *rl = dc->lane_p[5];
        grow(h, 2, c, 5, 2048);
        HX_ASSERT(rl->clip.ext && rl->clip.cap == 2048, "the region's lane grew");
        HX_ASSERT(lane_grow_request(inst, 2, c, 5, 4096), "a further growth asked for");
        hx_set_param(h, "song_clear", "");           /* the row goes: its lane block back on the free stack */
        HX_ASSERT(!rl->clip.ext, "released: the lane is on its grid");
        hx_set_param(h, "t2_l9_note_add", "0 100 12");   /* a new owner may take the recycled block */
        for (int i = 0; i < 40; i++) hx_render(h, 1);
        drum_clip_t *d0 = inst->tracks[2].drum_clips[0];
        HX_ASSERT(!rl->clip.ext && (!dl_owned(d0, 9) || !d0->lane_p[9]->clip.ext), "the late answer was adopted by nobody");
        hx_destroy(h);
    }

    /* ---- the same lane block re-owned by the same container before the answer ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        setup(h);
        const int c = unique_row(h, 16);
        drum_clip_t *dc = inst->tracks[2].drum_clips[c];
        drum_lane_t *rl = dc->lane_p[5];
        HX_ASSERT(lane_grow_request(inst, 2, c, 5, 1024), "asked");
        song_dc_release(inst, dc);                   /* recycled; the row stays in RAM */
        drum_lane_t *nl = dl_w(inst, dc, 5);         /* re-owned at once: the same block */
        HX_ASSERT(nl == rl, "control: the same block, container and lane");
        for (int i = 0; i < 40; i++) hx_render(h, 1);
        HX_ASSERT(!nl->clip.ext && !nl->cb_pending, "the old answer was not adopted, and nothing waits");
        hx_destroy(h);
    }

    /* ---- an answer that lands while its container is swapped out (as
     *      Flatten's Undo swaps containers) still clears the lane's pending flag ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        drum_lane_t *dl = setup(h);
        drum_clip_t *mine = inst->tracks[2].drum_clips[0], *other = inst->tracks[2].drum_clips[1];
        HX_ASSERT(lane_grow_request(inst, 2, 0, 5, 512) && dl->cb_pending, "control: asked, pending");
        inst->tracks[2].drum_clips[0] = other;       /* swapped out while the answer comes */
        hx_render(h, 3);
        inst->tracks[2].drum_clips[0] = mine;
        hx_render(h, 2);
        HX_ASSERT(!dl->clip.ext && !dl->cb_pending, "not adopted, and not left waiting");
        hx_destroy(h);
    }

    /* ---- copies refuse a grown lane ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        drum_lane_t *dl = setup(h);
        grow(h, 2, 0, 5, 1024);
        dl->clip.length = 1024;
        hx_set_param(h, "t2_l7_note_add", "0 100 12");
        drum_clip_t *dc0 = inst->tracks[2].drum_clips[0];
        hx_set_param(h, "t2_l5_copy_to", "7");
        HX_ASSERT(dc0->lane_p[7]->clip.length <= dc0->lane_p[7]->clip.cap, "lane copy: refused, lane 8 as it was");
        hx_set_param(h, "row_copy", "0 1");
        const drum_clip_t *dc1 = inst->tracks[2].drum_clips[1];
        HX_ASSERT(!dc1 || !dl_owned(dc1, 5) || dc1->lane_p[5]->clip.length <= dc1->lane_p[5]->clip.cap, "row copy: refused");
        hx_set_param(h, "drum_clip_copy", "2 0 2 2");
        const drum_clip_t *dc2 = inst->tracks[2].drum_clips[2];
        HX_ASSERT(!dc2 || !dl_owned(dc2, 5) || dc2->lane_p[5]->clip.length <= dc2->lane_p[5]->clip.cap, "clip copy: refused");
        clip_insert_note(&dl->clip, 900u * dl->clip.ticks_per_step, 12, inst->tracks[2].drum_lane_note[5], 100);
        clip_build_steps_from_notes(&dl->clip);
        {   /* Make unique copies it whole, into a lane grown as far */
            const int c = unique_row(h, 1024);
            const clip_t *rl = &inst->tracks[2].drum_clips[c]->lane_p[5]->clip;
            /* (a written-out copy's block is as the unroll engine sizes it: at least the lane's) */
            HX_ASSERT(rl->ext && rl->cap >= 1024 && rl->length == 1024 && rl->steps[900] && rl->note_count == dl->clip.note_count,
                      "Make unique: its lane grown as far, step 900 and every note copied");
        }
        {   /* ...and refused whole, before anything changes, when the song's
             * memory cannot hold its lane */
            HX_ASSERT(sv_link_len(h, 1024, 2, 0, 1024) == 0, "control: linked again at 1,024");
            const size_t saved = g_cb_budget;
            g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 4096;
            const int err = sv_unique(h, 1024);
            g_cb_budget = saved;
            song_rb_entry_t e;
            HX_ASSERT(err == SONG_JOB_FULL && song_entry_at(h, 2, 1024, &e) >= 0 && e.slot == 0,
                      "a second Make unique the memory cannot hold: refused, still linked");
        }

        HX_ASSERT(dl->clip.ext && dl->clip.cap == 1024 && dl->clip.length == 1024, "the grown lane itself untouched");
        /* ---- a several-lane phrase preview puts it back whole ---- */
        hx_set_param(h, "t2_audclip", "0 16 -2|L5;a 0 100 12");
        hx_set_param(h, "t2_audclip", "off");
        HX_ASSERT(dl->clip.ext && dl->clip.length == 1024 && dl->clip.note_count >= 1, "phrase preview: the lane back whole");
        hx_destroy(h);
    }

    /* ---- a unique region whose lane is grown: a split copies it into the half that plays it ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        drum_lane_t *dl = setup(h);
        grow(h, 2, 0, 5, 512);
        HX_ASSERT(dl->clip.ext, "control: the Session lane grown");
        dl->clip.length = 512;
        clip_insert_note(&dl->clip, 400u * dl->clip.ticks_per_step, 12, inst->tracks[2].drum_lane_note[5], 100);
        clip_build_steps_from_notes(&dl->clip);
        const int c = unique_row(h, 512);
        HX_ASSERT(inst->tracks[2].drum_clips[c]->lane_p[5]->clip.ext, "control: the region's lane grown");
        HX_ASSERT(sv_clr(h, 16, 32) == SONG_JOB_OK, "the split is made");
        /* each half written out from its own start: step 400 at 368 in [32,512) */
        song_rb_entry_t l[SONG_RB_MAX], right;
        HX_ASSERT(song_entries(h, 2, l) == 2 && song_entry_at(h, 2, 32, &right) >= 0 && right.slot < 0, "two halves");
        const clip_t *hl = &inst->tracks[2].drum_clips[CLIP_HID0 + right.row]->lane_p[5]->clip;
        HX_ASSERT(hl->ext && hl->cap == 512 && hl->steps[368] && hl->length == 480, "...the right half's lane grown, step 400 in it");
        hx_destroy(h);
    }

    /* ---- a split whose copy the song's memory refuses partway (a Session lane
     * grew meanwhile): the lanes already grown for the half are let go ---- */
    /* (what the split needs is measured first, the same split left to finish:
     * memory is counted in whole pages, 16 KB on a Mac and 4 KB on the Move) */
    size_t need = 0;
    for (int pass = 0; pass < 2; pass++) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        setup(h);
        hx_set_param(h, "t2_l6_note_add", "0 100 12");
        grow(h, 2, 0, 5, 1024);
        grow(h, 2, 0, 6, 1024);
        inst->tracks[2].drum_clips[0]->lane_p[5]->clip.length = 1024;
        inst->tracks[2].drum_clips[0]->lane_p[6]->clip.length = 1024;
        hx_set_param(h, "t2_l7_note_add", "72 100 12");
        const int c = unique_row(h, 1024);
        const size_t saved = g_cb_budget, b0 = bytes();
        if (!pass) {
            hx_set_param(h, "song_clr", "-1 256 512");
            HX_ASSERT(song_jobs_busy(inst), "control: the split accepted, nothing in its way");
            for (int i = 0; i < 4000 && song_jobs_busy(inst); i++) {
                hx_render(h, 1);
                if (bytes() > b0 + need) need = bytes() - b0;
            }
            HX_ASSERT(!song_jobs_busy(inst) && song_dg(h).err == 0 && need, "control: the split goes through, its memory measured");
            hx_destroy(h);
            continue;
        }
        g_cb_budget = b0 + need + 8192;
        hx_set_param(h, "song_clr", "-1 256 512");
        HX_ASSERT(song_jobs_busy(inst), "control: the split accepted, its copies under way");
        HX_ASSERT(lane_grow_request(inst, 2, 0, 7, 1024), "control: a Session lane grows in the same block");
        song_jobs_wait(h);
        g_cb_budget = saved;
        { char m[64]; snprintf(m, sizeof m, "control: the split's copies refused (err %d)", song_dg(h).err);
          HX_ASSERT(song_dg(h).err == SONG_JOB_FULL, m); }
        song_rb_entry_t l[SONG_RB_MAX], e;
        HX_ASSERT(song_entries(h, 2, l) == 1 && song_entry_at(h, 2, 0, &e) >= 0 && CLIP_HID0 + e.row == c && e.len == 1024,
                  "refused whole: the region as it was");
        int grown = 0;
        for (int r = 0; r < SONG_ROWS; r++) {
            const drum_clip_t *rd = inst->tracks[2].drum_clips[CLIP_HID0 + r];
            if (CLIP_HID0 + r == c || !rd) continue;
            for (int k = 0; k < DRUM_LANES; k++) grown += dl_owned(rd, k) && rd->lane_p[k]->clip.ext;
        }
        HX_ASSERT(!grown && !inst->song.hold[2], "the refused halves hold no grown lane, no row held");   /* internal: the rows a job holds have no read-back */
        hx_destroy(h);
    }

    /* ---- a copy refused while another lane's growth is still on its way: that
     * answer is not adopted (the lane let go too) ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        seq8_track_t *tr = &inst->tracks[2];
        hx_set_param(h, "t2_l1_note_add", "0 100 6");
        hx_set_param(h, "t2_l3_note_add", "24 100 6");
        grow(h, 2, 0, 1, 512);
        grow(h, 2, 0, 3, 512);
        const int c = unique_row(h, 32), hrow = c - CLIP_HID0;
        lane_release(inst, tr->drum_clips[c]->lane_p[1]);       /* the half as a split leaves it, to copy into again */
        lane_release(inst, tr->drum_clips[c]->lane_p[3]);
        hx_render(h, 20);
        HX_ASSERT(song_copy_slot(inst, 2, 0, hrow) == 0, "control: the copy waits for both lanes");
        drum_clip_t *d = tr->drum_clips[c];
        HX_ASSERT(d->lane_p[1]->cb_pending && d->lane_p[3]->cb_pending, "control: both asked");
        d->lane_p[1]->cb_refused = 1; d->lane_p[1]->cb_pending = 0;   /* lane 1's answer: refused */
        HX_ASSERT(song_copy_slot(inst, 2, 0, hrow) == -1, "control: refused");
        hx_render(h, 20);
        HX_ASSERT(!d->lane_p[3]->clip.ext && !d->lane_p[3]->cb_pending, "lane 3's late answer is not adopted");
        hx_destroy(h);
    }

    /* ---- an unowned lane is never grown ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        setup(h);
        HX_ASSERT(!lane_grow_request(inst, 2, 0, 6, 512), "lane 6 is not owned: refused");
        hx_destroy(h);
    }

    printf("PASS: drum lane grow (grows and keeps, counted, no Undo blocks; every reset and recycle lets "
           "go; a late or re-owned answer is not adopted; copies refuse without their room; a preview puts it back; unowned lanes refused)\n");
    return 0;
}
