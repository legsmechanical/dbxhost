/* tests/test_lazy_lanes_shared_readonly.c — nothing may ever write through a
 * shared empty drum lane.
 *
 * Under SEQ8_TESTING the 32 shared lanes (g_drum_empty) sit on their own pages
 * and are mprotect()ed read-only, so a stray write anywhere in the engine is a
 * SIGSEGV here, not silent corruption of every drum clip in the instance.
 *
 *   0. POSITIVE CONTROL: a child process that writes to a shared lane dies of
 *      a signal — proving the protection is live, so a pass below means
 *      something.
 *   1. every drum verb domain whose effect on an empty lane is nothing —
 *      render (tick advance, note-on, window snap), transport start / stop /
 *      restart / follow, launch, lane mute / solo / copy, all-lanes transforms
 *      at their identity values (a page copy grows the window, so it is a
 *      write), clear / reset / row clear, row and clip copy
 *      and cut of empty clips, undo / redo, the getters, the serialiser, the
 *      remote-UI snapshot — runs against clips with no owned lane: no crash,
 *      and still no lane owned afterwards;
 *   2. then the domains that DO write (note add, all-lanes length, a bake, a
 *      convert round trip, a state load): no crash, and the shared lanes are
 *      still exactly the defaults.
 */
#include "harness.h"
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>

static int owned(const seq8_instance_t *inst, int t) {
    int c, n = 0;
    for (c = 0; c < NUM_CLIPS; c++)
        if (inst->tracks[t].drum_clips[c]) n += __builtin_popcount(inst->tracks[t].drum_clips[c]->real_mask);
    return n;
}

static void sp(hx_t *h, const char *k, const char *v) { hx_set_param(h, k, v); }

/* a domain that must leave every lane unowned: names the key that did not */
static seq8_instance_t *g_ro_inst;
static void sp0(hx_t *h, const char *k, const char *v) {
    hx_set_param(h, k, v);
    if (owned(g_ro_inst, 0) || owned(g_ro_inst, 2)) {
        fprintf(stderr, "FAIL: %s=%s gave an empty lane memory (t0 %d, t2 %d owned)\n",
                k, v, owned(g_ro_inst, 0), owned(g_ro_inst, 2));
        exit(1);
    }
}

int main(void) {
    static char buf[1 << 20];
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;

    /* ---- 0. the protection is live ---- */
    {
        pid_t pid = fork();
        HX_ASSERT(pid >= 0, "fork failed");
        if (pid == 0) {
            ((volatile drum_lane_t *)&g_drum_empty[0])->midi_note = 1;   /* must fault */
            _exit(0);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        HX_ASSERT(WIFSIGNALED(st), "POSITIVE CONTROL: a write to a shared lane must kill the writer");
    }

    /* tracks 0 and 2 drum, nothing owned (a lane mute is a read of the lane) */
    sp(h, "t0_l0_mute", "0");
    sp(h, "t2_l0_mute", "0");
    HX_ASSERT(inst->tracks[0].pad_mode == PAD_MODE_DRUM && owned(inst, 0) == 0, "t0: drum, no lane owned");
    HX_ASSERT(inst->tracks[2].pad_mode == PAD_MODE_DRUM && owned(inst, 2) == 0, "t2: drum, no lane owned");

    g_ro_inst = inst;
    /* ---- 1. domains that change nothing on an empty lane ---- */
    sp0(h, "transport", "play_focus:0:0");
    hx_render(h, 400);                                  /* tick advance + note-on over 32 empty lanes */
    sp0(h, "t0_launch_clip", "1");
    hx_render(h, 300);
    sp0(h, "launch_scene", "2");
    hx_render(h, 300);
    sp0(h, "t0_l2_mute", "1");  sp(h, "t0_l2_mute", "0");
    sp0(h, "t0_l2_solo", "1");  sp(h, "t0_l2_solo", "0");
    sp0(h, "t0_l4_copy_to", "5");                        /* empty onto empty */
    sp0(h, "t0_l9_repeat_gate_toggle", "2");
    sp0(h, "t0_l9_repeat_nudge", "1 10");
    sp0(h, "t0_all_lanes_playback_dir", "0");
    sp0(h, "t0_all_lanes_playback_audio_reverse", "0");
    sp0(h, "t0_all_lanes_clock_shift", "1");
    sp0(h, "t0_all_lanes_nudge", "1");
    sp0(h, "t0_all_lanes_nudge", "0");
    sp0(h, "t0_all_lanes_crop", "1");
    sp0(h, "t0_all_lanes_length", "16");
    sp0(h, "t0_all_lanes_loop_set", "16");               /* ls 0, len 16 */
    sp0(h, "t0_all_lanes_clip_resolution", "1");          /* 1/16: the default */
    sp0(h, "t0_drum_lanes_qnt", "0");
    sp0(h, "transport", "stop");
    sp0(h, "transport", "play");
    hx_render(h, 200);
    sp0(h, "transport", "stop");
    sp0(h, "t0_c4_drum_clear", "1");
    sp0(h, "t0_c4_drum_reset", "1");
    sp0(h, "row_clear", "5");
    sp0(h, "row_copy", "6 7");
    sp0(h, "row_cut", "8 9");
    sp0(h, "drum_clip_copy", "0 10 2 11");
    sp0(h, "drum_clip_cut", "0 12 2 13");
    sp0(h, "undo_restore", "1");
    sp0(h, "redo_restore", "1");
    sp0(h, "t0_launch_clip", "0");
    hx_get_param(h, "t0_l3_lane_note", buf, sizeof buf);
    hx_get_param(h, "t0_l3_steps", buf, sizeof buf);
    hx_get_param(h, "t0_l3_pfx_snapshot", buf, sizeof buf);
    hx_get_param(h, "t0_drum_meta", buf, sizeof buf);
    hx_get_param(h, "t0_drum_active_lanes", buf, sizeof buf);
    sp(h, "bpm", "120");
    HX_ASSERT(hx_get_param(h, "state_full", buf, sizeof buf) > 0, "the serialiser ran");
    HX_ASSERT(seq8_remote_snapshot(inst, buf, (int)sizeof buf) > 0, "the remote snapshot ran");
    HX_ASSERT(owned(inst, 0) == 0 && owned(inst, 2) == 0,
              "after every no-op domain, still no lane owned on either drum track");

    /* ---- 2. domains that write ---- */
    sp(h, "t0_l3_note_add", "0 100 24");
    sp(h, "t0_all_lanes_length", "24");
    sp(h, "t0_all_lanes_page_copy", "0 1 0");      /* grows the window: a write */
    sp(h, "t2_l1_step_0_toggle", "100");
    sp(h, "t2_l1_clip_length", "8");
    sp(h, "transport", "play_focus:2:0");
    hx_render(h, 600);
    sp(h, "transport", "stop");
    sp(h, "t0_convert_to_melodic", "1");
    sp(h, "t0_convert_to_drum", "1");
    sp(h, "bpm", "120");
    {
        int n = hx_get_param(h, "state_full", buf, sizeof buf);
        HX_ASSERT(n > 0, "state_full");
        char tmp[128];
        snprintf(tmp, sizeof tmp, "/tmp/hx_lazy_ro_%d.json", (int)getpid());
        FILE *f = fopen(tmp, "wb");
        HX_ASSERT(f && fwrite(buf, 1, (size_t)n, f) == (size_t)n, "tmp write");
        fclose(f);
        hx_destroy(h);
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        strncpy(inst->state_path, tmp, sizeof(inst->state_path) - 1);
        seq8_load_state(inst);
        remove(tmp);
        int c, found = 0;
        for (c = 0; c < NUM_CLIPS; c++)
            if (inst->tracks[2].drum_clips[c] && dl_r(inst->tracks[2].drum_clips[c], 1)->clip.length == 8
                && dl_owned(inst->tracks[2].drum_clips[c], 1)) found = 1;
        HX_ASSERT(found, "the load wrote lane 1's length through an owned lane");
    }

    /* the shared lanes are still the defaults */
    {
        int l;
        for (l = 0; l < DRUM_LANES; l++) {
            drum_lane_t d;
            memset(&d, 0, sizeof d);
            drum_lane_defaults(&d, l);
            HX_ASSERT(clip_same(&d.clip, &g_drum_empty[l].clip)
                      && !memcmp(&d.pfx_params, &g_drum_empty[l].pfx_params,
                                 sizeof d - offsetof(drum_lane_t, pfx_params)), "a shared lane changed");
        }
    }

    hx_destroy(h);
    printf("PASS: no domain writes through a shared empty drum lane\n");
    return 0;
}
