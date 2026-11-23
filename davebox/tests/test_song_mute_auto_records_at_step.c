/* tests/test_song_mute_auto_records_at_step.c — with Record on, a mute or solo
 * press is stored at the nearest step of the playing section. Without it, or
 * with the song not running, nothing is stored. */
#include "song_test_util.h"

#define EV(i) (inst->song.ms[i])
#define BITS(t, kind, v) ((t) << 2 | (kind) << 1 | (v))

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_fill(h, 3);
    for (int i = 0; i < 3; i++) { char k[16]; snprintf(k, sizeof k, "song_b%d", i); hx_set_param(h, k, "2"); }

    /* Record off: a press changes the mute and stores nothing */
    song_play_from(h, 0);
    song_run_to(h, 5 * TICKS_PER_STEP + 2);
    hx_set_param(h, "t1_mute", "1");
    HX_ASSERT(inst->mute[1] && inst->song.ms_n == 0, "Record off stored an event");
    hx_set_param(h, "t1_mute", "0");

    /* the first half of a step is that step */
    hx_set_param(h, "song_rec", "1");
    hx_set_param(h, "t2_mute", "1");   /* the state to keep as the base is below */
    HX_ASSERT(inst->song.ms_n == 1, "not stored");
    HX_ASSERT(EV(0).sec == 0 && EV(0).step == 5 && EV(0).bits == BITS(2, 0, 1), "wrong event");
    HX_ASSERT(inst->song.ms_base_mute == 0, "the base holds the press itself");
    HX_ASSERT(inst->song.run == SONG_RUNNING, "a recorded mute ended the song");

    /* the second half is the next step */
    song_run_to(h, 7 * TICKS_PER_STEP + TICKS_PER_STEP / 2 + 1);
    hx_set_param(h, "t2_mute", "0");
    HX_ASSERT(inst->song.ms_n == 2 && EV(1).step == 8 && EV(1).bits == BITS(2, 0, 0), "not rounded to step 8");

    /* a press that changes nothing stores nothing */
    hx_set_param(h, "t2_mute", "0");
    HX_ASSERT(inst->song.ms_n == 2, "a no-op press was stored");

    /* a step in the next section is stored against that section */
    song_run_to(h, 2 * SONG_BAR + 3 * TICKS_PER_STEP + 1);
    hx_set_param(h, "t3_solo", "1");
    HX_ASSERT(inst->song.ms_n == 3 && EV(2).sec == 1 && EV(2).step == 3 && EV(2).bits == BITS(3, 1, 1),
              "the section's own step");

    /* a solo also stores what it takes away */
    song_run_to(h, 2 * SONG_BAR + 6 * TICKS_PER_STEP + 1);
    hx_set_param(h, "t5_solo", "1");
    HX_ASSERT(inst->song.ms_n == 5, "an exclusive solo stored one event");
    HX_ASSERT(EV(3).bits == BITS(3, 1, 0) && EV(4).bits == BITS(5, 1, 1), "the un-solo and the solo");

    /* muting a soloed track stores both; its solo on this step is replaced */
    hx_set_param(h, "t5_mute", "1");
    HX_ASSERT(inst->song.ms_n == 6, "mute of a soloed track");
    HX_ASSERT(EV(4).bits == BITS(5, 1, 0) && EV(5).bits == BITS(5, 0, 1), "the solo off and the mute");
    HX_ASSERT(!inst->solo[5] && inst->mute[5], "control: the mute took");

    /* the same step, track and kind: replaced, not doubled */
    hx_set_param(h, "t5_mute", "0");
    HX_ASSERT(inst->song.ms_n == 6 && EV(5).bits == BITS(5, 0, 0), "a second press on one step added an event");

    /* a press on the section's last step's far half stays in the section */
    song_run_to(h, 4 * SONG_BAR - TICKS_PER_STEP + TICKS_PER_STEP / 2 + 1);
    {
        int n = inst->song.ms_n;
        hx_set_param(h, "t6_mute", "1");
        HX_ASSERT(inst->song.ms_n == n + 1, "not stored");
        HX_ASSERT(EV(n).sec == 1 && EV(n).step == 31, "rounded out of its section");
    }

    /* an ended song records nothing */
    hx_set_param(h, "t1_launch_clip", "2");
    {
        int n = inst->song.ms_n;
        hx_set_param(h, "t7_mute", "1");
        HX_ASSERT(inst->song.ms_n == n, "an ended song recorded");
    }

    /* Stop turns Record off */
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!inst->song.rec, "Stop left Record on");

    /* the cap: refused, reported, the mute itself still happens */
    hx_set_param(h, "song_ms_clear", "1");
    HX_ASSERT(inst->song.ms_n == 0, "clear");
    inst->song.ms_n = SONG_MS_MAX;
    for (int i = 0; i < SONG_MS_MAX; i++) { inst->song.ms[i].sec = 2; inst->song.ms[i].step = 0; inst->song.ms[i].bits = 0; }
    hx_set_param(h, "song_rec", "1");
    song_play_from(h, 0);
    song_run_to(h, 3 * TICKS_PER_STEP + 1);
    hx_set_param(h, "t4_mute", "1");
    HX_ASSERT(inst->song.ms_n == SONG_MS_MAX && inst->song.ms_full, "the cap");
    HX_ASSERT(inst->mute[4], "a full store blocked the mute");
    {
        char v[48];
        hx_get_param(h, "song_ms", v, sizeof v);
        HX_ASSERT(!strncmp(v, "512 1 1", 7), "song_ms reports the cap");
    }
    hx_set_param(h, "song_ms_clear", "1");
    HX_ASSERT(!inst->song.ms_full, "clear keeps the full flag");
    hx_set_param(h, "transport", "stop");
    hx_destroy(h);
    printf("PASS: mute and solo record at their step\n");
    return 0;
}
