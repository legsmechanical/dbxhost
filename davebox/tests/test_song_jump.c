/* tests/test_song_jump.c — a held step's Play while the song plays.
 *
 *   song_jump "pos"   playing, the song moves to step pos on the next step of
 *                     the launch grid (Launch quantize), under the clock: the
 *                     clock's bars stay where they were, nothing restarts.
 *                     Launch = Now, or the song not playing: song_play (at
 *                     once). A stop drops a jump still waiting. */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
    hx_set_param(h, "song_link_done", "");
}
static void stop(hx_t *h) {
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung after stop");
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);

    /* track 1: clip 0 = 60 on 0 (1 bar), clip 1 = 72 on 0 (1 bar).
     * R1 [0, 32) links clip 0, R2 [32, 64) links clip 1. */
    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 1, 0, 72);
    link1(h, 0, 1, 0);
    link1(h, 32, 1, 1);
    hx_set_param(h, "song_len", "0 32");
    hx_set_param(h, "song_len", "32 32");
    {
        static song_rb_region_t l[SONG_RB_MAX];
        HX_ASSERT(song_regions(h, l) == 2 && l[1].start == 32 && l[1].len == 32, "setup: two 2-bar regions");
    }

    /* ---- Launch 1-bar: the jump waits for the bar ---- */
    hx_set_param(h, "launch_quant", "5");
    song_cap_reset(h);
    song_play_from(h, 0);
    {
        const uint32_t t0 = song_now(h);
        song_run_to(h, t0 + ST(4));
        hx_set_param(h, "song_jump", "32");
        HX_ASSERT(I->song.jump_on && I->song.jump_to == 32, "the jump was not queued");   /* internal: a queued jump has no read-back */
        song_run_to(h, t0 + ST(48) - 1);
        const song_on_t w[] = {{t0, 60}, {t0 + ST(16), 72}, {t0 + ST(32), 72}};
        song_expect(w, 3, "1-bar: R1 to the bar, then R2 from its start on the bar");
        HX_ASSERT(!I->song.jump_on && I->playing && song_rb_pos(h).run == 1, "the jump is done, the song plays on");   /* internal: a queued jump has no read-back */
    }
    stop(h);

    /* ---- Launch 1/4: on the next beat, to a step off the bar ---- */
    hx_set_param(h, "launch_quant", "3");
    song_cap_reset(h);
    song_play_from(h, 0);
    {
        const uint32_t t0 = song_now(h);
        song_run_to(h, t0 + ST(5));
        hx_set_param(h, "song_jump", "44");          /* R2's clip, 12 steps in */
        song_run_to(h, t0 + ST(8) - 1);
        HX_ASSERT(I->song.jump_on, "jumped before the beat");   /* internal: a queued jump has no read-back */
        song_run_to(h, t0 + ST(16) - 1);
        /* the song at 44 on step 8: R2's clip comes round at song step 48 = clock step 12 */
        const song_on_t w[] = {{t0, 60}, {t0 + ST(12), 72}};
        song_expect(w, 2, "1/4: on the beat, the clip's place carried in");
    }
    stop(h);

    /* ---- Launch Now: at once, as song_play ---- */
    hx_set_param(h, "launch_quant", "0");
    song_cap_reset(h);
    song_play_from(h, 0);
    {
        uint32_t t0 = song_now(h);
        song_run_to(h, t0 + ST(4));
        hx_set_param(h, "song_jump", "32");
        HX_ASSERT(!I->song.jump_on, "Now queued the jump");   /* internal: a queued jump has no read-back */
        t0 = song_now(h);
        song_run_to(h, t0 + ST(2));
        HX_ASSERT(song_on_n == 2 && song_ons[1].note == 72, "Now: R2 at once");
    }
    stop(h);

    /* ---- stopped: song_jump plays from there; a stop drops a waiting jump ---- */
    hx_set_param(h, "launch_quant", "5");
    song_cap_reset(h);
    hx_set_param(h, "song_jump", "32");
    HX_ASSERT(I->playing && !I->song.jump_on, "stopped: song_jump did not start the song");   /* internal: a queued jump has no read-back */
    {
        const uint32_t t0 = song_now(h);
        song_run_to(h, t0 + ST(2));
        HX_ASSERT(song_on_n == 1 && song_ons[0].note == 72, "stopped: from R2");
        hx_set_param(h, "song_jump", "0");
        HX_ASSERT(I->song.jump_on, "setup: a jump waits");   /* internal: a queued jump has no read-back */
    }
    stop(h);
    HX_ASSERT(!I->song.jump_on, "the stop left the jump waiting");   /* internal: a queued jump has no read-back */

    hx_destroy(h);
    printf("PASS: a held step's Play waits for the launch grid\n");
    return 0;
}
