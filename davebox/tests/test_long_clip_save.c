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

/* track t's region count, as song_rg_<t> reads it */
static int rg_count(hx_t *h, int t) {
    static song_rb_entry_t e[SONG_RB_MAX];
    return song_entries(h, t, e);
}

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
    inst->song.rg[2][0] = (song_rg_t){ .row = 1, .id = 1 };   /* internal: fixture — a region poked in to own the row, the clip's save is what is tested */
    inst->song.rg_n[2] = 1;   /* internal: fixture — a region poked in to own the row, the clip's save is what is tested */
    inst->song.sr[0] = (song_sr_t){ .start = 0, .len = 16 * 64, .id = 1, .flags = SONG_SR_UNIQUE, .tracks = 1u << 2 };   /* internal: fixture — its song-wide region */
    inst->song.sr_n = 1;   /* internal: fixture — its song-wide region */
    song_store_index(&inst->song);   /* internal: fixture — the store's region index, as the store keeps it */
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
    /* the real state_load (a new project: no file) lets a grown Session clip go */
    {
        clip_t *x = &inst->tracks[3].clips[1];
        HX_ASSERT(clip_grow(x, 4096), "control: grown");
        hx_set_param(h, "state_load", "0b0b0b0b-0000-4000-8000-00000000c0de");
        hx_render(h, 1);
        HX_ASSERT(!x->ext && x->cap == SEQ_STEPS && clip_bound_ok(x), "a new project: the grown clip is back on its grid");
        static char fresh[1 << 16];
        song_save_blob(inst, fresh);
        HX_ASSERT(!strstr(fresh, "_cap\""), "...and the new project saves no size key");
    }
    hx_destroy(h);

    /* reloading a project whose regions take more than half the budget: every one grows */
    {
        static char big[1 << 22];
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        const int rows = 50;                       /* ~1.1 MB each: ~57 MB of the 96 */
        for (int r = 0; r < rows; r++) hid_row_ensure(inst, r);
        for (int r = 0; r < rows; r++)
            inst->song.rg[r % NUM_TRACKS][r / NUM_TRACKS] = (song_rg_t){ .row = (uint8_t)r,   /* internal: fixture — 50 grown regions poked in, the reload's budget is what is tested */
                                                                          .id = (uint8_t)(r / NUM_TRACKS + 1) };
        for (int k = 0; k * NUM_TRACKS < rows; k++) {   /* internal: fixture — their song-wide regions */
            inst->song.sr[k] = (song_sr_t){ .start = (uint32_t)k * 1024u, .len = 1024, .id = (uint8_t)(k + 1), .flags = SONG_SR_UNIQUE };
            inst->song.sr_n = (uint8_t)(k + 1);
        }
        song_store_index(&inst->song);   /* internal: fixture — the store's region index, as the store keeps it */
        for (int t = 0; t < NUM_TRACKS; t++) inst->song.rg_n[t] = (uint8_t)((rows - t + NUM_TRACKS - 1) / NUM_TRACKS);   /* internal: fixture — 50 grown regions poked in, the reload's budget is what is tested */
        int grown = 0;
        for (int r = 0; r < rows; r++) {
            clip_t *x = &inst->tracks[r % NUM_TRACKS].clips[CLIP_HID0 + r];
            if (clip_grow(x, CLIP_CAP_MAX)) { grown++; x->length = CLIP_CAP_MAX; clip_insert_note(x, 16000u * x->ticks_per_step, 6, 60, 100); }
        }
        HX_ASSERT(grown == rows, "control: all 50 grown");
        song_save_blob(inst, big);
        song_reset(inst);                          /* a reload: the old rows let go first */
        song_load_blob(inst, big);
        int back = 0;
        for (int r = 0; r < rows; r++) {
            const clip_t *x = &inst->tracks[r % NUM_TRACKS].clips[CLIP_HID0 + r];
            if (x->ext && x->cap == CLIP_CAP_MAX && x->note_count == 1) back++;
        }
        if (getenv("LS_DUMP")) printf("back=%d await=%d full=%d bytes=%zu rgn0=%d\n", back, inst->load_short, inst->cb_full, g_cb_bytes, rg_count(h, 0));
        HX_ASSERT(back == rows && !inst->load_short, "reloaded: every region grown again, saving still on");
        hx_destroy(h);
    }
    /* a load the budget cannot hold: cut to 256 steps, and saving turned off */
    {
        static char blob2[1 << 18];
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        HX_ASSERT(clip_grow(&inst->tracks[1].clips[0], 4096), "control: grown");
        song_save_blob(inst, blob2);
        hx_destroy(h);
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        const size_t saved_budget = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 4096;   /* nothing more fits */
        song_load_blob(inst, blob2);
        g_cb_budget = saved_budget;
        HX_ASSERT(!inst->tracks[1].clips[0].ext && inst->cb_full && inst->load_short && !inst->awaiting_select,
                  "refused: loaded at 256 steps, the song says it is full, saving stays off");
        {   char v[16] = "";
            hx_get_param(h, "load_short_t", v, sizeof v);
            HX_ASSERT(!strcmp(v, "1"), "the load names the track it cut (index 1)");
        }
        hx_destroy(h);
    }
    /* a size key on a song row this track has no region on is not honoured */
    {
        static char blob3[1 << 18];
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        hid_row_ensure(inst, 1);
        inst->song.rg[2][0] = (song_rg_t){ .row = 1, .id = 1 };   /* internal: fixture — a region poked in to own the row, the clip's save is what is tested */
        inst->song.rg_n[2] = 1;   /* internal: fixture — a region poked in to own the row, the clip's save is what is tested */
        inst->song.sr[0] = (song_sr_t){ .start = 0, .len = 64, .id = 1, .flags = SONG_SR_UNIQUE, .tracks = 1u << 2 };   /* internal: fixture — its song-wide region (the entry's span) */
        inst->song.sr_n = 1;   /* internal: fixture — its song-wide region */
        song_store_index(&inst->song);   /* internal: fixture — the store's region index, as the store keeps it */
        hx_set_param(h, "t2_c18_step_3_toggle", "60 100");   /* a region on an empty clip is dropped */
        song_save_blob(inst, blob3);
        if (getenv("LS_DUMP")) { const char *g = strstr(blob3, "\"sgr\""); printf("sgr=%.80s\n", g ? g : "(none)"); }
        char *at = strstr(blob3, "\"t2c18_len\"");
        HX_ASSERT(at, "control: the row's clip is in the file");
        static const char key[] = "\"t0c18_cap\":1024,";
        const size_t kl = sizeof key - 1;
        memmove(at + kl, at, strlen(at) + 1);          /* splice a foreign size key in before it */
        memcpy(at, key, kl);
        hx_destroy(h);
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        song_load_blob(inst, blob3);
        if (getenv("LS_DUMP")) printf("inited=%d ext=%p rg_n2=%d found=%d\n", hid_row_inited(inst, CLIP_HID0 + 1), inst->tracks[0].clips[CLIP_HID0 + 1].ext, rg_count(h, 2), strstr(blob3, "t0c18_cap") != NULL);
        HX_ASSERT(hid_row_inited(inst, CLIP_HID0 + 1) && !inst->tracks[0].clips[CLIP_HID0 + 1].ext,
                  "track 1 owns no region on row 2: its size key there is ignored");
        hx_destroy(h);
    }
    printf("PASS: long clip save (size, window, notes past 256 / 512, conditions, a song row's clip; "
           "no size key at 256; a smaller project shrinks it back)\n");
    return 0;
}
