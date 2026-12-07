/* tests/test_rec_origin.c — every launch leaves the track's rec_origin where
 * its clip is: master tick − rec_origin ticks from the clip's top, the count
 * the song's own placement uses (what a song recording reads a track's place
 * off). Checked against the playhead itself after every block, through:
 *   - a transport start (every clip from the clock's 0), and a restart at a
 *     page (likewise);
 *   - hand launches at 1/4 (the song position) and at 1 bar (from the top);
 *   - Launch Now to a clip of another length (the song position) and to one
 *     of the same length (it takes the playing clip's place: the origin stays);
 *   - a 1/8-step clip;
 *   - the song placing the track (a region from its start, a jump into one).
 * Forward clips only: there the place IS the step and tick, nothing else. */
#include "song_test_util.h"

static int checks;
static void chk(hx_t *h, const char *what) {
    seq8_instance_t *I = h->inst;
    seq8_track_t *tr = &I->tracks[1];
    if (!I->playing || !tr->clip_playing) return;
    const clip_t *cl = &tr->clips[tr->active_clip];
    const uint32_t mt = I->global_tick * (uint32_t)TICKS_PER_STEP + I->master_tick_in_step;
    uint16_t st, tis;
    int8_t pp;
    clip_anchor_pos(cl, mt - tr->rec_origin, &st, &pp, &tis);
    if (st != tr->current_step || tis != tr->tick_in_step) {
        fprintf(stderr, "FAIL: %s: clip %d at step %u tick %u, its origin says step %u tick %u (mt %u origin %u)\n",
                what, tr->active_clip, (unsigned)tr->current_step, (unsigned)tr->tick_in_step, (unsigned)st,
                (unsigned)tis, (unsigned)mt, (unsigned)tr->rec_origin);
        exit(1);
    }
    checks++;
}
static void run(hx_t *h, int blocks, const char *what) {
    for (int i = 0; i < blocks; i++) { hx_render(h, 1); chk(h, what); }
}
static void launch(hx_t *h, int c) {
    char v[8];
    snprintf(v, sizeof v, "%d", c);
    hx_set_param(h, "t1_launch_clip", v);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    HX_NO_LEAD(h);
    seq8_instance_t *I = h->inst;
    seq8_track_t *tr = &I->tracks[1];
    for (int c = 0; c < 5; c++) song_note(h, 1, c, 0, 60 + c);
    hx_set_param(h, "t1_c1_loop_set", "12");             /* 12 steps */
    hx_set_param(h, "t1_c2_loop_set", "7");              /* 7 steps */
    hx_set_param(h, "t1_c3_loop_set", "12");             /* 12 steps, as c1 */
    tr->clips[4].ticks_per_step = 48;                    /* a 1/8 clip, 16 steps */
    HX_ASSERT(tr->clips[1].length == 12 && tr->clips[2].length == 7 && tr->clips[3].length == 12, "rig: lengths");

    launch(h, 0);
    hx_set_param(h, "transport", "play");
    run(h, 300, "after a transport start");

    hx_set_param(h, "launch_quant", "3");                /* 1/4: the song position */
    launch(h, 1);
    run(h, 300, "a 1/4 hand launch");
    HX_ASSERT(tr->active_clip == 1, "the 1/4 launch did not land");

    hx_set_param(h, "launch_quant", "5");                /* 1 bar: from the top */
    launch(h, 2);
    run(h, 500, "a 1-bar hand launch");
    HX_ASSERT(tr->active_clip == 2, "the 1-bar launch did not land");
    HX_ASSERT(tr->rec_origin != 0, "rig: a 1-bar launch from the top should leave a non-zero origin");

    hx_set_param(h, "transport", "restart_at:1:1:-1");  /* a restart at a page: every clip from the clock's 0 */
    run(h, 300, "after a restart at a page");

    hx_set_param(h, "launch_quant", "0");                /* Now */
    while (I->master_tick_in_step < 7) hx_render(h, 1);  /* (mid-step) */
    launch(h, 1);                                        /* another length: the song position */
    chk(h, "Launch Now, another length (at once)");
    run(h, 200, "Launch Now, another length");
    {
        const uint32_t o = tr->rec_origin;
        launch(h, 3);                                    /* the same length: the playing clip's place */
        chk(h, "Launch Now, the same length (at once)");
        HX_ASSERT(tr->active_clip == 3 && tr->rec_origin == o, "Launch Now to the same length moved the origin");
    }
    run(h, 200, "Launch Now, the same length");
    launch(h, 4);
    run(h, 400, "a 1/8 clip");

    /* the song: t1 c1 (12 steps) at 0, c2 (7 steps) at 32 */
    hx_set_param(h, "transport", "stop");
    hx_render(h, 4);
    HX_ASSERT(sv_link(h, 0, 1, 1) == 0 && sv_link(h, 32, 1, 2) == 0, "rig: the regions");
    song_play_from(h, 0);
    run(h, 1500, "the song placing the track");
    song_play_from(h, 37);                               /* into the second region, past its start */
    run(h, 300, "a song start into a region");

    hx_destroy(h);
    printf("PASS: rec_origin (%d checks)\n", checks);
    return 0;
}
