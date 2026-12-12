/* tests/test_song_ratchet_seams.c — a ratchet at a region's edge, written
 * into a copy (Make unique, Combine) exactly as it played live:
 *   launch — a link entered at an offset (its left half cleared) on a drum
 *     lane whose ratchet's note quantize fires just BEFORE that offset:
 *     live the launch never fires the note, so none of its hits play. The
 *     copy, on a finer step than the lane's, used to write the later hit
 *     (Make unique of that region alone, and a Combine over it);
 *   stop — a ratchet on a note just before a region's end, inside a
 *     Combine's span (a gap after it): live the stop cuts its later hits;
 *     the combined copy, playing on through, used to let its live ratchet
 *     ring on (cut, as live: ruled 2026-12-11).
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
    clip_insert_note(cl, 276, 76, inst->tracks[2].drum_lane_note[8], 80);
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

/* track 1, clip 1: 96 ticks a step, loop steps 1..2, quantize 76; its note
 * at 145 fires 85 ticks into each pass, a ratchet of 4 (24 ticks apart).
 * Linked for 20 steps (480 ticks): its third pass's note fires at 469 and
 * the region stops at 480 — live, one hit. A gap, then the clip again. */
static void stop_combine(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "bpm", "120");
    hx_set_param(h, "t1_c1_step_0_toggle", "60 100");
    clip_t *cl = &inst->tracks[1].clips[1];
    cl->note_count = 0;
    cl->ticks_per_step = 96; cl->length = 2; cl->loop_start = 1;
    clip_insert_note(cl, 145, 40, 50, 100);
    clip_build_steps_from_notes(cl);
    cl->step_ratchet[2] = 4;
    cl->pfx_params.quantize = 76;
    HX_ASSERT(sv_link_len(h, 0, 1, 1, 20) == SONG_JOB_OK, "setup: the link");
    HX_ASSERT(sv_link_len(h, 24, 1, 1, 8) == SONG_JOB_OK, "setup: the clip again, after a gap");
    hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
    HX_ASSERT(sv_link_len(h, 32, 7, 1, 1) == SONG_JOB_OK, "setup: the song's end");
    play(h, 32, g_a, &g_an);
    int hits = 0;
    for (int i = 0; i < g_an; i++) hits += !g_a[i].kind && g_a[i].a == 50 && g_a[i].tick >= 469 && g_a[i].tick < 576;
    HX_ASSERT(hits == 1, "stop: live, the region's stop cuts the ratchet to its one hit before it");
    HX_ASSERT(sv_combine(h, 0, 24) == SONG_JOB_OK, "stop: Combine");
    play(h, 32, g_b, &g_bn);
    HX_ASSERT(same("stop, Combine"), "stop: the combined copy cuts the ratchet where its region stopped, as live");
    hx_destroy(h);
    printf("PASS: stop: a Combine cuts a ratchet at a region's stop inside its span, as live\n");
}

/* ...the same, but the region after the gap starts on the copy step the
 * cut hit rounds into, with a ratchet of its own there: a step holds one
 * ratchet, so the cut ratchet cannot be written as its hits without taking
 * that one. KNOWN-OPEN: it is written whole (its hits ring on, as before
 * the cut was written) — and the other region's ratchet keeps every hit. */
static void stop_shared_step(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "bpm", "120");
    hx_set_param(h, "t1_c1_step_0_toggle", "60 100");
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    clip_t *cl = &inst->tracks[1].clips[1];
    cl->note_count = 0;
    cl->ticks_per_step = 96; cl->length = 2; cl->loop_start = 1;
    clip_insert_note(cl, 145, 40, 50, 100);
    clip_build_steps_from_notes(cl);
    cl->step_ratchet[2] = 4;
    cl->pfx_params.quantize = 76;
    clip_t *c0 = &inst->tracks[1].clips[0];      /* clip 0: a note on its first step, a ratchet of 2 */
    c0->note_count = 0;
    c0->ticks_per_step = 96; c0->length = 2; c0->loop_start = 0;
    clip_insert_note(c0, 0, 40, 70, 100);
    clip_build_steps_from_notes(c0);
    c0->step_ratchet[0] = 2;
    c0->pfx_params.quantize = 76;
    HX_ASSERT(sv_link_len(h, 0, 1, 1, 20) == SONG_JOB_OK, "setup: the link");
    HX_ASSERT(sv_link_len(h, 20, 1, 0, 8) == SONG_JOB_OK, "setup: clip 0 right after it");
    hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
    HX_ASSERT(sv_link_len(h, 28, 7, 1, 1) == SONG_JOB_OK, "setup: the song's end");
    play(h, 28, g_a, &g_an);
    HX_ASSERT(sv_combine(h, 0, 20) == SONG_JOB_OK, "shared step: Combine");
    play(h, 28, g_b, &g_bn);
    int lost = 0, extra = 0;
    for (int i = 0; i < g_an; i++) {
        if (g_a[i].kind) continue;
        int in = 0;
        for (int j = 0; j < g_bn && !in; j++) in = !g_b[j].kind && g_b[j].tick == g_a[i].tick && g_b[j].a == g_a[i].a && g_b[j].b == g_a[i].b;
        lost += !in;
    }
    for (int j = 0; j < g_bn; j++) {
        if (g_b[j].kind) continue;
        int in = 0;
        for (int i = 0; i < g_an && !in; i++) in = !g_a[i].kind && g_a[i].tick == g_b[j].tick && g_a[i].a == g_b[j].a && g_a[i].b == g_b[j].b;
        if (!in) { extra++; HX_ASSERT(g_b[j].a == 50 && g_b[j].tick >= 480 && g_b[j].tick < 480 + 96, "shared step: only the cut ratchet's own hits ring on"); }
    }
    HX_ASSERT(lost == 0, "shared step: every note live plays is in the combined play (the other region's ratchet keeps its hits)");
    printf("  shared step: %d hit(s) of the cut ratchet ring on (KNOWN-OPEN: a step holds one ratchet)\n", extra);
    hx_destroy(h);
    printf("PASS: stop: a cut ratchet sharing a step with another's is written whole, and costs that one nothing\n");
}

/* ...and where the region after it starts on a PLAIN note (no ratchet, no
 * Random) on the copy step the cut ratchet's hits round into: a hit asks
 * nothing else of a step, so the two share it and the copy plays as live.
 *   late 0: the ratchet keeps its own step; its 2nd and 3rd hit round into
 *           the plain one's (the 4th is past the stop)
 *   late 1: its first hit rounds there too, and loses the step to the plain
 *           note: written whole, it would play by that step — one hit of two
 *   rnd 50: the note there has a Random of its own: the step is not plain, so
 *           the ratchet stays whole (a hit there would be rolled)
 *   rat 2:  ...or a ratchet of its own (a hit there would be struck twice) */
static void stop_plain_step(int late, int rnd, int rat) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    char m[160];
    hx_set_param(h, "bpm", "120");
    hx_set_param(h, "t1_c1_step_0_toggle", "60 100");
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    clip_t *cl = &inst->tracks[1].clips[1];
    cl->note_count = 0;
    cl->ticks_per_step = 96; cl->length = 8; cl->loop_start = 0;
    clip_insert_note(cl, 4 * 96 + (late ? 0 : 30), 40, 50, 100);   /* step 4: 384..480, the region stops at 480 */
    clip_build_steps_from_notes(cl);
    cl->step_ratchet[4] = 4;
    clip_t *c0 = &inst->tracks[1].clips[0];      /* clip 0: one note, on its first step */
    c0->note_count = 0;
    c0->ticks_per_step = 96; c0->length = 2; c0->loop_start = 0;
    clip_insert_note(c0, 0, 40, 70, 100);
    clip_build_steps_from_notes(c0);
    c0->step_random[0] = (uint8_t)rnd; c0->step_ratchet[0] = (uint8_t)rat;
    if (late) {   /* a half step late, still step 5's in the clip: its ratchet there */
        cl->notes[0].tick = 4 * 96 + 50;
        clip_build_steps_from_notes(cl);
        cl->step_ratchet[4] = 0; cl->step_ratchet[5] = 4;
    }
    HX_ASSERT(sv_link_len(h, 0, 1, 1, 20) == SONG_JOB_OK, "setup: the link");
    HX_ASSERT(sv_link_len(h, 20, 1, 0, 8) == SONG_JOB_OK, "setup: clip 0 right after it");
    hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
    HX_ASSERT(sv_link_len(h, 28, 7, 1, 1) == SONG_JOB_OK, "setup: the song's end");
    play(h, 28, g_a, &g_an);
    int live = 0;
    for (int i = 0; i < g_an; i++) live += !g_a[i].kind && g_a[i].a == 50;
    snprintf(m, sizeof m, "plain step (late %d): live, the stop cuts the ratchet to %d hits (got %d)", late, late ? 2 : 3, live);
    HX_ASSERT(live == (late ? 2 : 3), m);
    HX_ASSERT(sv_combine(h, 0, 20) == SONG_JOB_OK, "plain step: Combine");
    play(h, 28, g_b, &g_bn);
    int comb = 0;
    for (int i = 0; i < g_bn; i++) comb += !g_b[i].kind && g_b[i].a == 50;
    if (rnd || rat) {
        snprintf(m, sizeof m, "%s there: the ratchet is written whole (4 hits, got %d)", rnd ? "Random" : "a ratchet", comb);
        HX_ASSERT(comb == 4, m);
    } else {
        snprintf(m, sizeof m, "plain step (late %d), Combine", late);
        HX_ASSERT(same(m), "plain step: the combined copy plays the cut ratchet and the plain note as live");
    }
    hx_destroy(h);
    printf("PASS: stop: a cut ratchet beside a note on a %s step (late %d)\n", rnd ? "Random" : rat ? "ratcheted" : "plain", late);
}

int main(void) {
    launch_unique();
    launch_combine();
    stop_combine();
    stop_shared_step();
    stop_plain_step(0, 0, 0);
    stop_plain_step(1, 0, 0);
    stop_plain_step(0, 50, 0);
    stop_plain_step(0, 0, 2);
    printf("PASS: song ratchet seams\n");
    return 0;
}
