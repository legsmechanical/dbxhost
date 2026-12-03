/* tests/test_song_mode.c — SONG MODE (dsp/seq8_song.c).
 *
 * A song is ONE CLIP CHAIN PER TRACK, each step a clip and a number of bars.
 * These pin the things that make it a feature rather than a list:
 *
 *  1. The chains are INDEPENDENT: two tracks with different lengths advance on
 *     their own bar counts and wrap at their own ends, on the sequencer's own
 *     bar boundary (global_tick % 16) — so a 2-bar chain and a 2-step 1-bar
 *     chain are out of phase after bar 1 and back together after bar 2.
 *  2. Loop OFF parks each chain on its last step as it runs out, keeping that
 *     clip playing; song_end is the aggregate and only says so once every
 *     chain with steps has parked.
 *  3. A track with no steps is left alone: the song never launches it.
 *  4. A step naming the clip the track already plays is a longer stay, not a
 *     relaunch.
 *  5. No song = no change, and the whole song is SAVED (sparse keys, no version
 *     bump) and LOADED back with its chains, toggles and clamps.
 */
#include "harness.h"
#include <unistd.h>

/* Tracks 1 and 2 each hold notes in clips 0/1/2, so a step change is visible as
 * a change of active_clip (and of the note that plays). */
static hx_t *rig(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    HX_NO_LEAD(h);
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    hx_set_param(h, "t1_c1_step_0_toggle", "62 100");
    hx_set_param(h, "t1_c2_step_0_toggle", "64 100");
    hx_set_param(h, "t2_c0_step_0_toggle", "65 100");
    hx_set_param(h, "t2_c1_step_0_toggle", "67 100");
    hx_set_param(h, "t2_c2_step_0_toggle", "69 100");
    return h;
}

/* Render one frame at a time PAST `tick`. The bar boundary at `tick` is
 * processed by the first tick that carries it, and global_tick is incremented
 * at the END of a tick — so stopping at "global_tick >= tick" reads the state
 * from before the boundary ran. One step past is the state the user hears. */
static void render_to(hx_t *h, seq8_instance_t *I, uint32_t tick) {
    int guard = 0;
    while (I->global_tick <= tick && guard++ < 40000) hx_render(h, 1);
    HX_ASSERT(I->global_tick == tick + 1, "rig: the transport never reached the expected step");
}

int main(void) {
    /* ---- 1. Two chains, different lengths, advancing independently ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "song_set", "1 0 0 2");   /* T1: one step, clip 1, 2 bars */
        hx_set_param(h, "song_set", "2 0 1 1");   /* T2: step 1, clip 2, 1 bar */
        hx_set_param(h, "song_set", "2 1 2 1");   /*     step 2, clip 3, 1 bar */
        HX_ASSERT(I->song_len[1] == 1 && I->song_len[2] == 2, "each track has its own chain");
        HX_ASSERT(I->song_loop == 1, "Loop is armed by default");
        hx_set_param(h, "song_mode", "1");
        hx_set_param(h, "transport", "play");

        HX_ASSERT(I->playing && I->song_on, "rig: playing with song mode on");
        HX_ASSERT(I->tracks[1].active_clip == 0 && I->tracks[2].active_clip == 1,
                  "every chain starts on its own step 1");
        HX_ASSERT(I->song_pos[1] == 0 && I->song_bar[1] == 0, "T1 at step 1, bar 1");
        HX_ASSERT(I->song_pos[2] == 0 && I->song_bar[2] == 0, "T2 at step 1, bar 1");

        render_to(h, I, 16);                     /* bar 2: T1 still on its 2-bar step */
        HX_ASSERT(I->song_pos[1] == 0 && I->song_bar[1] == 1,
                  "a 2-bar step still plays its own clip on bar 2");
        HX_ASSERT(I->tracks[1].active_clip == 0, "...and T1's clip is unchanged");
        HX_ASSERT(I->song_pos[2] == 1 && I->song_bar[2] == 0,
                  "T2 moved to its own step 2 while T1 stayed");
        HX_ASSERT(I->tracks[2].active_clip == 2, "...playing T2's step 2 clip");

        /* The live half the SONG screen reads: 18 values at the END of the
         * snapshot — on, end, then each track's step, then each track's bar. */
        {
            char sn[2048];
            char *tok[128];
            int nt = 0;
            HX_ASSERT(hx_get_param(h, "state_snapshot", sn, (int)sizeof(sn)) > 0,
                      "state_snapshot answers");
            tok[nt] = strtok(sn, " ");
            while (tok[nt] && nt < 127) tok[++nt] = strtok(NULL, " ");
            HX_ASSERT(nt == 87, "the snapshot ends with the song's 18 values");
            HX_ASSERT(atoi(tok[69]) == 1, "[69] = song mode on");
            HX_ASSERT(atoi(tok[70]) == 0, "[70] = the song has not played out");
            HX_ASSERT(atoi(tok[71 + 1]) == 0 && atoi(tok[71 + 2]) == 1,
                      "[71..78] = each track's step");
            HX_ASSERT(atoi(tok[79 + 1]) == 1 && atoi(tok[79 + 2]) == 0,
                      "[79..86] = each track's bar in its step");
        }

        render_to(h, I, 32);                     /* bar 3: T1 wraps, T2 wraps */
        HX_ASSERT(I->song_pos[1] == 0 && I->song_bar[1] == 0, "T1's single step wraps to itself");
        HX_ASSERT(I->tracks[1].active_clip == 0, "...on the clip it was already playing");
        HX_ASSERT(I->tracks[1].clip_playing && !I->tracks[1].pending_page_stop,
                  "...left running: a repeated clip is a longer stay, not a relaunch");
        HX_ASSERT(I->song_pos[2] == 0, "T2's chain wraps to its step 1");
        HX_ASSERT(I->tracks[2].active_clip == 1, "...and launches T2's step 1 clip again");
        hx_destroy(h);
    }

    /* ---- 2. Loop off parks each chain on its own end ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "song_loop", "0");
        hx_set_param(h, "song_set", "1 0 0 1");   /* T1: 1 bar  -> parks first */
        hx_set_param(h, "song_set", "2 0 3 2");   /* T2: 2 bars -> parks later */
        hx_set_param(h, "song_mode", "1");
        hx_set_param(h, "transport", "play");

        render_to(h, I, 16);
        HX_ASSERT(I->song_parked[1] == 1, "the 1-bar chain parks after its bar");
        HX_ASSERT(I->tracks[1].active_clip == 0 && I->tracks[1].clip_playing,
                  "...keeping its clip playing");
        HX_ASSERT(I->song_parked[2] == 0 && I->song_end == 0,
                  "the longer chain is still running, so the song is not over");

        render_to(h, I, 32);
        HX_ASSERT(I->song_parked[2] == 1, "the 2-bar chain parks after its second bar");
        HX_ASSERT(I->tracks[2].active_clip == 3 && I->tracks[2].clip_playing,
                  "...and keeps its own clip playing");
        HX_ASSERT(I->song_end == 1, "the song is over once every chain has parked");

        render_to(h, I, 96);
        HX_ASSERT(I->song_end == 1 && I->song_parked[1] && I->song_parked[2],
                  "...and stays parked");

        /* Re-arming Loop lets every parked chain run again from where it sits. */
        hx_set_param(h, "song_loop", "1");
        HX_ASSERT(I->song_end == 0 && !I->song_parked[1] && !I->song_parked[2],
                  "Loop on clears every parked chain");
        render_to(h, I, 112);
        HX_ASSERT(I->song_pos[1] == 0 && I->song_bar[1] == 0, "T1 loops again from its step");
        hx_destroy(h);
    }

    /* ---- 3. A track with no chain is left alone ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "song_set", "2 0 4 1");   /* only T2 has a chain */
        /* The player launches T1 on a clip of their own FIRST, with the song
         * off, so "left alone" means left on that clip — not on the default. */
        hx_set_param(h, "transport", "play");
        hx_set_param(h, "t1_launch_clip", "5");
        render_to(h, I, 16);
        HX_ASSERT(I->tracks[1].active_clip == 5, "rig: T1 is playing clip 6 by hand");

        hx_set_param(h, "song_mode", "1");
        HX_ASSERT(I->tracks[1].active_clip == 5, "an empty chain does not move its track");
        render_to(h, I, 32);
        HX_ASSERT(I->tracks[1].active_clip == 5 && I->tracks[1].queued_clip == -1
                  && !I->tracks[1].pending_page_stop,
                  "the song never queues a clip on a track it does not arrange");
        hx_destroy(h);
    }

    /* ---- 4. An empty song changes nothing ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "song_mode", "1");
        HX_ASSERT(!song_any_len(I), "no steps anywhere");
        hx_set_param(h, "transport", "play");
        render_to(h, I, 40);
        HX_ASSERT(I->tracks[1].active_clip == 0 && I->song_end == 0,
                  "an empty song leaves the transport alone");
        hx_set_param(h, "song_mode", "0");
        HX_ASSERT(I->song_on == 0, "song mode off");
        hx_destroy(h);
    }

    /* ---- 5. The edit surface: append, clamp, delete, clear one track ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "song_set", "1 0 0 0");     /* bars 0 clamps to 1 */
        HX_ASSERT(I->song_len[1] == 1 && I->song_bars[1][0] == 1,
                  "a step is at least one bar");
        hx_set_param(h, "song_set", "1 1 99 99");   /* clip and bars clamp */
        HX_ASSERT(I->song_len[1] == 2 && I->song_clip[1][1] == 15, "a clip clamps to the last one");
        HX_ASSERT(I->song_bars[1][1] == 64, "bars clamp to the longest step");
        hx_set_param(h, "song_set", "1 2 4 2");
        HX_ASSERT(I->song_len[1] == 3, "idx == len appends");
        hx_set_param(h, "song_set", "2 0 7 1");     /* a second track's chain */
        hx_set_param(h, "song_del", "1 1");
        HX_ASSERT(I->song_len[1] == 2 && I->song_clip[1][1] == 4,
                  "delete closes that chain up, keeping the order");
        HX_ASSERT(I->song_len[2] == 1, "...and leaves the other track's chain alone");

        hx_set_param(h, "song_clear", "1");
        HX_ASSERT(I->song_len[1] == 0 && I->song_len[2] == 1,
                  "clearing a track empties only that chain");
        hx_set_param(h, "song_clear", "all");
        HX_ASSERT(!song_any_len(I), "clearing the song empties every chain");

        /* The readback the SONG screen draws from. */
        hx_set_param(h, "song_set", "2 0 3 4");
        char buf[512];
        int n = hx_get_param(h, "song_state", buf, (int)sizeof(buf));
        HX_ASSERT(n > 0, "song_state answers");
        HX_ASSERT(strncmp(buf, "0 1 0", 5) == 0, "song_state begins on loop end");
        /* SUSPEND rides the header as its fourth field and leaves every chain
         * exactly where it is: the screen reads the flag back and freezes the
         * pads on it. */
        hx_set_param(h, "song_suspend", "1");
        n = hx_get_param(h, "song_state", buf, (int)sizeof(buf));
        HX_ASSERT(n > 0 && strncmp(buf, "0 1 0 1", 7) == 0,
                  "song_state reports suspend in its header");
        HX_ASSERT(I->song_suspend == 1, "the engine holds the flag");
        hx_set_param(h, "song_suspend", "0");
        n = hx_get_param(h, "song_state", buf, (int)sizeof(buf));
        HX_ASSERT(n > 0 && strncmp(buf, "0 1 0 0", 7) == 0 && I->song_suspend == 0,
                  "song_state clears suspend");
        HX_ASSERT(strstr(buf, "|0 0 0 0|1 0 0 0 3:4|") != NULL,
                  "song_state groups every track's chain behind a '|'");
        hx_destroy(h);
    }

    /* ---- 6. Saved with the project, loaded back ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "song_set", "1 0 0 2");
        hx_set_param(h, "song_set", "1 1 5 7");
        hx_set_param(h, "song_set", "2 0 3 1");
        hx_set_param(h, "song_loop", "0");
        hx_set_param(h, "song_mode", "1");
        hx_set_param(h, "bpm", "137");          /* idempotent re-dirty: serialize */

        static char buf[65536];
        int n = hx_get_param(h, "state_full", buf, (int)sizeof(buf));
        HX_ASSERT(n > 0, "state_full empty");
        HX_ASSERT(strstr(buf, "\"sgn\":\"0 2 1 0 0 0 0 0\"") != NULL,
                  "every track's chain length is saved");
        HX_ASSERT(strstr(buf, "\"sgs1\":\"0:2 5:7\"") != NULL, "T1's steps are saved");
        HX_ASSERT(strstr(buf, "\"sgs2\":\"3:1\"") != NULL, "T2's steps are saved");
        HX_ASSERT(strstr(buf, "\"sgon\":1") != NULL, "song mode is saved");
        HX_ASSERT(strstr(buf, "\"sglp\":0") != NULL, "Loop off is saved (its default is on)");

        char tmp[256];
        snprintf(tmp, sizeof(tmp), "/tmp/hx_song_%d.json", (int)getpid());
        FILE *wf = fopen(tmp, "w");
        HX_ASSERT(wf && fwrite(buf, 1, (size_t)n, wf) == (size_t)n, "tmp write failed");
        fclose(wf);
        hx_destroy(h);

        h = hx_create(NULL);
        HX_ASSERT(h, "second create failed");
        I = (seq8_instance_t *)h->inst;
        strncpy(I->state_path, tmp, sizeof(I->state_path) - 1);
        I->state_path[sizeof(I->state_path) - 1] = '\0';
        seq8_load_state(I);
        remove(tmp);

        HX_ASSERT(I->song_len[1] == 2, "T1's chain loads back");
        HX_ASSERT(I->song_clip[1][0] == 0 && I->song_bars[1][0] == 2, "T1's step 1 loads");
        HX_ASSERT(I->song_clip[1][1] == 5 && I->song_bars[1][1] == 7, "T1's step 2 loads");
        HX_ASSERT(I->song_len[2] == 1 && I->song_clip[2][0] == 3, "T2's chain loads back");
        HX_ASSERT(I->song_len[0] == 0, "...and a track with no chain stays empty");
        HX_ASSERT(I->song_on == 1 && I->song_loop == 0, "both toggles load");
        HX_ASSERT(I->song_pos[1] == 0 && I->song_bar[1] == 0 && I->song_end == 0,
                  "a loaded song starts every chain at its first step");
        hx_destroy(h);
    }

    /* ---- 7. A project written before songs existed ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "bpm", "120");
        static char buf[65536];
        int n = hx_get_param(h, "state_full", buf, (int)sizeof(buf));
        HX_ASSERT(n > 0, "state_full empty");
        HX_ASSERT(strstr(buf, "\"sgs") == NULL, "an empty song writes no keys at all");

        char tmp[256];
        snprintf(tmp, sizeof(tmp), "/tmp/hx_nosong_%d.json", (int)getpid());
        FILE *wf = fopen(tmp, "w");
        HX_ASSERT(wf && fwrite(buf, 1, (size_t)n, wf) == (size_t)n, "tmp write failed");
        fclose(wf);
        hx_destroy(h);

        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        strncpy(I->state_path, tmp, sizeof(I->state_path) - 1);
        I->state_path[sizeof(I->state_path) - 1] = '\0';
        seq8_load_state(I);
        remove(tmp);
        HX_ASSERT(!song_any_len(I) && I->song_on == 0, "no song keys: no song, off");
        HX_ASSERT(I->song_loop == 1, "Loop defaults on for a project with no song");
        hx_destroy(h);
    }

    /* ---- 8. SUSPEND holds the bar count, and switching it off puts each track
     *         back on the step it was holding ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "song_set", "1 0 0 1");   /* T1: clip 1, 1 bar */
        hx_set_param(h, "song_set", "1 1 1 1");   /*     clip 2, 1 bar */
        hx_set_param(h, "song_set", "1 2 2 1");   /*     clip 3, 1 bar */
        hx_set_param(h, "song_mode", "1");
        hx_set_param(h, "transport", "play");

        render_to(h, I, 16);                       /* bar 2: onto step 2 */
        HX_ASSERT(I->song_pos[1] == 1 && I->song_bar[1] == 0, "rig: T1 is on its step 2");
        HX_ASSERT(I->tracks[1].active_clip == 1 && I->tracks[1].clip_playing,
                  "rig: playing step 2's clip");
        HX_ASSERT(I->song_suspend == 0, "rig: not suspended");

        hx_set_param(h, "song_suspend", "1");
        HX_ASSERT(I->playing, "suspending does not stop the transport");
        render_to(h, I, 48);                       /* two more bar lines pass */
        HX_ASSERT(I->song_pos[1] == 1 && I->song_bar[1] == 0,
                  "a suspended chain does not count its bar");
        HX_ASSERT(I->tracks[1].active_clip == 1 && I->tracks[1].queued_clip == -1
                  && !I->tracks[1].pending_page_stop,
                  "...and never queues the next step's clip");
        HX_ASSERT(I->tracks[1].clip_playing, "...so the held step keeps playing");

        render_to(h, I, 64);                       /* four bar lines in all */
        HX_ASSERT(I->song_pos[1] == 1 && I->song_bar[1] == 0,
                  "it is still exactly where it was suspended, bars included");
        HX_ASSERT(I->song_end == 0, "a suspended chain has not played out");

        /* MEANWHILE the player takes the track by hand — the whole point of
         * suspending — so resuming has to take it BACK, not just stop skipping. */
        hx_set_param(h, "t1_launch_clip", "5");
        render_to(h, I, 80);
        HX_ASSERT(I->tracks[1].active_clip == 5, "rig: the player took T1 while suspended");
        HX_ASSERT(I->song_pos[1] == 1, "...and the song did not fight for it");

        /* Switching it off puts the track back on the HELD step, on its clip,
         * and that step gets the bar the resume landed in — the boundary at 96
         * is not one of its bars, so it is still there afterwards. */
        hx_set_param(h, "song_suspend", "0");
        HX_ASSERT(I->song_pos[1] == 1, "resuming does not skip the held step");
        HX_ASSERT(I->tracks[1].queued_clip == 1,
                  "resuming re-arms the held step's clip on the track it was taken from");
        render_to(h, I, 96);                       /* the next bar line */
        HX_ASSERT(I->tracks[1].active_clip == 1 && I->tracks[1].queued_clip == -1,
                  "the song takes the track back on its held step's clip");
        HX_ASSERT(I->song_pos[1] == 1 && I->song_bar[1] == 0,
                  "the held step keeps the bar the resume landed in");
        /* ⚠ THE SKIP BAR IS STILL A LIVE BAR: counting it as a parked one made
         * the aggregate say END on the very bar the resume landed in, which the
         * SONG screen showed on the device (2026-12-03). */
        HX_ASSERT(I->song_end == 0, "the bar a resume lands in is not the end of the song");

        render_to(h, I, 112);                      /* ITS bar, then the next step */
        HX_ASSERT(I->song_pos[1] == 2 && I->song_bar[1] == 0,
                  "resuming continues from the held step, not from the top");
        HX_ASSERT(I->tracks[1].active_clip == 2,
                  "...and the step after it is the clip it launches");

        render_to(h, I, 128);                      /* and the chain carries on */
        HX_ASSERT(I->song_pos[1] == 0, "the chain keeps running after the resume");
        hx_destroy(h);
    }

    printf("PASS: song_mode (per-track chains, independence, park, empty, edits, suspend/resume, save/load)\n");
    return 0;
}
