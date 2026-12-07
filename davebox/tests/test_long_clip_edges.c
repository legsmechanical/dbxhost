/* tests/test_long_clip_edges.c — a grown clip meeting the rest of dAVEBOx.
 *
 * Each case is one a review found damaging a grown clip, or memory near it,
 * instead of refusing:
 *   - recording past step 256 marked a 256-step mask past its end
 *   - giving a block back and growing again at the same address played the
 *     old (empty) note index: nothing sounded
 *   - a note in the top half step of a long clip moved ~1,365 steps on the
 *     next edit (its step offset overflowed an int16)
 *   - clock shift / nudge of a window over 256 steps moved the automation
 *     while the notes refused
 *   - Undo of a step holding a grown clip restored the automation only
 *   - a phrase preview emptied a grown clip and left it 0 ticks per step
 *   - the clipboard copied a grown clip's 4,096-step window onto 256 steps
 *   - converting a track with a grown clip gave lanes windows past their steps
 *   - giving a block back kept notes past step 256 that then played at s % 256 */
#include "harness.h"
#include "song_test_util.h"

static int ons(int pitch) {
    int k = 0;
    for (int i = 0; i < hx_stub_event_count(); i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind != HX_MIDI_INJECT) continue;
        if ((e->bytes[1] & 0xF0) == 0x90 && e->bytes[3] > 0 && (pitch < 0 || e->bytes[2] == pitch)) k++;
    }
    return k;
}
static int active_notes(const clip_t *cl) {
    int k = 0;
    for (int i = 0; i < cl->note_count; i++) if (cl->notes[i].active) k++;
    return k;
}
static hx_t *grown(int cap, clip_t **out) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_set_param(h, "bpm", "240");
    hx_set_bpm(h, 240.0f);
    *out = &inst->tracks[1].clips[0];
    HX_ASSERT(clip_grow(*out, (uint32_t)cap), "grew");
    return h;
}
static unsigned char g_before[4096];

int main(void) {
    char b[1024];

    /* ---- recording past step 256 writes nothing past the mask ---- */
    {
        clip_t *cl; hx_t *h = grown(4096, &cl);
        seq8_track_t *tr = &((seq8_instance_t *)h->inst)->tracks[1];
        hx_set_param(h, "t1_c0_length", "4096");
        size_t off = offsetof(seq8_track_t, live_recorded_steps) + sizeof tr->live_recorded_steps;
        memcpy(g_before, (char *)tr + off, sizeof g_before);
        tr->recording = 1;
        hx_set_param(h, "t1_c0_step_3000_add", "62 0 100");
        tr->recording = 0;
        HX_ASSERT(!memcmp(g_before, (char *)tr + off, sizeof g_before),
                  "a recorded step past 256 changed nothing past the 256-step mask");
        HX_ASSERT(cl->steps[3000], "control: the step landed");
        hx_destroy(h);
    }

    /* ---- give back, grow again: the index follows ---- */
    {
        clip_t *cl; hx_t *h = grown(512, &cl);
        for (int s = 0; s < 16; s++) {
            snprintf(b, sizeof b, "t1_c0_step_%d_toggle", s);
            hx_set_param(h, b, "60 100");
        }
        hx_set_param(h, "t1_launch_clip", "0");
        hx_set_param(h, "transport", "play");
        hx_clear_capture(h); hx_render(h, 345);
        int first = ons(60);
        clip_release_ext(cl);
        hx_render(h, 345);
        clip_grow(cl, 512);
        hx_clear_capture(h); hx_render(h, 345);
        HX_ASSERT(first >= 15 && ons(60) == first, "grown again, it plays as it did (no stale index)");
        hx_destroy(h);
    }

    /* ---- a note in the top half step keeps its tick through an edit ---- */
    {
        clip_t *cl; hx_t *h = grown(4096, &cl);
        uint32_t end = 4096u * cl->ticks_per_step, t = end - 2;
        clip_insert_note(cl, t, 6, 70, 100);
        clip_build_steps_from_notes(cl);
        hx_set_param(h, "t1_c0_step_7_toggle", "60 100");   /* any edit rebuilds the list */
        int ok = 0;
        for (int i = 0; i < cl->note_count; i++)
            if (cl->notes[i].active && cl->notes[i].pitch == 70) ok = cl->notes[i].tick == t;
        HX_ASSERT(ok, "the note in the clip's last half step is still on its tick");
        hx_destroy(h);
    }

    /* ---- clock shift / nudge over 256 steps: nothing moves ---- */
    {
        clip_t *cl; hx_t *h = grown(4096, &cl);
        hx_set_param(h, "t1_c0_length", "1024");
        hx_set_param(h, "t1_c0_step_4_toggle", "60 100");
        hx_set_param(h, "t1_pa_set", "0 1:synth:cutoff 240 6000");
        char before[1024];
        hx_get_param(h, "t1_c0_pa_steps", before, sizeof before);
        hx_set_param(h, "t1_clock_shift", "1");
        for (int i = 0; i < 24; i++) hx_set_param(h, "t1_nudge", "1");
        hx_get_param(h, "t1_c0_pa_steps", b, sizeof b);
        HX_ASSERT(!strcmp(before, b) && cl->steps[4], "a 1,024-step window: notes and automation both stay");
        hx_destroy(h);
    }

    /* ---- Undo of a grown clip's step before its Undo block is ready: nothing, not half ---- */
    {
        clip_t *cl; hx_t *h = grown(1024, &cl);      /* no block has passed: the feeder has not run */
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c0_step_4_toggle", "60 100");
        hx_set_param(h, "t1_pa_set", "0 1:synth:cutoff 240 6000");
        hx_set_param(h, "t1_c0_clear", "1");
        hx_set_param(h, "t1_pa_clear", "0");
        char before[1024];
        hx_get_param(h, "pa_list", before, sizeof before);
        hx_set_param(h, "undo_restore", "1");
        hx_get_param(h, "pa_list", b, sizeof b);
        HX_ASSERT(!strcmp(before, b) && !cl->steps[4] && cl->ext, "Undo restored nothing: not the automation alone");
        HX_ASSERT(!strcmp(inst->last_restore_info, "none"), "...and says so");
        hx_destroy(h);
    }
    /* ---- ...and once it is ready: notes and automation both come back ---- */
    {
        clip_t *cl; hx_t *h = grown(1024, &cl);
        hx_render(h, 1);                             /* the feeder readies the Undo blocks */
        hx_set_param(h, "t1_c0_step_600_toggle", "60 100");
        hx_set_param(h, "t1_pa_set", "0 1:synth:cutoff 240 6000");
        char before[1024];
        hx_get_param(h, "pa_list", before, sizeof before);
        hx_set_param(h, "t1_c0_clear", "1");
        HX_ASSERT(!cl->steps[600], "control: cleared");
        hx_set_param(h, "undo_restore", "1");
        hx_get_param(h, "pa_list", b, sizeof b);
        HX_ASSERT(cl->ext && cl->steps[600] && !strcmp(before, b), "Undo restored the grown clip's step 600 and its automation");
        hx_destroy(h);
    }

    /* ---- Undo with two grown clips of different sizes, then a 256-step clip ---- */
    {
        clip_t *cl; hx_t *h = grown(4096, &cl);      /* the big one sets the Undo blocks' size */
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *sm = &inst->tracks[2].clips[0];
        HX_ASSERT(clip_grow(sm, 1024), "control: a smaller grown clip");
        hx_render(h, 1);
        HX_ASSERT(inst->ub_cap[0][0] >= 4096, "control: the Undo block is sized to the largest");
        hx_set_param(h, "t2_c0_step_700_toggle", "60 100");
        hx_set_param(h, "t2_c0_clear", "1");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(sm->ext && sm->cap == 1024 && sm->steps[700], "Undo restored the smaller grown clip");
        /* a 256-step clip next: the slot goes back to its own grid */
        clip_t *n = &inst->tracks[3].clips[0];
        hx_set_param(h, "t3_c0_step_9_toggle", "60 100");
        hx_set_param(h, "t3_c0_clear", "1");
        HX_ASSERT(!inst->undo_clips[0].ext, "a 256-step clip's snapshot is on the slot's own grid");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(!n->ext && n->steps[9], "Undo restored the 256-step clip after a grown one");
        hx_destroy(h);
    }

    /* ---- a row Undo after a grown clip's Undo restores every clip (track 1 too) ---- */
    {
        clip_t *cl; hx_t *h = grown(1024, &cl);      /* t1 c0 */
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_render(h, 1);
        hx_set_param(h, "t1_c0_step_3_toggle", "60 100");
        hx_set_param(h, "t1_c0_clear", "1");         /* slot 0 takes the grown clip's block */
        hx_set_param(h, "t0_c1_step_2_toggle", "60 100");
        hx_set_param(h, "t2_c1_step_2_toggle", "60 100");
        hx_set_param(h, "row_clear", "1");
        HX_ASSERT(!inst->tracks[0].clips[1].steps[2], "control: the row cleared");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(inst->tracks[0].clips[1].steps[2] && inst->tracks[2].clips[1].steps[2],
                  "the row came back, track 1's clip too");
        hx_destroy(h);
    }

    /* ---- a snapshot refused: the step is refused, never another clip's old one ---- */
    {
        clip_t *a; hx_t *h = grown(512, &a);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_render(h, 1);                              /* Undo blocks at 512 */
        hx_set_param(h, "t1_c0_step_300_toggle", "60 100");
        hx_set_param(h, "t1_c0_clear", "1");
        clip_t *b = &inst->tracks[2].clips[0];
        HX_ASSERT(clip_grow(b, 1024), "control: a bigger clip, no block pass yet");
        hx_set_param(h, "t2_c0_step_900_toggle", "60 100");
        hx_set_param(h, "t2_c0_clear", "1");          /* its snapshot cannot be held yet */
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(!b->steps[300] && !b->steps[900] && b->cap == 1024, "Undo refused: nothing of another clip written");
        HX_ASSERT(!strcmp(inst->last_restore_info, "none"), "...and says so");
        hx_destroy(h);
    }

    /* ---- the clip let its block go after the snapshot: refused, not half ---- */
    {
        clip_t *cl; hx_t *h = grown(1024, &cl);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_render(h, 1);
        hx_set_param(h, "t1_c0_step_600_toggle", "60 100");
        hx_set_param(h, "t1_pa_set", "0 1:synth:cutoff 240 6000");
        hx_set_param(h, "t1_c0_clear", "1");
        hx_set_param(h, "t1_pa_clear", "0");
        clip_release_request(inst, 1, 0);
        char before[1024];
        hx_get_param(h, "pa_list", before, sizeof before);
        hx_set_param(h, "undo_restore", "1");
        hx_get_param(h, "pa_list", b, sizeof b);
        HX_ASSERT(!strcmp(before, b) && !cl->steps[600] && !inst->undo_valid,
                  "Undo refused whole: the automation is not restored alone");
        hx_destroy(h);
    }

    /* ---- ...and with another grown clip still there (the step is kept): still refused ---- */
    {
        clip_t *cl; hx_t *h = grown(1024, &cl);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_ASSERT(clip_grow(&inst->tracks[4].clips[0], 512), "control: a second grown clip stays");
        hx_render(h, 1);
        hx_set_param(h, "t1_c0_step_600_toggle", "60 100");
        hx_set_param(h, "t1_pa_set", "0 1:synth:cutoff 240 6000");
        hx_set_param(h, "t1_c0_clear", "1");
        hx_set_param(h, "t1_pa_clear", "0");
        clip_release_request(inst, 1, 0);
        HX_ASSERT(inst->undo_valid, "control: the step is still there");
        char before[1024];
        hx_get_param(h, "pa_list", before, sizeof before);
        hx_set_param(h, "undo_restore", "1");
        hx_get_param(h, "pa_list", b, sizeof b);
        HX_ASSERT(!strcmp(before, b) && !strcmp(inst->last_restore_info, "none"),
                  "a snapshot that no longer fits its clip: refused whole, automation not alone");
        hx_destroy(h);
    }

    /* ---- the last grown clip gone: the Undo blocks are given back ---- */
    {
        clip_t *cl; hx_t *h = grown(2048, &cl);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_render(h, 1);
        HX_ASSERT(inst->ub_blk[0][0] && inst->ub_blk[1][0], "control: Undo blocks made");
        clip_release_request(inst, 1, 0);
        hx_render(h, 2);                              /* checked once a block, then freed by the feeder */
        HX_ASSERT(!inst->ub_blk[0][0] && !inst->ub_blk[1][0], "no grown clip left: the Undo blocks are freed");
        hx_destroy(h);
    }

    /* ---- a refused Undo block does not stop a lane from growing ---- */
    {
        clip_t *cl; hx_t *h = grown(16384, &cl);       /* the Undo blocks want 1.15 MB each */
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c0_length", "16384");
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 256 * 1024;   /* room for lanes, not Undo */
        char kv[64];
        for (int k = 0; k < 700; k++) {
            snprintf(kv, sizeof kv, "0 cc:9 %d 100", k * 24);
            hx_set_param(h, "t1_pa_set", kv);
            if (k % 32 == 31) hx_render(h, 1);
        }
        hx_render(h, 2);
        g_cb_budget = saved;
        int n = 0, cap = 0;
        for (int i = 0; i < PA_MAX_ENTRIES; i++)
            if (inst->pa_entries[i].used && inst->pa_entries[i].track == 1) { n = inst->pa_entries[i].count; cap = (int)inst->pa_entries[i].pcap; }
        HX_ASSERT(!inst->ub_blk[0][0] && n == 700 && cap > 512, "the Undo block did not fit, the lane grew anyway: all 700 points");
        hx_destroy(h);
    }

    /* ---- a copy onto a clip with a long lane: made, and Undo brings the lane back whole ---- */
    {
        clip_t *cl; hx_t *h = grown(1024, &cl);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_release_request(inst, 1, 0);
        hx_set_param(h, "t1_c1_step_3_toggle", "60 100");
        char kv[64];
        for (int k = 0; k < 600; k++) {
            snprintf(kv, sizeof kv, "1 cc:9 %d 100", k * 6);
            hx_set_param(h, "t1_pa_set", kv);
            if (k % 32 == 31) hx_render(h, 1);
        }
        hx_render(h, 2);
        hx_set_param(h, "t1_c0_step_0_toggle", "62 100");
        hx_set_param(h, "clip_copy", "1 0 1 1");
        int lane = 0;
        for (int i = 0; i < PA_MAX_ENTRIES; i++)
            if (inst->pa_entries[i].used && inst->pa_entries[i].track == 1 && inst->pa_entries[i].clip == 1) lane += inst->pa_entries[i].count;
        HX_ASSERT(inst->tracks[1].clips[1].steps[0] && !inst->tracks[1].clips[1].steps[3] && !lane,
                  "a copy onto a clip with a 600-point lane: the source's notes, no lane");
        hx_set_param(h, "undo_restore", "1");
        lane = 0;
        for (int i = 0; i < PA_MAX_ENTRIES; i++)
            if (inst->pa_entries[i].used && inst->pa_entries[i].track == 1 && inst->pa_entries[i].clip == 1) lane += inst->pa_entries[i].count;
        HX_ASSERT(inst->tracks[1].clips[1].steps[3] && lane == 600, "Undo: its notes and all 600 points back");
        hx_destroy(h);
    }

    /* ---- a long region splits whole (its right half grown by the feeder) ---- */
    {
        clip_t *cl; hx_t *h = grown(256, &cl);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *sc = &inst->tracks[2].clips[0];
        HX_ASSERT(clip_grow(sc, 1024), "control: a grown Session clip");
        hx_set_param(h, "t2_c0_length", "1024");
        hx_set_param(h, "t2_c0_step_40_toggle", "60 100");
        hx_set_param(h, "t2_c0_step_900_toggle", "60 100");
        HX_ASSERT(sv_link(h, 0, 2, 0) == 0 && sv_unique(h, 0) == 0, "setup: the long clip linked, made unique");
        HX_ASSERT(sv_split(h, 16) == 0 && sv_split(h, 32) == 0, "split at 16 and 32");
        int right = -1;
        song_rb_entry_t e[SONG_RB_MAX];
        const int ne = song_entries(h, 2, e);
        for (int i = 0; i < ne; i++) if (e[i].start == 32) right = e[i].row;
        /* each half written out from its own start: steps 40 and 900 at 8 and 868 */
        const clip_t *rr = right >= 0 ? &inst->tracks[2].clips[CLIP_HID0 + right] : NULL;
        HX_ASSERT(ne == 3 && rr && rr->length == 992 && rr->steps[8] && rr->steps[868],
                  "the long region splits, its right half whole (test_long_region_split has the rest)");
        hx_destroy(h);
    }

    /* ---- bake of a grown clip: a job, done a few blocks later (test_bake_grown has the rest) ---- */
    {
        clip_t *cl; hx_t *h = grown(1024, &cl);
        hx_set_param(h, "t1_c0_length", "1024");
        hx_set_param(h, "t1_c0_step_700_toggle", "60 100");
        hx_set_param(h, "t1_c0_pfx_set", "noteFX_velocity -20");
        hx_set_param(h, "bake", "1 0 0 1 0 0");
        hx_render(h, CB_GRACE_PASSES + 8);
        HX_ASSERT(cl->ext && cl->cap == 1024 && cl->length == 1024 && cl->steps[700] && cl->step_vel[700] == 80,
                  "the grown clip baked whole");
        hx_destroy(h);
    }

    /* ---- a phrase preview of a grown clip puts it back as it was ---- */
    {
        clip_t *cl; hx_t *h = grown(1024, &cl);
        hx_set_param(h, "t1_c0_length", "1024");
        for (int s = 0; s < 1024; s += 4) clip_insert_note(cl, (uint32_t)s * cl->ticks_per_step, 6, 60, 100);
        clip_build_steps_from_notes(cl);
        int n0 = active_notes(cl);
        hx_set_param(h, "t1_audclip", "1 16 -1|a 0 72 100 12;a 48 74 100 12");
        hx_set_param(h, "t1_audclip", "off");
        HX_ASSERT(active_notes(cl) == n0 && cl->length == 1024 && cl->ticks_per_step == TICKS_PER_STEP,
                  "a phrase preview left the grown clip as it was");
        hx_destroy(h);
    }

    /* ---- the clipboard refuses a grown clip ---- */
    {
        clip_t *cl; hx_t *h = grown(4096, &cl);
        clip_t *c1 = &((seq8_instance_t *)h->inst)->tracks[1].clips[1];
        hx_set_param(h, "t1_c0_length", "4096");
        hx_set_param(h, "clip_copy", "1 0 1 1");
        hx_set_param(h, "clip_cut", "1 0 1 1");
        HX_ASSERT(c1->length <= c1->cap && c1->length + c1->loop_start <= c1->cap && cl->length == 4096,
                  "copy / cut of a grown clip refused: no 4,096-step window on 256 steps");
        hx_destroy(h);
    }

    /* ---- a conversion sent before its room is in waits: the track as it was meanwhile
     * (test_convert_grown_undo has the conversion itself) ---- */
    {
        clip_t *cl; hx_t *h = grown(1024, &cl);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c0_length", "1024");
        hx_set_param(h, "t1_c0_step_600_toggle", "60 100");
        int pm = inst->tracks[1].pad_mode;
        hx_set_param(h, "t1_convert_to_drum", "1");
        HX_ASSERT(inst->tracks[1].pad_mode == pm && cl->ext && cl->steps[600], "the conversion waits for its room; the clip kept meanwhile");
        hx_destroy(h);
    }

    /* ---- given back: no notes past its 256 steps ---- */
    {
        clip_t *cl; hx_t *h = grown(1024, &cl);
        hx_set_param(h, "t1_c0_step_300_toggle", "60 100");
        hx_set_param(h, "t1_c0_step_3_toggle", "61 100");
        clip_release_ext(cl);
        int past = 0;
        for (int i = 0; i < cl->note_count; i++)
            if (cl->notes[i].active && cl->notes[i].tick >= (uint32_t)SEQ_STEPS * cl->ticks_per_step) past++;
        HX_ASSERT(!past && active_notes(cl) == 1 && cl->steps[3], "only the notes of its own 256 steps remain");
        hx_destroy(h);
    }

    printf("PASS: long clip edges (record past 256, regrow, top half step, long-window shift/nudge, "
           "Undo, phrase preview, clipboard, conversion, giving back)\n");
    return 0;
}
