/* tests/test_drum_lane_save.c — a grown drum lane saves and loads whole.
 *
 * A lane grown past 256 steps writes its size (tNcClL_cap) and every step it
 * holds; a load grows the lane first, then reads into it. Checked:
 *   - size, length, a note at step 900, conditions past step 256 come back
 *   - a grown lane with no notes keeps its size (it is always written)
 *   - a 256-step project writes no lane size key
 *   - a load the budget cannot hold loads the lane short, says the song is
 *     full, and turns saving off
 *   - a 256-step project loaded over a grown lane puts it back on its grid */
#include "song_test_util.h"

static drum_lane_t *grown_lane(hx_t *h, int l, uint32_t cap) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char k[32]; snprintf(k, sizeof k, "t2_l%d_note_add", l);
    hx_set_param(h, k, "72 100 12");                  /* track 3 a drum track; lane l owned (step 3) */
    drum_clip_t *dc = inst->tracks[2].drum_clips[0];
    HX_ASSERT(lane_grow_request(inst, 2, 0, l, cap), "asked");
    hx_render(h, 3);
    HX_ASSERT(dc->lane_p[l]->clip.ext && dc->lane_p[l]->clip.cap == cap, "control: the lane grew");
    return dc->lane_p[l];
}

int main(void) {
    static char small[1 << 16], other[1 << 16];
    {   /* a drum project with nothing on lane 5 (lane 3 only) */
        hx_t *h = hx_create(NULL);
        hx_set_param(h, "t2_l3_note_add", "0 100 12");
        song_save_blob((seq8_instance_t *)h->inst, other);
        hx_destroy(h);
    }
    {   /* a 256-step drum project: no lane size key */
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t2_l5_note_add", "72 100 12");
        song_save_blob(inst, small);
        HX_ASSERT(!strstr(small, "l5_cap\""), "a 256-step lane writes no size");
        hx_destroy(h);
    }

    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    drum_lane_t *a = grown_lane(h, 5, 1024);
    drum_lane_t *e = grown_lane(h, 6, 512);
    clip_t *cl = &a->clip;
    const uint32_t tps = cl->ticks_per_step;
    cl->length = 1000;
    clip_insert_note(cl, 900u * tps, 12, inst->tracks[2].drum_lane_note[5], 100);
    clip_build_steps_from_notes(cl);
    cl->step_ratchet[700] = 3;
    cl->step_random[800] = 40;
    cl->step_iter[600] = 2 << 4 | 1;
    /* lane 6: grown, its notes cleared */
    e->clip.note_count = 0; memset(e->clip.notes, 0, sizeof(note_t)); clip_build_steps_from_notes(&e->clip);
    song_save_blob(inst, song_blob);
    HX_ASSERT(strstr(song_blob, "\"t2c0l5_cap\":1024") && strstr(song_blob, "\"t2c0l6_cap\":512"), "a grown lane writes its size, empty or not");
    hx_destroy(h);

    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    song_load_blob(inst, song_blob);
    drum_clip_t *dc = inst->tracks[2].drum_clips[0];
    HX_ASSERT(dc && dl_owned(dc, 5), "loaded: lane 5 owned");
    cl = &dc->lane_p[5]->clip;
    HX_ASSERT(cl->ext && cl->cap == 1024 && clip_bound_ok(cl), "loaded: lane 5 grown to 1,024 steps");
    HX_ASSERT(cl->length == 1000, "its length came back");
    HX_ASSERT(cl->steps[3] && cl->steps[900] && cl->note_count == 2, "notes at steps 3 and 900");
    HX_ASSERT(cl->step_ratchet[700] == 3 && cl->step_random[800] == 40 && cl->step_iter[600] == (2 << 4 | 1),
              "conditions past 256 came back");
    HX_ASSERT(dl_owned(dc, 6) && dc->lane_p[6]->clip.ext && dc->lane_p[6]->clip.cap == 512, "the empty grown lane kept its size");
    HX_ASSERT(!inst->load_short, "saving stays on");

    /* a project with nothing saved for lane 5, loaded over it: back on its grid */
    {
        drum_lane_t *e6 = dc->lane_p[6];
        song_load_blob(inst, other);
        hx_render(h, 2);
        HX_ASSERT(!cl->ext && clip_bound_ok(cl) && !e6->clip.ext, "a lane with nothing saved: back on its grid");
        song_load_blob(inst, song_blob);              /* grown again for the next check */
        cl = &inst->tracks[2].drum_clips[0]->lane_p[5]->clip;
        HX_ASSERT(cl->ext, "control: grown again");
    }
    /* a 256-step project over it: back on its grid */
    song_load_blob(inst, small);
    hx_render(h, 2);
    HX_ASSERT(!cl->ext && cl->cap == SEQ_STEPS && clip_bound_ok(cl), "a 256-step project put lane 5 back on its grid");
    hx_destroy(h);

    /* a load the budget cannot hold */
    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    {
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 4096;
        song_load_blob(inst, song_blob);
        g_cb_budget = saved;
    }
    dc = inst->tracks[2].drum_clips[0];
    cl = &dc->lane_p[5]->clip;
    HX_ASSERT(!cl->ext && cl->length <= SEQ_STEPS && clip_bound_ok(cl), "refused: loaded at 256 steps, length clamped");
    HX_ASSERT(cl->steps[3] && inst->cb_full && inst->load_short, "its first 256 steps kept, the song full, saving off");
    {   char v[16] = "";
        hx_get_param(h, "load_short_t", v, sizeof v);
        HX_ASSERT(!strcmp(v, "2"), "the load names the drum track it cut (index 2)");
    }
    HX_ASSERT(cl->note_count == 1, "...and nothing past step 256 (the note at 900 dropped)");
    hx_destroy(h);

    /* a grown lane on a song row the track has a region on */
    {
        static char rowblob[1 << 20];
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t2_l5_note_add", "72 100 12");
        HX_ASSERT(sv_link_len(h, 0, 2, 0, 64) == 0 && sv_unique(h, 0) == 0, "setup: a unique region");
        song_rb_entry_t e[SONG_RB_MAX];
        HX_ASSERT(song_entries(h, 2, e) == 1 && e[0].slot < 0, "control: a region with its own copy");
        const int rc = CLIP_HID0 + e[0].row;
        HX_ASSERT(lane_grow_request(inst, 2, rc, 5, 1024), "asked");
        hx_render(h, 3);
        clip_t *rl = &inst->tracks[2].drum_clips[rc]->lane_p[5]->clip;
        rl->length = 1024;
        clip_insert_note(rl, 700u * rl->ticks_per_step, 12, inst->tracks[2].drum_lane_note[5], 100);
        clip_build_steps_from_notes(rl);
        FILE *fp = fmemopen(rowblob, sizeof rowblob, "w"); seq8_do_serialize(inst, fp); long nb = ftell(fp); fclose(fp); rowblob[nb] = 0;
        hx_destroy(h);
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        song_load_blob(inst, rowblob);
        const drum_clip_t *ld = inst->tracks[2].drum_clips[rc];
        HX_ASSERT(ld && dl_owned(ld, 5) && ld->lane_p[5]->clip.ext && ld->lane_p[5]->clip.cap == 1024
                  && ld->lane_p[5]->clip.steps[700], "the song row's grown lane came back, step 700 too");
        hx_destroy(h);
    }
    printf("PASS: drum lane save (size, length, step 900, conditions past 256, an empty grown lane; "
           "no key at 256; a short load turns saving off; a smaller project shrinks it back)\n");
    return 0;
}
