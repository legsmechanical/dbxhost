/* tests/test_song_ratchet_seams.c — a ratchet at a region's edge, written
 * into a copy (Make unique, Combine) exactly as it played live:
 *   launch — a link entered at an offset (its left half cleared) on a drum
 *     lane whose ratchet's note quantize fires just BEFORE that offset:
 *     live the launch never fires the note, so none of its hits play. The
 *     copy, on a finer step than the lane's, used to write the later hit
 *     (Make unique of that region alone, and a Combine over it).
 * Each song plays, is edited, plays again: the note-ons must match. */
#include "unroll_fuzz.h"

static int same(const char *what) {
    const int bad = cmp_notes(1);
    if (bad) printf("  %s: %d note-ons differ\n", what, bad);
    return bad == 0;
}

/* track 2 a drum track: one lane, 48 ticks a step, loop steps 3..9, quantize
 * 48; its note at 276 (step 6, early) fires at 282 with a ratchet of 2 */
static hx_t *drum_song(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "bpm", "120");
    hx_set_param(h, "t2_l0_note_add", "0 100 6");
    drum_clip_t *dc = inst->tracks[2].drum_clips[1];
    HX_ASSERT(dc, "setup: the drum clip");
    drum_lane_t *ln = dl_w(inst, dc, 8);
    HX_ASSERT(ln, "setup: a lane");
    clip_t *cl = &ln->clip;
    cl->note_count = 0;
    cl->ticks_per_step = 48; cl->length = 7; cl->loop_start = 3;
    clip_insert_note(cl, 276, 76, ln->midi_note, 80);
    clip_build_steps_from_notes(cl);
    cl->step_ratchet[6] = 2;
    ln->pfx_params.quantize = 48;
    /* a link at 4, 23 steps; split at 24 and its left half cleared: the
     * right half is entered 20 steps in (lane tick 288, step 6) */
    HX_ASSERT(sv_link_len(h, 4, 2, 1, 23) == SONG_JOB_OK, "setup: the link");
    HX_ASSERT(sv_split(h, 24) == SONG_JOB_OK, "setup: the split");
    HX_ASSERT(sv_clr(h, 4, 24) == SONG_JOB_OK, "setup: its left half cleared");
    hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
    HX_ASSERT(sv_link_len(h, 40, 7, 1, 1) == SONG_JOB_OK, "setup: the song's end");
    return h;
}

static void launch_unique(void) {
    hx_t *h = drum_song();
    play(h, 40, g_a, &g_an);
    HX_ASSERT(sv_unique(h, 24) == SONG_JOB_OK, "launch: Make unique");
    play(h, 40, g_b, &g_bn);
    HX_ASSERT(same("launch, Make unique"), "launch: Make unique of a link entered at an offset strikes no hit of a note fired before it");
    hx_destroy(h);
    printf("PASS: launch: Make unique writes no ratchet hit of a note fired before the region's launch\n");
}

static void launch_combine(void) {
    hx_t *h = drum_song();
    hx_set_param(h, "t2_l0_note_add", "0 100 6");     /* (a second region after it, clip 0) */
    HX_ASSERT(sv_link_len(h, 27, 2, 0, 10) == SONG_JOB_OK, "setup: a region after it");
    play(h, 40, g_a, &g_an);
    HX_ASSERT(sv_combine(h, 24, 27) == SONG_JOB_OK, "launch: Combine");
    play(h, 40, g_b, &g_bn);
    HX_ASSERT(same("launch, Combine"), "launch: a Combine over a link entered at an offset strikes no hit of a note fired before it");
    hx_destroy(h);
    printf("PASS: launch: Combine writes no ratchet hit of a note fired before a region's launch\n");
}

int main(void) {
    launch_unique();
    launch_combine();
    printf("PASS: song ratchet seams\n");
    return 0;
}
