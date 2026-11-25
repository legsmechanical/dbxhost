/* tests/test_long_clip_save.c — a grown clip saves and loads whole.
 *
 * A clip grown past 256 steps writes its size (tN cC _cap) before the rest,
 * and every step array for all its steps; a load grows the clip first, then
 * reads into it. Checked on a Session clip and a song row's clip:
 *   - size, loop window, notes past step 256 and past note 512, and a step
 *     condition past step 256 all come back
 *   - a 256-step clip writes no size key (the file is as before)
 *   - loading a project where the clip is 256 steps over an instance where it
 *     was grown puts it back on its grid */
#include "harness.h"
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    clip_t *cl = &inst->tracks[1].clips[0];
    const uint32_t tps = cl->ticks_per_step;

    /* a 256-step clip writes no size */
    hx_set_param(h, "t1_c0_step_5_toggle", "60 100");
    song_save_blob(inst, song_blob);
    HX_ASSERT(!strstr(song_blob, "_cap\""), "a 256-step project writes no size key");

    HX_ASSERT(clip_grow(cl, 4096), "grew");
    hx_set_param(h, "t1_c0_length", "4000");
    cl->loop_start = 64;
    hx_set_param(h, "t1_c0_step_3000_toggle", "64 100");
    hx_set_param(h, "t1_c0_step_4095_toggle", "65 100");
    for (int s = 8; s < 3900; s += 6)                  /* > 512 notes */
        if (s != 3000) clip_insert_note(cl, (uint32_t)s * tps, 6, (uint8_t)(70 + s % 8), 90);
    clip_build_steps_from_notes(cl);
    cl->step_ratchet[3500] = 3;
    cl->step_random[300] = 40;
    const int n = cl->note_count;
    HX_ASSERT(n > MAX_NOTES_PER_CLIP, "control: more than 512 notes");
    /* a song row's clip, grown too */
    hid_row_ensure(inst, 1);
    inst->song.rg[2][0] = (song_rg_t){ .start = 0, .len = 16 * 64, .row = 1, .loop = 0 };
    inst->song.rg_n[2] = 1;
    clip_t *rc = &inst->tracks[2].clips[CLIP_HID0 + 1];
    HX_ASSERT(clip_grow(rc, 1024), "the song row's clip grew");
    hx_set_param(h, "t2_c18_length", "1024");
    hx_set_param(h, "t2_c18_step_900_toggle", "72 100");

    song_save_blob(inst, song_blob);
    HX_ASSERT(strstr(song_blob, "\"t1c0_cap\":4096") && strstr(song_blob, "\"t2c18_cap\":1024"),
              "a grown clip writes its size");
    hx_destroy(h);

    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    song_load_blob(inst, song_blob);
    cl = &inst->tracks[1].clips[0];
    HX_ASSERT(cl->ext && cl->cap == 4096 && clip_bound_ok(cl), "loaded: grown to 4,096 steps");
    HX_ASSERT(cl->length == 4000 && cl->loop_start == 64, "its loop window came back");
    HX_ASSERT(cl->note_count == n, "every note came back, more than 512");
    HX_ASSERT(cl->steps[3000] && cl->step_notes[3000][0] == 64 && cl->steps[4095] && cl->step_notes[4095][0] == 65,
              "notes at steps 3,000 and 4,095");
    HX_ASSERT(cl->step_ratchet[3500] == 3 && cl->step_random[300] == 40, "step conditions past 256");
    rc = &inst->tracks[2].clips[CLIP_HID0 + 1];
    HX_ASSERT(rc->ext && rc->cap == 1024 && rc->length == 1024 && rc->steps[900] && rc->step_notes[900][0] == 72,
              "the song row's clip came back grown, with its step 900");

    /* a 256-step project over a grown clip: back on its grid */
    {
        static char small[1 << 16];
        hx_destroy(h);
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c0_step_2_toggle", "61 100");
        song_save_blob(inst, small);
        hx_destroy(h);
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        song_load_blob(inst, song_blob);
        HX_ASSERT(inst->tracks[1].clips[0].ext, "control: grown");
        seq8_clear_state(inst);                       /* what state_load does before it loads */
        song_load_blob(inst, small);
        hx_render(h, 2);
        cl = &inst->tracks[1].clips[0];
        if (getenv("LS_DUMP")) printf("ext=%p cap=%u bound=%d s2=%d s5=%d\n", cl->ext, cl->cap, clip_bound_ok(cl), cl->steps[2], cl->steps[5]);
        HX_ASSERT(!cl->ext && cl->cap == SEQ_STEPS && clip_bound_ok(cl) && cl->steps[2] && !cl->steps[5],
                  "loading a 256-step project put the clip back on its grid");
    }
    /* each on its own: the reset lets a grown clip go; so does a load without it */
    {
        clip_t *x = &inst->tracks[4].clips[3];
        HX_ASSERT(clip_grow(x, 1024), "control: grown");
        seq8_clear_state(inst);
        hx_render(h, 1);
        HX_ASSERT(!x->ext && x->cap == SEQ_STEPS && clip_bound_ok(x), "Clear lets a grown clip's block go");
        static char small2[1 << 16];
        song_save_blob(inst, small2);
        HX_ASSERT(clip_grow(x, 1024), "control: grown again");
        song_load_blob(inst, small2);                  /* no reset first */
        HX_ASSERT(!x->ext && x->cap == SEQ_STEPS && clip_bound_ok(x), "a load where the clip is 256 steps shrinks it");
    }
    hx_destroy(h);
    printf("PASS: long clip save (size, window, notes past 256 / 512, conditions, a song row's clip; "
           "no size key at 256; a smaller project shrinks it back)\n");
    return 0;
}
