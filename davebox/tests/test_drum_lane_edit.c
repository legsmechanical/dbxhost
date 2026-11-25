/* tests/test_drum_lane_edit.c — a grown drum lane edits past 256 steps, as a
 * grown melodic clip does:
 *   - its length, loop window, a step past 256 (toggle) and a double fill go
 *     up to its own size (and no further)
 *   - all-lanes length / loop: each lane inside its own size (a grown lane
 *     past 256, a 256-step lane clamped)
 *   - a Euclid stamp over a 1,000-step lane (positions off the stack)
 *   - the drum clip clear and the lane clear clear every step it holds
 *   - Print and bake refuse a clip with a grown lane */
#include "harness.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t2_l5_note_add", "72 100 12");   /* track 3 a drum track; lane 5 owned */
    hx_set_param(h, "t2_l6_note_add", "0 100 12");    /* lane 6: 256 steps */
    seq8_track_t *tr = &inst->tracks[2];
    drum_clip_t *dc = tr->drum_clips[0];
    HX_ASSERT(lane_grow_request(inst, 2, 0, 5, 1024), "asked");
    hx_render(h, 3);
    clip_t *cl = &dc->lane_p[5]->clip, *sm = &dc->lane_p[6]->clip;
    HX_ASSERT(cl->ext && cl->cap == 1024, "control: lane 5 grown");

    hx_set_param(h, "t2_l5_clip_length", "1000");
    HX_ASSERT(cl->length == 1000, "length 1,000 on the grown lane");
    hx_set_param(h, "t2_l5_clip_length", "5000");
    HX_ASSERT(cl->length == 1024, "...and no further than its size");
    hx_set_param(h, "t2_l5_step_900_toggle", "100");
    HX_ASSERT(cl->steps[900] && cl->step_notes[900][0] == dc->lane_p[5]->midi_note, "a step past 256 toggles on");
    {
        char v[32]; snprintf(v, sizeof v, "%ld", (long)(600L << 16 | 400L));
        hx_set_param(h, "t2_l5_loop_set", v);
        HX_ASSERT(cl->loop_start == 600 && cl->length == 400, "a loop window at step 600");
        snprintf(v, sizeof v, "%ld", (long)(0L << 16 | 300L));
        hx_set_param(h, "t2_l5_loop_set", v);
    }
    hx_set_param(h, "t2_l5_loop_double_fill", "1");
    HX_ASSERT(cl->length == 600, "a 300-step window doubles past 256");

    /* all lanes */
    hx_set_param(h, "t2_all_lanes_length", "800");
    HX_ASSERT(cl->length == 800 && sm->length == 256, "all lanes: 800 on the grown lane, 256 on the other");
    {
        char v[32]; snprintf(v, sizeof v, "%ld", (long)(300L << 16 | 500L));
        hx_set_param(h, "t2_all_lanes_loop_set", v);
        HX_ASSERT(cl->loop_start == 300 && cl->length == 500, "all lanes loop: the grown lane at 300 for 500");
        HX_ASSERT(sm->loop_start + sm->length <= 256, "...the 256-step lane inside its own");
        snprintf(v, sizeof v, "%ld", (long)(0L << 16 | 800L));
        hx_set_param(h, "t2_all_lanes_loop_set", v);   /* back to the top for what follows */
    }

    /* a Euclid stamp over 1,000 steps */
    hx_set_param(h, "t2_l5_clip_length", "1000");
    hx_set_param(h, "t2_l5_euclid_stamp", "0 37 100");
    {
        int on = 0, past = 0;
        for (int s = 0; s < 1000; s++) if (cl->steps[s]) { on++; if (s >= 256) past++; }
        HX_ASSERT(on >= 37 && past > 20, "37 hits spread over 1,000 steps, most past 256");
    }

    /* print / bake refuse */
    {
        const uint16_t nc = cl->note_count;
        hx_set_param(h, "bake", "2 0 1 2 5 0");       /* the lane, 2 loops */
        HX_ASSERT(cl->ext && cl->length == 1000 && cl->note_count == nc, "lane bake: refused, the lane as it was");
        hx_set_param(h, "bake", "2 0 2 2 0 0");       /* the whole drum clip */
        HX_ASSERT(cl->ext && cl->length == 1000 && cl->note_count == nc, "clip bake: refused, the lane as it was");
    }

    /* the drum clip clear clears every step it holds */
    hx_set_param(h, "t2_c0_drum_clear", "1");
    {
        int left = 0;
        for (int s = 0; s < (int)cl->cap; s++) left += cl->steps[s];
        HX_ASSERT(!left && cl->note_count == 0, "drum clear: no step left, past 256 too");
    }
    hx_destroy(h);
    /* all-lanes double: its automation doubles only if the WINDOW lane (the
     * longest playing one) fits doubled in its own storage — not because
     * another lane is grown */
    {
        hx_t *h2 = hx_create(NULL);
        seq8_instance_t *i2 = (seq8_instance_t *)h2->inst;
        hx_set_param(h2, "t2_l5_note_add", "72 100 12");
        hx_set_param(h2, "t2_l6_note_add", "0 100 12");
        drum_clip_t *d2 = i2->tracks[2].drum_clips[0];
        HX_ASSERT(lane_grow_request(i2, 2, 0, 5, 1024), "asked");
        hx_render(h2, 3);
        hx_set_param(h2, "t2_l6_clip_length", "256");     /* lane 6: the window, full */
        hx_set_param(h2, "t2_l5_clip_length", "16");
        hx_set_param(h2, "t2_pa_set", "0 cc:20 0 1000");
        hx_set_param(h2, "t2_pa_set", "0 cc:20 200 9000");
        const pa_entry_t *e = NULL;
        for (int i = 0; i < PA_MAX_ENTRIES; i++)
            if (i2->pa_entries[i].used && i2->pa_entries[i].track == 2 && i2->pa_entries[i].clip == 0) e = &i2->pa_entries[i];
        HX_ASSERT(e && e->count == 2 && d2->lane_p[5]->clip.ext, "control: a lane of automation, lane 5 grown");
        const uint32_t ll = e->loop_len;
        hx_set_param(h2, "t2_all_lanes_double_fill", "1");
        HX_ASSERT(d2->lane_p[6]->clip.length == 256, "control: the window lane could not double");
        HX_ASSERT(e->count == 2 && e->loop_len == ll, "...so its automation did not double either");
        hx_destroy(h2);
    }

    printf("PASS: drum lane edit (length / window / step / double past 256 within its size; all lanes each "
           "in its own; Euclid over 1,000; clear past 256; bake refused)\n");
    return 0;
}
