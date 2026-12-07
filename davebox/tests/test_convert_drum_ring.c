/* tests/test_convert_drum_ring.c — a track made a drum track takes its drum
 * clips from the ring the feeder keeps filled: no conversion path allocates
 * on the audio thread (melodic -> drum, the pad_mode flip, the lane write that
 * makes a drum track, a drum track leaving for Audio with its Undo). With the
 * ring drained the conversion waits — tN_convert_ready says 0 — and runs once
 * the feeder fills it again. The same for its lanes: from the lane pool,
 * never allocated (lane_rt_allocs unchanged across every conversion). And Undo after a track holding a clip longer
 * than 16 bars was made Audio puts that clip back whole, leaking nothing,
 * freeing nothing twice. And the safety nets for a drum track's
 * slot with no drum clip — a Capture committed stopped or playing, a clip
 * import, a Live Merge placed — take one from the ring too; with the ring
 * drained the write is not taken (nothing written, nothing allocated). */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static size_t blk(const void *b) { return b ? ((const cb_hdr_t *)b)->bytes : 0; }
/* every committed byte is bound to something: nothing leaked, nothing counted twice */
static void bytes_ok(seq8_instance_t *I, const char *what) {
    size_t n = 0;
    char m[200];
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int c = 0; c < CLIP_SLOTS; c++) {
            if (!clip_idx_ok(c) || !hid_row_inited(I, c)) continue;
            n += blk(I->tracks[t].clips[c].ext);
            const drum_clip_t *dc = I->tracks[t].drum_clips[c];
            if (dc) for (int l = 0; l < DRUM_LANES; l++) if (dl_owned(dc, l)) n += blk(dc->lane_p[l]->clip.ext);
        }
    for (int k = 0; k < PA_MAX_ENTRIES; k++) n += blk(I->pa_entries[k].pblk);
    for (int i = 0; i < 2; i++) { for (int k = 0; k < UNDO_MAX_CLIPS; k++) n += blk(I->ub_blk[i][k]); for (int l = 0; l < DRUM_LANES; l++) n += blk(I->dub_blk[i][l]); }
    snprintf(m, sizeof m, "%s: %zu bytes committed, %zu bound", what, g_cb_bytes, n);
    HX_ASSERT(g_cb_bytes == n, m);
}
static void free_stack_ok(seq8_instance_t *I, const char *what) {
    static const lane_blk_t *seen[4096];
    int n = 0;
    for (const lane_blk_t *b = I->lane_free; b; b = b->free_next) {
        for (int i = 0; i < n; i++) HX_ASSERT(seen[i] != b, what);
        HX_ASSERT(n < 4096, "free stack runs on");
        seen[n++] = b;
    }
}
static int notes_in(const clip_t *c, uint32_t from_tick) {
    int n = 0;
    for (int i = 0; i < c->note_count; i++) n += c->notes[i].active && c->notes[i].tick >= from_tick;
    return n;
}
static int hits(seq8_instance_t *I, int t, int c, uint32_t from_tick) {
    int n = 0;
    const drum_clip_t *dc = I->tracks[t].drum_clips[c];
    if (!dc) return 0;
    for (int l = 0; l < DRUM_LANES; l++) if (dl_owned(dc, l)) n += notes_in(&dl_r(dc, l)->clip, from_tick);
    return n;
}

#define PAST ST(256)

static int ready(hx_t *h, int t) {
    char k[32], b[16];
    snprintf(k, sizeof k, "t%d_convert_ready", t);
    hx_get_param(h, k, b, sizeof b);
    return atoi(b);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_render(h, 2);

    /* ---- no conversion path allocates (the ring is full: each runs at once) ---- */
    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 3, 4, 62);
    {
        const int n0 = g_dc_new_calls;
        const uint32_t la0 = I->lane_rt_allocs;
        hx_set_param(h, "t1_convert_to_drum", "1");
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM && hits(I, 1, 0, 0) == 1 && hits(I, 1, 3, 0) == 1, "melodic -> drum");
        HX_ASSERT(g_dc_new_calls == n0, "melodic -> drum allocated a drum clip on the audio thread");
        hx_set_param(h, "t2_pad_mode", "1");
        HX_ASSERT(I->tracks[2].pad_mode == PAD_MODE_DRUM && I->tracks[2].drum_clips[0], "the pad_mode flip");
        HX_ASSERT(g_dc_new_calls == n0, "the pad_mode flip allocated");
        hx_set_param(h, "t3_l0_note_add", "0 100 6");
        HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_DRUM && hits(I, 3, 0, 0) == 1, "the lane write");
        HX_ASSERT(g_dc_new_calls == n0, "the lane write allocated");
        hx_set_param(h, "t1_convert_to_audio", "u");          /* a drum track to Audio, with its Undo */
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_AUDIO && I->flat_has_drum, "drum -> Audio with Undo");
        HX_ASSERT(g_dc_new_calls == n0, "drum -> Audio allocated its Undo's spares");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM && hits(I, 1, 0, 0) == 1, "control: its Undo brings it back");
        HX_ASSERT(g_dc_new_calls == n0, "the Undo allocated");
        HX_ASSERT(I->lane_rt_allocs == la0, "a conversion allocated a lane on the audio thread");
    }

    /* ---- the lane pool drained: a conversion takes its lanes from the pool, or waits ---- */
    {
        song_note(h, 7, 0, 0, 60);
        song_note(h, 7, 0, 4, 61);
        song_note(h, 7, 2, 8, 67);
        hx_render(h, 2);
        I->lane_pump_inline = 0;                              /* the feeder stopped */
        while (conv_lane_spare(I)) (void)lane_take(I);        /* every spare lane gone */
        const uint32_t la0 = I->lane_rt_allocs;
        hx_set_param(h, "t7_convert_prep", "drum");
        HX_ASSERT(ready(h, 7) == 0, "prep with no spare lanes: ready");
        hx_set_param(h, "t7_convert_to_drum", "1");
        hx_render(h, 6);
        HX_ASSERT(I->tracks[7].pad_mode != PAD_MODE_DRUM && I->cv[7].defer, "converted with no lanes to take");
        HX_ASSERT(I->lane_rt_allocs == la0, "a conversion with the pool empty allocated its lanes");
        I->lane_pump_inline = 1;                              /* the feeder again */
        conv_wait(h, 7);
        HX_ASSERT(I->tracks[7].pad_mode == PAD_MODE_DRUM && hits(I, 7, 0, 0) == 2 && hits(I, 7, 2, 0) == 1,
                  "the pool filled: the conversion never ran");
        HX_ASSERT(I->lane_rt_allocs == la0, "melodic -> drum allocated a lane");
        hx_set_param(h, "t7_convert_to_melodic", "1"); conv_wait(h, 7);
        hx_set_param(h, "t7_convert_to_conduct", "1"); conv_wait(h, 7);
        hx_set_param(h, "t7_convert_to_drum", "1"); conv_wait(h, 7);
        hx_set_param(h, "t7_convert_to_audio", "u");
        hx_set_param(h, "t7_convert_to_drum", "u");
        hx_render(h, 4);
        HX_ASSERT(I->tracks[7].pad_mode == PAD_MODE_DRUM, "setup: the round");
        HX_ASSERT(I->lane_rt_allocs == la0, "a conversion allocated a lane on the audio thread");
    }
    hx_render(h, 4);
    free_stack_ok(I, "the conversions");

    /* ---- the ring drained: the conversion waits, then runs once it is filled ---- */
    {
        static drum_clip_t *kept[DC_RING];
        int nk = 0;
        song_note(h, 4, 0, 0, 64);
        song_note(h, 4, 9, 2, 65);
        I->lane_pump_inline = 0;                              /* the feeder stopped */
        for (drum_clip_t *dc; (dc = dc_ring_take(I)); ) kept[nk++] = dc;
        HX_ASSERT(nk > 16, "setup: the ring held a track's worth");
        hx_set_param(h, "t4_convert_prep", "drum");
        HX_ASSERT(ready(h, 4) == 0, "prep with the ring empty: ready");
        hx_set_param(h, "t4_convert_to_drum", "1");
        hx_render(h, 6);
        HX_ASSERT(I->tracks[4].pad_mode != PAD_MODE_DRUM && I->cv[4].defer && ready(h, 4) == 0, "converted with no drum clips to take");
        HX_ASSERT(notes_in(&I->tracks[4].clips[9], 0) == 1, "the waiting track changed");
        hx_set_param(h, "t5_pad_mode", "1");                  /* the flip waits too */
        HX_ASSERT(I->tracks[5].pad_mode != PAD_MODE_DRUM && I->cv[5].defer, "the flip did not wait");
        I->lane_pump_inline = 1;                              /* the feeder again */
        for (int k = 0; k < 20 && (I->cv[4].defer || I->cv[5].defer); k++) hx_render(h, 1);
        conv_wait(h, 4);
        HX_ASSERT(I->tracks[4].pad_mode == PAD_MODE_DRUM && hits(I, 4, 0, 0) == 1 && hits(I, 4, 9, 0) == 1 && ready(h, 4) == 1,
                  "the ring filled: the conversion never ran");
        HX_ASSERT(I->tracks[5].pad_mode == PAD_MODE_DRUM && I->tracks[5].drum_clips[0], "the ring filled: the flip never ran");
        for (int i = 0; i < nk; i++) free(kept[i]);
    }

    /* ---- Undo after a long clip's track was made Audio: the clip back whole, nothing leaked ---- */
    {
        HX_ASSERT(clip_grow_request(I, 6, 0, 512), "setup: grow");
        hx_render(h, 2);
        I->tracks[6].clips[0].length = 512;
        hx_set_param(h, "t6_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t6_c0_step_300_toggle", "62 100");
        song_note(h, 6, 1, 0, 63);                          /* a 16-bar clip beside it */
        hx_render(h, 4);
        bytes_ok(I, "setup");
        hx_set_param(h, "t6_convert_to_audio", "u");
        for (int i = 0; i < 40 && I->tracks[6].pad_mode != PAD_MODE_AUDIO; i++) hx_render(h, 1);
        HX_ASSERT(I->tracks[6].pad_mode == PAD_MODE_AUDIO && I->tracks[6].clips[0].ext
                  && notes_in(&I->tracks[6].clips[0], 0) == 0, "setup: made Audio, the long clip emptied (its block kept for Undo)");
        hx_set_param(h, "undo_restore", "1");
        for (int i = 0; i < 40; i++) hx_render(h, 1);
        HX_ASSERT(notes_in(&I->tracks[6].clips[0], ST(300)) == 1 && notes_in(&I->tracks[6].clips[0], 0) == 2,
                  "Undo put the long clip back whole");
        bytes_ok(I, "after Undo");
        free_stack_ok(I, "after Undo");
        hx_set_param(h, "redo_restore", "1");
        for (int i = 0; i < 40; i++) hx_render(h, 1);
        HX_ASSERT(notes_in(&I->tracks[6].clips[0], 0) == 0, "Redo: emptied again");
        bytes_ok(I, "after Redo");
    }

    /* ---- the safety nets, a slot with no drum clip, the ring drained ---- */
    {
        static drum_clip_t *kept[DC_RING];
        int nk = 0;
        seq8_track_t *tr = &I->tracks[3];                 /* a drum track (the lane write above) */
        HX_ASSERT(tr->pad_mode == PAD_MODE_DRUM, "setup: track 3 drum");
        drum_clip_t *had[4];
        const int slot[4] = { 4, 5, 6, 7 };              /* capture stopped, capture playing, import, merge */
        for (int i = 0; i < 4; i++) { had[i] = tr->drum_clips[slot[i]]; tr->drum_clips[slot[i]] = NULL; }
        for (int round = 0; round < 2; round++) {         /* 0: the ring drained; 1: filled again */
            if (!round) { I->lane_pump_inline = 0; for (drum_clip_t *dc; (dc = dc_ring_take(I)); ) kept[nk++] = dc; }
            else { I->lane_pump_inline = 1; hx_render(h, 2); }
            const int n0 = g_dc_new_calls;
            char k[48], v[16];
            /* a Capture committed, stopped */
            live_note_on(I, tr, 60, 100); hx_render(h, 20); live_note_off(I, tr, 60); hx_render(h, 20);
            snprintf(v, sizeof v, "%d", slot[0]);
            if (!round) { const int nn = g_dc_new_calls; hx_set_param(h, "t3_capture_commit", v); HX_ASSERT(g_dc_new_calls == nn, "capture: allocated"); }
            else hx_set_param(h, "t3_capture_commit", v);
            HX_ASSERT(round ? tr->drum_clips[slot[0]] && hits(I, 3, slot[0], 0) == 1 : !tr->drum_clips[slot[0]],
                      round ? "capture, stopped: the ring filled, not taken" : "capture, stopped: taken with the ring empty");
            HX_ASSERT(I->cap_count == 0, "capture: the ring of played notes not consumed");
            hx_set_param(h, "transport", "stop");
            for (int i = 0; i < 64; i++) hx_render(h, 1);
            /* a Capture committed while playing */
            hx_set_param(h, "transport", "play");
            hx_render(h, 30);
            live_note_on(I, tr, 61, 100); hx_render(h, 10); live_note_off(I, tr, 61); hx_render(h, 4);
            snprintf(v, sizeof v, "%d", slot[1]);
            hx_set_param(h, "t3_capture_commit", v);
            HX_ASSERT(round ? tr->drum_clips[slot[1]] != NULL : !tr->drum_clips[slot[1]],
                      round ? "capture, playing: the ring filled, not taken" : "capture, playing: taken with the ring empty");
            hx_set_param(h, "transport", "stop");
            for (int i = 0; i < 64; i++) hx_render(h, 1);
            /* a clip import */
            snprintf(k, sizeof k, "t3_c%d_import", slot[2]);
            hx_set_param(h, k, "0 1 16|a 0 36 100 24");
            HX_ASSERT(round ? tr->drum_clips[slot[2]] != NULL : !tr->drum_clips[slot[2]],
                      round ? "import: the ring filled, not taken" : "import: taken with the ring empty");
            /* a Live Merge placed */
            I->merge_state = MERGE_STATE_CAPTURED;
            I->merge_tps = 24; I->merge_end_abs = 24 * 16;
            I->merge_pending_count[3] = 1;
            I->merge_pending[3][0].pitch = (uint8_t)DRUM_BASE_NOTE;
            I->merge_pending[3][0].tick_at_on = 0; I->merge_pending[3][0].vel = 100; I->merge_pending[3][0].gate = 12;
            snprintf(v, sizeof v, "%d", slot[3]);
            hx_set_param(h, "merge_place_row", v);
            HX_ASSERT(round ? tr->drum_clips[slot[3]] && hits(I, 3, slot[3], 0) == 1 : !tr->drum_clips[slot[3]],
                      round ? "merge: the ring filled, not placed" : "merge: placed with the ring empty");
            HX_ASSERT(I->merge_state == MERGE_STATE_IDLE && I->merge_pending_count[3] == 0, "merge: not settled");
            if (!round) HX_ASSERT(g_dc_new_calls == n0, "a safety net allocated with the ring empty");
        }
        for (int i = 0; i < nk; i++) free(kept[i]);
        for (int i = 0; i < 4; i++) free(had[i]);
        free_stack_ok(I, "the safety nets");
    }

    hx_destroy(h);
    printf("PASS: drum clips from the ring: no allocation converting; a drained ring waits; Undo of a long clip puts it back whole; the safety nets\n");
    return 0;
}
