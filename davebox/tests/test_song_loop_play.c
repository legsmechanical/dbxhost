/* tests/test_song_loop_play.c — the song loop and the transport, played.
 *   A linked region's pass count at a step is the same however the playhead
 *   got there: played through, started there, a loop's wrap, or a jump.
 *   A loop past the song's end still loops (and one in the empty tail).
 *   transport=panic stops the song with the clock.
 *   A partial song-wide clear leaves the song-wide table matching what stays:
 *   a linked region's two pieces, and a unique region's head. */
#include "song_test_util.h"

static hx_t *H;
static seq8_instance_t *I;
static song_t *S;

static void wait_jobs(void) {
    for (int k = 0; k < 8000 && (S->ur.busy || S->job_head != S->job_tail || S->uq.op); k++) hx_render(H, 1);
    HX_ASSERT(!S->ur.busy && S->job_head == S->job_tail && !S->uq.op, "the jobs never finished");
    hx_render(H, 2);
}
static void run_to_pos(uint32_t p) {
    int g = 0;
    while (!(S->run == SONG_RUNNING && song_pos(I) == p && I->master_tick_in_step == 0) && g++ < 400000) hx_render(H, 1);
    HX_ASSERT(g < 400000, "the song never reached the position");
}
static void stop(void) { hx_set_param(H, "transport", "stop"); song_flush(H); }
static int cyc(void) { return I->tracks[1].clips[0].loop_cycle; }

int main(void) {
    H = hx_create(NULL);
    I = (seq8_instance_t *)H->inst;
    S = &I->song;
    HX_NO_LEAD(H);
    song_note(H, 1, 0, 0, 60);
    hx_set_param(H, "song_link", "0 1 0");
    hx_set_param(H, "song_link_done", "");
    wait_jobs();
    hx_set_param(H, "song_len", "0 64");
    wait_jobs();
    HX_ASSERT(S->sr_n == 1 && S->sr[0].len == 64 && song_length(S) == 64, "setup: a 1-bar clip linked over 4 bars");

    /* ---- the pass count: played through, started there, wrapped, jumped ---- */
    song_play_from(H, 0);
    run_to_pos(40);
    const int through = cyc();
    HX_ASSERT(through == 2, "setup: the third pass at step 40");
    stop();
    song_play_from(H, 32);
    run_to_pos(40);
    HX_ASSERT(cyc() == through, "started at 32: a different pass count than played through");
    stop();
    hx_set_param(H, "song_loop", "32 64");
    hx_set_param(H, "song_loop_on", "1");
    song_play_from(H, 32);
    run_to_pos(63);
    run_to_pos(40);                                    /* wrapped 64 -> 32 */
    { char m[80]; snprintf(m, sizeof m, "after the loop's wrap: pass %d, played through %d", cyc(), through);
      HX_ASSERT(cyc() == through, m); }
    stop();
    hx_set_param(H, "song_loop_on", "0");
    I->launch_quant = 5;                               /* a jump on the bar */
    song_play_from(H, 0);
    run_to_pos(4);
    hx_set_param(H, "song_jump", "32");
    run_to_pos(40);
    { char m[80]; snprintf(m, sizeof m, "after a quantized jump: pass %d, played through %d", cyc(), through);
      HX_ASSERT(cyc() == through, m); }
    stop();
    I->launch_quant = 0;

    /* ---- a loop past the song's end ---- */
    hx_set_param(H, "song_len", "0 48");
    wait_jobs();
    HX_ASSERT(song_length(S) == 48, "setup: a 3-bar song");
    hx_set_param(H, "song_loop", "16 64");
    hx_set_param(H, "song_loop_on", "1");
    song_play_from(H, 16);
    run_to_pos(50);
    run_to_pos(20);
    HX_ASSERT(I->playing && S->run == SONG_RUNNING, "a loop past the song's end did not loop");
    stop();
    hx_set_param(H, "song_loop", "64 80");             /* all of it in the empty tail */
    song_play_from(H, 64);
    run_to_pos(70);
    run_to_pos(66);
    HX_ASSERT(I->playing && S->run == SONG_RUNNING, "a loop in the empty tail did not loop");
    stop();
    hx_set_param(H, "song_loop_on", "0");
    song_play_from(H, 40);
    { int g = 0; while (I->playing && g++ < 400000) hx_render(H, 1); }
    HX_ASSERT(!I->playing && S->run != SONG_RUNNING, "without a loop the song did not end");
    song_flush(H);

    /* ---- panic stops the song ---- */
    song_play_from(H, 0);
    run_to_pos(6);
    hx_set_param(H, "transport", "panic");
    hx_render(H, 4);
    HX_ASSERT(!I->playing && S->run == SONG_OFF, "panic left the song running");
    hx_set_param(H, "transport", "play");
    hx_render(H, 8);
    HX_ASSERT(S->run == SONG_OFF, "Play after a panic restarted the song");
    stop();

    /* ---- a partial song-wide clear ---- */
    hx_set_param(H, "song_len", "0 32");
    wait_jobs();
    HX_ASSERT(S->sr_n == 1 && S->sr[0].len == 32, "setup: linked [0,32)");
    hx_set_param(H, "song_clr", "-1 8 16");
    wait_jobs();
    { char m[96]; snprintf(m, sizeof m, "a linked region's middle cleared: sr_n %d, entries %d", S->sr_n, S->rg_n[1]);
      HX_ASSERT(S->sr_n == 2 && S->rg_n[1] == 2, m); }
    for (int i = 0; i < S->rg_n[1]; i++) {
        const song_rg_t *r = &S->rg[1][i];
        const int k = song_sr_at(S, song_st(S, 1, i));
        HX_ASSERT(r->id && k >= 0 && S->sr[k].id == r->id && S->sr[k].start == song_st(S, 1, i) && S->sr[k].len == song_ln(S, 1, i),
                  "a piece left without its song-wide region");
    }
    hx_set_param(H, "song_clear", "");
    song_flush(H);
    hx_set_param(H, "song_link", "0 1 0");
    hx_set_param(H, "song_link_done", "");
    wait_jobs();
    hx_set_param(H, "song_len", "0 32");
    wait_jobs();
    hx_set_param(H, "song_unique", "0");
    wait_jobs();
    HX_ASSERT(S->sr_n == 1 && (S->sr[0].flags & SONG_SR_UNIQUE), "setup: unique [0,32)");
    hx_set_param(H, "song_clr", "-1 16 48");
    wait_jobs();
    { char m[96]; snprintf(m, sizeof m, "a unique region's tail cleared: sr_n %d, entries %d", S->sr_n, S->rg_n[1]);
      HX_ASSERT(S->sr_n == 1 && S->sr[0].start == 0 && S->sr[0].len == 16 && (S->sr[0].flags & SONG_SR_UNIQUE)
                && S->rg_n[1] == 1 && S->rg[1][0].id == S->sr[0].id && song_ln(S, 1, 0) == 16, m); }

    /* a unique region's middle (its tail a copy of its own: the unique edit's clear) */
    hx_set_param(H, "song_clear", "");
    song_flush(H);
    hx_set_param(H, "song_link", "0 1 0");
    hx_set_param(H, "song_link_done", "");
    wait_jobs();
    hx_set_param(H, "song_len", "0 32");
    wait_jobs();
    hx_set_param(H, "song_unique", "0");
    wait_jobs();
    HX_ASSERT(S->sr_n == 1 && (S->sr[0].flags & SONG_SR_UNIQUE), "setup: unique [0,32) again");
    hx_set_param(H, "song_clr", "-1 8 16");
    wait_jobs();
    { char m[96]; snprintf(m, sizeof m, "a unique region's middle cleared: sr_n %d, entries %d", S->sr_n, S->rg_n[1]);
      HX_ASSERT(S->sr_n == 2 && S->rg_n[1] == 2, m); }
    for (int i = 0; i < S->rg_n[1]; i++) {
        const song_rg_t *r = &S->rg[1][i];
        const int k = song_sr_at(S, song_st(S, 1, i));
        HX_ASSERT(r->id && k >= 0 && S->sr[k].id == r->id && S->sr[k].start == song_st(S, 1, i) && S->sr[k].len == song_ln(S, 1, i)
                  && (S->sr[k].flags & SONG_SR_UNIQUE) && !SONG_RG_LINKED(r), "a unique piece left without its song-wide region");
    }

    /* a unique edit's clear cutting another region too: that one keeps its song-wide region */
    hx_set_param(H, "song_clear", "");
    song_flush(H);
    song_note(H, 2, 0, 0, 62);
    hx_set_param(H, "song_link", "0 1 0");
    hx_set_param(H, "song_link_done", "");
    wait_jobs();
    hx_set_param(H, "song_len", "0 32");
    wait_jobs();
    hx_set_param(H, "song_unique", "0");
    wait_jobs();
    hx_set_param(H, "song_link", "32 2 0");
    hx_set_param(H, "song_link_done", "");
    wait_jobs();
    hx_set_param(H, "song_len", "32 32");
    wait_jobs();
    HX_ASSERT(S->sr_n == 2 && S->sr[1].start == 32 && S->sr[1].len == 32, "setup: unique [0,32), linked [32,64)");
    hx_set_param(H, "song_clr", "-1 8 40");
    wait_jobs();
    for (int t = 1; t <= 2; t++)
        for (int i = 0; i < S->rg_n[t]; i++) {
            const song_rg_t *r = &S->rg[t][i];
            const int k = song_sr_at(S, song_st(S, t, i));
            char m[96];
            snprintf(m, sizeof m, "track %d's piece at %u left without its song-wide region (sr_n %d)", t, (unsigned)song_st(S, t, i), S->sr_n);
            HX_ASSERT(r->id && k >= 0 && S->sr[k].id == r->id && S->sr[k].start == song_st(S, t, i) && S->sr[k].len == song_ln(S, t, i), m);
        }
    HX_ASSERT(S->rg_n[2] == 1 && song_st(S, 2, 0) == 40 && song_ln(S, 2, 0) == 24, "the linked region's tail");

    hx_destroy(H);
    printf("PASS: the song loop and the transport, played\n");
    return 0;
}
