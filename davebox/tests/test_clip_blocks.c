/* tests/test_clip_blocks.c — a grown clip's block, made off the audio thread.
 *
 * The SPI (audio) thread never allocates. To grow a clip it asks
 * (clip_grow_request); the feeder thread reserves or commits the block
 * (cb_service); the SPI thread adopts the answer at its next block
 * (clip_grow_apply). Checked here:
 *   - nothing changes until the answer is taken, then the clip is grown with
 *     its content kept and its arrays on the block
 *   - growing again commits more of the same block: the arrays do not move,
 *     the old steps keep their content, the new ones are empty steps
 *   - the song's budget: growth past it is refused and says so (cb_full),
 *     and what is committed never passes it
 *   - letting go: the clip is back on its grid at once, the block freed by
 *     the feeder after, and the committed total goes back down
 *   - deleting a song row gives a grown region's block back
 *   - with the real feeder thread running, a request is answered */
#include "harness.h"

static seq8_instance_t *g_inst_now;
/* committed by clips: the total less the Undo / Redo blocks, which the feeder
 * keeps for the largest grown clip and does not give back while it runs */
static size_t committed(void) {
    size_t n = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED);
    for (int i = 0; g_inst_now && i < 2; i++)
        for (int k = 0; k < UNDO_MAX_CLIPS; k++) if (g_inst_now->ub_blk[i][k]) n -= ((cb_hdr_t *)g_inst_now->ub_blk[i][k])->bytes;
    return n;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    g_inst_now = inst;
    clip_t *cl = &inst->tracks[1].clips[0];
    const size_t base = committed();

    /* ---- ask, then take the answer ---- */
    hx_set_param(h, "t1_c0_step_5_toggle", "60 100");
    HX_ASSERT(clip_grow_request(inst, 1, 0, 1024), "the request is taken");
    HX_ASSERT(!cl->ext && cl->cap == SEQ_STEPS, "nothing changes before the answer");
    hx_render(h, 1);                              /* the feeder runs inline in tests, then the apply */
    HX_ASSERT(cl->ext && cl->cap == 1024 && clip_bound_ok(cl), "grown to 1,024 steps on its block");
    HX_ASSERT(cl->steps[5] && cl->step_notes[5][0] == 60 && cl->note_count == 1, "its content came across");
    HX_ASSERT(!cl->steps[900] && cl->step_vel[900] == SEQ_VEL && cl->step_gate[1023] == GATE_TICKS,
              "the new steps are empty steps");
    HX_ASSERT(committed() > base, "memory was committed for it");
    HX_ASSERT(g_cb_pg >= 4096 && g_cb_off[CB_N] % g_cb_pg == 0, "laid out in whole pages of this machine");

    /* ---- sizes that are not growth are refused ---- */
    HX_ASSERT(!clip_grow_request(inst, 1, 1, 0) && !clip_grow_request(inst, 1, 1, SEQ_STEPS)
              && !clip_grow_request(inst, 1, 1, 300), "a request for 0, 256 or a part block is refused");

    /* ---- two requests before the first is taken: the larger stands ---- */
    {
        clip_t *y = &inst->tracks[5].clips[4];
        HX_ASSERT(clip_grow_request(inst, 5, 4, 512) && clip_grow_request(inst, 5, 4, 1024), "two requests");
        hx_render(h, 3);
        HX_ASSERT(y->ext && y->cap == 1024 && clip_bound_ok(y), "the second request was not lost");
        clip_release_request(inst, 5, 4);
        hx_render(h, 1);
    }

    /* ---- grow again: nothing moves ---- */
    uint8_t *steps = cl->steps; note_t *notes = cl->notes;
    cl->steps[1000] = 1; cl->step_note_count[1000] = 1; cl->step_notes[1000][0] = 64;
    HX_ASSERT(clip_grow_request(inst, 1, 0, 4096), "a second request");
    hx_render(h, 1);
    HX_ASSERT(cl->cap == 4096 && cl->steps == steps && cl->notes == notes && clip_bound_ok(cl),
              "4,096 steps: the arrays did not move");
    HX_ASSERT(cl->steps[5] && cl->steps[1000] && cl->step_notes[1000][0] == 64 && !cl->steps[3000]
              && cl->step_vel[3000] == SEQ_VEL, "old steps kept, new ones empty");
    hx_set_param(h, "t1_c0_step_3500_toggle", "67 100");
    HX_ASSERT(cl->steps[3500], "a new step edits");

    /* ---- the budget ---- */
    inst->cb_full = 0;
    int asked = 0;
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int c = 1; c < NUM_CLIPS; c++)
            if (clip_grow_request(inst, t, c, CLIP_CAP_MAX)) asked++;
            else { hx_render(h, 1); if (clip_grow_request(inst, t, c, CLIP_CAP_MAX)) asked++; }
    hx_render(h, 4);
    HX_ASSERT(asked > 0 && inst->cb_full, "past the budget, growth is refused and the song says it is full");
    HX_ASSERT(committed() <= CLIP_POOL_BYTES, "what is committed never passes the budget");
    int grown = 0;
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int c = 0; c < NUM_CLIPS; c++) if (inst->tracks[t].clips[c].ext) {
            grown++;
            HX_ASSERT(clip_bound_ok(&inst->tracks[t].clips[c]), "every grown clip is on its own block");
        }
    HX_ASSERT(grown > 1 && grown < NUM_TRACKS * NUM_CLIPS, "some grew, the rest were refused");

    /* ---- let go ---- */
    {
        clip_t *x = &inst->tracks[0].clips[1];
        HX_ASSERT(x->ext, "control: track 1 clip 2 grew");
        const size_t before = committed();
        const uint32_t queued = inst->cb_rel_head;
        HX_ASSERT(clip_release_request(inst, 0, 1) && !x->ext && clip_bound_ok(x), "let go: back on its grid at once");
        HX_ASSERT(committed() < before, "its bytes are back in the budget at once (a load can reuse them)");
        hx_render(h, 1);
        HX_ASSERT(inst->cb_rel_tail <= queued, "...but the block is not unmapped yet (a snapshot thread may read it)");
        hx_render(h, CB_GRACE_PASSES + 1);
        HX_ASSERT(inst->cb_rel_tail > queued, "unmapped after the grace");
    }
    for (int t = 0; t < NUM_TRACKS; t++)              /* the rest; a full queue says so and waits */
        for (int c = 1; c < NUM_CLIPS; c++) {
            clip_t *x = &inst->tracks[t].clips[c];
            if (!x->ext) continue;
            if (!clip_release_request(inst, t, c)) { hx_render(h, 1); HX_ASSERT(clip_release_request(inst, t, c), "after the feeder's pass the queue takes it"); }
            HX_ASSERT(!x->ext && clip_bound_ok(x), "let go: back on its grid at once");
        }
    hx_render(h, 1);

    /* ---- a song row's grown region goes back with the row ---- */
    {
        hid_row_ensure(inst, 4);
        const int c = CLIP_HID0 + 4;
        HX_ASSERT(clip_grow_request(inst, 2, c, 2048), "a song row's clip asks");
        hx_render(h, 1);
        HX_ASSERT(inst->tracks[2].clips[c].ext, "control: it grew");
        song_row_release(inst, 2, 4);
        HX_ASSERT(!inst->tracks[2].clips[c].ext && clip_bound_ok(&inst->tracks[2].clips[c]),
                  "the row released: its clip is back on its grid");
        hx_render(h, 1);
    }
    /* ---- a song row deleted before its first growth arrives stays on its grid ---- */
    {
        hid_row_ensure(inst, 6);
        const int c = CLIP_HID0 + 6;
        const size_t b0 = committed();
        HX_ASSERT(clip_grow_request(inst, 3, c, 2048), "asked");
        song_row_release(inst, 3, 6);                  /* before the answer: still on its grid */
        hx_render(h, 2);
        HX_ASSERT(!inst->tracks[3].clips[c].ext, "the deleted row did not grow");
        hx_render(h, 1);
        HX_ASSERT(committed() == b0, "...and holds no memory");
    }

    /* ---- many grown clips let go in one call (a song cleared) ---- */
    {
        int g = 0;
        for (int t = 0; t < NUM_TRACKS && g < 80; t++)
            for (int c = 1; c < NUM_CLIPS && g < 80; c++) if (clip_grow(&inst->tracks[t].clips[c], 512)) g++;
        HX_ASSERT(g == 80, "control: 80 grown clips");
        int refused = 0;
        for (int t = 0; t < NUM_TRACKS; t++)
            for (int c = 1; c < NUM_CLIPS; c++)
                if (inst->tracks[t].clips[c].ext && !clip_release_request(inst, t, c)) refused++;
        HX_ASSERT(!refused, "every one is let go at once, none refused");
        hx_render(h, 1);
    }

    /* ---- let go while a growth is on its way: it stays let go ---- */
    {
        HX_ASSERT(cl->ext && cl->cap == 4096, "control: still grown");
        clip_grow_request(inst, 1, 0, 8192);
        clip_release_request(inst, 1, 0);                /* before the feeder has seen the request */
        hx_render(h, 2);
        HX_ASSERT(!cl->ext && clip_bound_ok(cl), "asked, then let go: not grown again");
        HX_ASSERT(clip_grow(cl, 1024), "control: grown again on purpose");
        clip_grow_request(inst, 1, 0, 2048);
        cb_service(inst);                              /* the feeder answers... */
        clip_release_request(inst, 1, 0);                /* ...the clip lets go before the answer is taken */
        hx_render(h, 2);
        HX_ASSERT(!cl->ext && cl->cap == SEQ_STEPS && clip_bound_ok(cl), "an answer for a block let go is dropped");
    }
    clip_release_request(inst, 1, 0);
    hx_render(h, CB_GRACE_PASSES + 2);
    HX_ASSERT(committed() == base, "everything given back: the committed total is where it began");
    hx_destroy(h);

    /* ---- the real feeder thread answers ---- */
    g_lane_test_feeder = 1;
    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    g_inst_now = inst;
    cl = &inst->tracks[3].clips[2];
    HX_ASSERT(inst->lane_feeder_started, "control: the feeder thread runs");
    HX_ASSERT(clip_grow_request(inst, 3, 2, 2048), "asked");
    for (int i = 0; i < 400 && !cl->ext; i++) { hx_render(h, 1); usleep(1000); }
    HX_ASSERT(cl->ext && cl->cap == 2048 && clip_bound_ok(cl), "the feeder thread made the block");
    hx_destroy(h);
    g_lane_test_feeder = 0;

    printf("PASS: clip blocks (asked, made off the audio thread, adopted; grown in place; the budget "
           "refuses and says so; let go and freed by the feeder; a song row's block goes back; the "
           "real feeder thread)\n");
    return 0;
}
