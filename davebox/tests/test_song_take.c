/* tests/test_song_take.c — a combined Audio region rendered to ONE file
 * (Josh, 2026-12-02: a region clip pointing at several samples cannot be
 * edited as one clip; "Real time, with progress" where the fast render
 * cannot run).
 *
 *   song_take "T a b |path"   track T over steps [a, b) as the song plays it,
 *                             the slot before its effects (Pre), no other
 *                             track placed, muted or not; offline where the
 *                             host can (the copy runs this same key), real
 *                             time otherwise and when the offline take fails.
 *                             The span loops, so a span that ends the song
 *                             does not stop the transport under the take.
 *   song_au_bake "T id span |path"
 *                             the composite in region id becomes ONE Loop clip
 *                             of that file, exactly `span` steps, at the tempo
 *                             it was taken at; its parts' rows go; refused
 *                             unless the region is still that composite and
 *                             the transport is stopped.
 *   song_comps                the composites still in the song. */
#include "song_test_util.h"
#include <sys/stat.h>
#include <unistd.h>

static void put_le16(FILE *f, int v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put_le32(FILE *f, uint32_t v) { put_le16(f, (int)(v & 0xFFFF)); put_le16(f, (int)(v >> 16)); }
static void write_ramp(const char *path, double secs, int div) {
    FILE *f = fopen(path, "wb");
    uint32_t n = (uint32_t)(44100 * secs), i;
    fwrite("RIFF", 1, 4, f); put_le32(f, 36 + n * 2); fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16); put_le16(f, 1); put_le16(f, 1); put_le32(f, 44100); put_le32(f, 88200);
    put_le16(f, 2); put_le16(f, 16);
    fwrite("data", 1, 4, f); put_le32(f, n * 2);
    for (i = 0; i < n; i++) put_le16(f, 1000 + (int)((i / div) % 20000));
    fclose(f);
}
static void key(hx_t *h, const char *k, const char *fmt, int a, int b, int c) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c);
    hx_set_param(h, k, v);
}
static void wait_jobs(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && song_jobs_busy(I); k++) {
        hx_render(h, 1);
        usleep(200);
    }
    HX_ASSERT(!song_jobs_busy(I), "the jobs never finished");
}
static void wait_loaded(hx_t *h, int t, int c) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int i = 0; i < 4000 && au_slot(I, t, c)->state == 1; i++) { hx_render(h, 1); usleep(500); }
}
/* track t's entry at step start, as the UI reads it (song_rg_<t>); NULL: none */
static const song_rb_entry_t *rg_at(hx_t *h, int t, uint32_t start) {
    static song_rb_entry_t e;
    return song_entry_at(h, t, start, &e) >= 0 ? &e : NULL;
}
/* song_comps' head: the bake's answer, "bake_seq bake_ok|" */
static void comps_bake(hx_t *h, unsigned *seq, int *ok) {
    char b[1024];
    b[0] = 0;
    hx_get_param(h, "song_comps", b, sizeof b);
    HX_ASSERT(sscanf(b, "%u %d|", seq, ok) == 2, "song_comps did not parse");
}
static int bake_ok(hx_t *h) { unsigned q; int ok; comps_bake(h, &q, &ok); return ok; }
static uint8_t bake_seq(hx_t *h) { unsigned q; int ok; comps_bake(h, &q, &ok); return (uint8_t)q; }
static char g_root[256];
static char g_state[1u << 20], g_setup[16384];

/* the host's copy of the engine, made as offline_take.c makes it: the
 * snapshot loaded, the setup applied, then the take's own key */
static hx_t *copy_of(const char *snap, const char *setup, const char *key, const char *cmd) {
    hx_t *h = hx_create_raw("{\"offline\":1}");
    char line[512];
    const char *p = setup;
    HX_ASSERT(h, "the copy was not made");
    hx_set_param(h, "offline_load", snap);
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if (n > 0 && n < sizeof line) {
            char *sp;
            memcpy(line, p, n); line[n] = '\0';
            if ((sp = strchr(line, ' '))) { *sp = '\0'; hx_set_param(h, line, sp + 1); }
        }
        p = nl ? nl + 1 : p + n;
    }
    hx_set_param(h, key, cmd);
    return h;
}

/* Track 4 Audio: ramp.wav unique at 0 for 16 steps, a gap, ramp8.wav linked
 * at 24 for 16; track 1 (melodic) in both. Combined: one composite, span 40,
 * which ends the song. */
static hx_t *rig(void) {
    char pth[400];
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
    hx_set_param(h, "t4_convert_to_audio", "");
    snprintf(pth, sizeof pth, "0|%s/src/ramp.wav", g_root);
    hx_set_param(h, "t4_au_pick", pth);
    wait_loaded(h, 4, 0);
    snprintf(pth, sizeof pth, "1|%s/src/ramp8.wav", g_root);
    hx_set_param(h, "t4_au_pick", pth);
    wait_loaded(h, 4, 1);
    HX_ASSERT(au_slot(I, 4, 0)->state == 2 && au_slot(I, 4, 1)->state == 2, "setup: the samples did not load");
    hx_set_param(h, "t4_au_set_orig", "0 0"); hx_set_param(h, "t4_au_set_sync", "0 2");
    hx_set_param(h, "t4_au_set_orig", "1 0"); hx_set_param(h, "t4_au_set_sync", "1 2");
    song_note(h, 1, 0, 0, 60);
    key(h, "song_link", "%d %d %d", 0, 4, 0); key(h, "song_link", "%d %d %d", 0, 1, 0); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 16");
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    key(h, "song_link", "%d %d %d", 24, 4, 1); key(h, "song_link", "%d %d %d", 24, 1, 0); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "24 16");
    key(h, "song_combine", "%d %d", 0, 24, 0);
    wait_jobs(h);
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "setup: combined");
    const song_rb_entry_t *r = rg_at(h, 4, 0);
    HX_ASSERT(r && r->len == 40 && au_slot(I, 4, CLIP_HID0 + r->row)->npart == 2, "setup: a composite of two parts, 40 steps");
    HX_ASSERT(song_dg(h).len == 40, "setup: it ends the song");
    return h;
}
static int region_id(hx_t *h) { return rg_at(h, 4, 0)->id; }

/* run until the take leaves ARMED / STARTING / RECORDING; returns the slot
 * energy fed while it recorded */
static uint64_t run_take(hx_t *h, int *blocks_rec) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    int i;
    uint64_t e0 = 0, e1 = 0;
    for (i = 0; i < 20000 && I->resample_state != RS_RECORDING && I->resample_state != RS_FAILED
                && I->resample_state != RS_CANCELLED; i++) hx_render(h, 1);
    hx_stub_feed(I->tracks[4].pfx.slot, NULL, &e0);
    *blocks_rec = 0;
    for (i = 0; i < 20000 && I->resample_state == RS_RECORDING; i++) {
        HX_ASSERT(!I->tracks[1].clip_playing, "another track plays during the take");
        hx_render(h, 1);
        (*blocks_rec)++;
    }
    hx_stub_feed(I->tracks[4].pfx.slot, NULL, &e1);
    return e1 - e0;
}

int main(void) {
    char pth[400], v[512], out[1024];
    snprintf(g_root, sizeof g_root, "/tmp/hx_stake_%d", (int)getpid());
    mkdir(g_root, 0775);
    snprintf(pth, sizeof pth, "%s/src", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/src/ramp.wav", g_root); write_ramp(pth, 4.0, 1);
    snprintf(pth, sizeof pth, "%s/src/ramp8.wav", g_root); write_ramp(pth, 4.0, 8);

    hx_t *h = rig();
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    const int id = region_id(h);

    /* ---- song_comps: the composite ---- */
    HX_ASSERT(hx_get_param(h, "song_comps", out, sizeof out) > 0, "song_comps");
    snprintf(v, sizeof v, "4:%d:0:40:0:40;", id);
    HX_ASSERT(strstr(out, v) != NULL, "song_comps does not list the composite");

    /* ---- refusals: nothing starts ---- */
    hx_stub_capture_reset();
    snprintf(v, sizeof v, "1 0 40 |%s/x.wav", g_root);
    hx_set_param(h, "song_take", v);
    HX_ASSERT(I->resample_state == RS_FAILED && I->resample_err == RS_ERR_ROUTE && !I->playing, "a melodic track was taken");
    hx_set_param(h, "resample_clear", "1");
    snprintf(v, sizeof v, "4 0 41 |%s/x.wav", g_root);
    hx_set_param(h, "song_take", v);
    HX_ASSERT(I->resample_state == RS_FAILED && I->resample_err == RS_ERR_ARGS && !I->playing, "a span past the song was taken");
    hx_set_param(h, "resample_clear", "1");
    snprintf(v, sizeof v, "4 8 8 |%s/x.wav", g_root);
    hx_set_param(h, "song_take", v);
    HX_ASSERT(I->resample_state == RS_FAILED && I->resample_err == RS_ERR_ARGS, "an empty span was taken");
    hx_set_param(h, "resample_clear", "1");
    hx_set_param(h, "transport", "play");
    hx_render(h, 8);
    snprintf(v, sizeof v, "4 0 40 |%s/x.wav", g_root);
    hx_set_param(h, "song_take", v);
    HX_ASSERT(I->resample_state == RS_FAILED && I->resample_err == RS_ERR_PLAYING, "taken while playing");
    hx_set_param(h, "transport", "stop");
    hx_render(h, 8);
    hx_set_param(h, "resample_clear", "1");
    {   /* a part still loading would render silence: refused */
        const song_rb_entry_t *rr = rg_at(h, 4, 0);
        au_clip_t *pc = au_slot(I, 4, CLIP_HID0 + au_slot(I, 4, CLIP_HID0 + rr->row)->prow[1]);
        const uint8_t st0 = pc->state;
        pc->state = 1;
        snprintf(v, sizeof v, "4 0 40 |%s/x.wav", g_root);
        hx_set_param(h, "song_take", v);
        HX_ASSERT(I->resample_state == RS_FAILED && I->resample_err == RS_ERR_LOADING && !I->playing, "a part still loading was taken");
        pc->state = st0;
        hx_set_param(h, "resample_clear", "1");
    }
    /* a length no clip holds exactly is refused before anything is rendered */
    HX_ASSERT(song_bake_tps(40) == 24 && song_bake_tps(256) == 24 && song_bake_tps(260) == 48
              && song_bake_tps(257) == 0 && song_bake_tps(4096) == 384 && song_bake_tps(4092) == 0, "song_bake_tps");
    printf("  ok   — refused: not Audio, past the song, empty, playing, a part loading, a length no clip holds\n");

    /* ---- real time: Pre, the slot, exactly the span, the song's end no stop ---- */
    {
        int blocks, kind = -1, index = -1, stops = 0;
        uint32_t frames = 0;
        const char *path = NULL;
        hx_set_param(h, "song_loop", "16 24");          /* a loop of the song's own, which the take replaces */
        hx_set_param(h, "song_loop_on", "1");
        I->tracks[4].active_clip = 2;                    /* the Session clips the tracks were on */
        I->tracks[1].active_clip = 3;
        hx_stub_capture_reset();
        hx_stub_feed_reset();
        snprintf(v, sizeof v, "4 0 40 |%s/rt.wav", g_root);
        hx_set_param(h, "song_take", v);
        HX_ASSERT(I->playing && I->resample_state == RS_ARMED && song_rb_pos(h).run, "the take did not start the song");
        HX_ASSERT(I->resample_rt_why == RS_RT_HOST, "real time without saying why");
        const uint64_t e = run_take(h, &blocks);
        HX_ASSERT(I->resample_state == RS_DONE, "the take did not finish (the song's end stopped it?)");
        HX_ASSERT(hx_stub_capture(&stops, NULL, &frames, &path) == 1 && !stops, "one capture, never stopped");
        HX_ASSERT(hx_stub_capture_src(&kind, &index) && kind == MOVE_CAPTURE_SLOT_PRE && index == I->tracks[4].pfx.slot,
                  "not the track's slot before its effects");
        HX_ASSERT(frames == rs_ticks_to_frames(I, 40 * TICKS_PER_STEP), "the take is not the span's frames");
        HX_ASSERT(path && strstr(path, "rt.wav"), "the take's path");
        HX_ASSERT(e > 0, "the slot was silent during the take");
        HX_ASSERT(I->song.aud && I->song.aud_a == 0 && I->song.aud_b == 40, "the span does not loop during the take");   /* internal: the take's own loop (song.aud) — no read-back */
        hx_set_param(h, "transport", "stop");
        hx_render(h, 4);
        hx_set_param(h, "resample_clear", "1");
        const song_dg_t d = song_dg(h);
        HX_ASSERT(!I->song.aud && !I->song.tk && d.loop_on && d.loop_a == 16 && d.loop_b == 24,   /* internal: the editor's loop and the take (song.aud, song.tk) — no read-back */
                  "the stop did not put the loops back");
        HX_ASSERT(!song_rb_pos(h).run && I->tracks[4].active_clip == 2 && I->tracks[1].active_clip == 3,
                  "the tracks are not back on their Session clips");
        hx_set_param(h, "song_loop_on", "0");
    }
    printf("  ok   — real time: Pre of the slot, the span's frames, the song's end does not stop it, loops back\n");

    /* ---- the editor's loop, kept: a take while it is set gives it back ---- */
    {
        int blocks;
        hx_set_param(h, "song_aud", "0 16");
        snprintf(v, sizeof v, "4 0 40 |%s/rt2.wav", g_root);
        hx_set_param(h, "song_take", v);
        run_take(h, &blocks);
        HX_ASSERT(I->resample_state == RS_DONE, "setup: the take");
        hx_set_param(h, "transport", "stop");
        hx_render(h, 4);
        hx_set_param(h, "resample_clear", "1");
        HX_ASSERT(I->song.aud && I->song.aud_a == 0 && I->song.aud_b == 16, "the editor's loop was lost");   /* internal: the editor's loop (song.aud) — no read-back */
        hx_set_param(h, "song_aud", "-1");
    }

    /* ---- muted: it still plays for the take ---- */
    {
        int blocks;
        hx_set_param(h, "t4_mute", "1");
        HX_ASSERT(effective_mute(I, 4), "setup: muted");
        hx_stub_feed_reset();
        snprintf(v, sizeof v, "4 0 40 |%s/m.wav", g_root);
        hx_set_param(h, "song_take", v);
        const uint64_t e = run_take(h, &blocks);
        HX_ASSERT(I->resample_state == RS_DONE && e > 0, "a muted track's take is silent");
        hx_set_param(h, "transport", "stop");
        hx_render(h, 4);
        hx_set_param(h, "resample_clear", "1");
        hx_set_param(h, "t4_mute", "0");
    }
    printf("  ok   — a muted track plays for its take; the editor's loop comes back\n");

    /* ---- cancelled by a stop: the loop comes back too ---- */
    {
        snprintf(v, sizeof v, "4 0 40 |%s/c.wav", g_root);
        hx_set_param(h, "song_take", v);
        hx_render(h, 64);
        hx_set_param(h, "transport", "stop");
        hx_render(h, 4);
        HX_ASSERT(I->resample_state == RS_CANCELLED && !I->song.aud && !I->song.tk && !song_rb_pos(h).run,   /* internal: the editor's loop and the take (song.aud, song.tk) — no read-back */
                  "a cancelled take left its loop");
        hx_set_param(h, "resample_clear", "1");
    }

    /* ---- offline: the host's take, the same key; a failed one falls back ---- */
    {
        const char *st = NULL, *setup = NULL;
        hx_stub_ot_enable(1);
        snprintf(v, sizeof v, "4 0 40 |%s/off.wav", g_root);
        hx_set_param(h, "song_take", v);
        HX_ASSERT(hx_stub_ot_begins() == 1 && !I->playing && I->resample_state == RS_RECORDING && I->resample_offline,
                  "not offline");
        const move_offline_take_t *ot = hx_stub_ot_take(&st, &setup);
        HX_ASSERT(!strcmp(ot->key, "song_take") && !strcmp(ot->val, v) && ot->kind == MOVE_CAPTURE_SLOT_PRE
                  && ot->slot == I->tracks[4].pfx.slot, "the copy is not given this take");
        HX_ASSERT(I->resample_frames == rs_ticks_to_frames(I, 40 * TICKS_PER_STEP), "offline: the span's frames");
        snprintf(g_state, sizeof g_state, "%s", st);
        snprintf(g_setup, sizeof g_setup, "%s", setup);
        hx_stub_ot_set(MOVE_OFFLINE_DONE, 0, 0);
        hx_render(h, 2);
        HX_ASSERT(I->resample_state == RS_DONE && !I->playing, "offline: not done");
        hx_set_param(h, "resample_clear", "1");
        /* failed: real time, saying so */
        hx_set_param(h, "song_take", v);
        HX_ASSERT(I->resample_offline && hx_stub_ot_begins() == 2, "setup: offline again");
        hx_stub_ot_set(MOVE_OFFLINE_FAILED, 0, 0);
        hx_render(h, 1);
        HX_ASSERT(I->playing && song_rb_pos(h).run && I->resample_state >= RS_ARMED
                  && I->resample_rt_why == RS_RT_FAILED, "a failed offline take did not record in real time");
        hx_set_param(h, "transport", "stop");
        hx_render(h, 4);
        hx_set_param(h, "resample_clear", "1");
        hx_stub_ot_enable(0);
    }
    printf("  ok   — offline: the copy is given song_take; a failed one records in real time\n");


    /* ---- the bake: one clip, its parts' rows go ---- */
    {
        char dir[256];
        au_samples_dir(I, dir, sizeof dir);
        mkdir(dir, 0775);
        snprintf(pth, sizeof pth, "%s/take.wav", dir);
        write_ramp(pth, 5.0, 2);
        const song_rb_entry_t *r = rg_at(h, 4, 0);
        const int row = r->row, c = CLIP_HID0 + row;
        const au_clip_t *cl = au_slot(I, 4, c);
        const int p0 = cl->prow[0], p1 = cl->prow[1];
        HX_ASSERT(((I->song.prows[4] >> p0) & 1u) && ((I->song.prows[4] >> p1) & 1u), "setup: the parts' rows");   /* internal: the rows composites name as parts (song.prows) — no read-back */
        /* refused: the wrong span, playing, a melodic track */
        const uint8_t s0 = bake_seq(h);
        snprintf(v, sizeof v, "4 %d 39 |%s", id, pth);
        hx_set_param(h, "song_au_bake", v);
        HX_ASSERT(!bake_ok(h) && bake_seq(h) == (uint8_t)(s0 + 1) && cl->npart == 2, "the wrong span was baked");
        snprintf(v, sizeof v, "1 %d 40 |%s", id, pth);
        hx_set_param(h, "song_au_bake", v);
        HX_ASSERT(!bake_ok(h) && cl->npart == 2, "a melodic track was baked");
        hx_set_param(h, "transport", "play");
        hx_render(h, 4);
        snprintf(v, sizeof v, "4 %d 40 |%s", id, pth);
        hx_set_param(h, "song_au_bake", v);
        HX_ASSERT(!bake_ok(h) && cl->npart == 2, "baked while playing");
        hx_set_param(h, "transport", "stop");
        hx_render(h, 4);
        /* a file that does not load: nothing changes, said */
        {
            char bad[300];
            snprintf(bad, sizeof bad, "4 %d 40 |%s/missing.wav", id, dir);
            hx_set_param(h, "song_au_bake", bad);
            HX_ASSERT(bake_ok(h) == 1 && I->song.bk_on && cl->npart == 2, "a bake did not wait for its file");   /* internal: the bake's file load under way (song.bk_on) — no read-back */
            for (int i = 0; i < 4000 && I->song.bk_on; i++) { hx_render(h, 1); usleep(500); }   /* internal: waits on the bake's file load (song.bk_on) */
            HX_ASSERT(bake_ok(h) == 3 && cl->npart == 2 && cl->pspan == 40, "a file that did not load lost the parts");
            HX_ASSERT(((I->song.prows[4] >> p0) & 1u) && ((I->song.prows[4] >> p1) & 1u)   /* internal: the rows composites name as parts (song.prows) — no read-back */
                      && au_slot(I, 4, CLIP_HID0 + p0)->name[0] && au_slot(I, 4, CLIP_HID0 + p1)->name[0],
                      "a failed bake let a part's row go");
        }
        /* done: the parts stay until the file is in */
        hx_set_param(h, "bpm", "100");
        hx_render(h, 4);
        hx_set_param(h, "song_au_bake", v);
        HX_ASSERT(bake_ok(h) == 1 && cl->npart == 2, "the composite went before its file was in");
        for (int i = 0; i < 4000 && I->song.bk_on; i++) { hx_render(h, 1); usleep(500); }   /* internal: waits on the bake's file load (song.bk_on) */
        HX_ASSERT(bake_ok(h) == 2, "not baked");
        HX_ASSERT(!cl->npart && !cl->pspan, "still a composite");
        HX_ASSERT(!((I->song.prows[4] >> p0) & 1u) && !((I->song.prows[4] >> p1) & 1u), "the parts' rows are still the song's");   /* internal: the rows composites name as parts (song.prows) — no read-back */
        HX_ASSERT(p0 != row && p1 != row, "setup: the parts' rows are not the region's own");
        /* Undo of the Merge after its render: the two regions back as they
         * were (the step kept their rows, samples and all); Redo: the one
         * rendered clip again */
        {
            hx_set_param(h, "song_undo", "");
            hx_render(h, 8);
            song_rb_entry_t u0, u1;                        /* (rg_at's entry is one static: copied) */
            const int have0 = rg_at(h, 4, 0) != NULL;
            if (have0) u0 = *rg_at(h, 4, 0);
            const int have1 = rg_at(h, 4, 24) != NULL;
            if (have1) u1 = *rg_at(h, 4, 24);
            HX_ASSERT(have0 && u0.len == 16 && u0.row == p0 && have1 && u1.len == 16 && u1.slot == 1,
                      "Undo after the render: the unique region and the link, as they were");
            HX_ASSERT(!strcmp(au_slot(I, 4, CLIP_HID0 + p0)->name, "ramp.wav"), "Undo after the render: the unique region's own sample");
            hx_set_param(h, "song_redo", "");
            hx_render(h, 8);
            const song_rb_entry_t *u = rg_at(h, 4, 0);
            HX_ASSERT(u && u->len == 40 && u->row == row && !cl->npart && !strcmp(cl->name, "take.wav"),
                      "Redo after the render: not the one rendered clip");
        }
        hx_set_param(h, "song_undo_drop", "");          /* (an undo step keeps the rows it names) */
        const uint64_t used = song_track_rows(&I->song, 4);   /* internal: the track's rows in use (song_track_rows) — no read-back */
        const int held = I->song.hold[4];                      /* internal: the track's rows held (song.hold) — no read-back */
        HX_ASSERT(!((used >> p0) & 1u) && !((used >> p1) & 1u) && !held, "a part's row is still in use");
        HX_ASSERT(!au_slot(I, 4, CLIP_HID0 + p0)->name[0] && !au_slot(I, 4, CLIP_HID0 + p1)->name[0],
                  "a part's row was not let go (it still holds its sample)");
        HX_ASSERT(cl->state == 2 && !strcmp(cl->name, "take.wav"), "the take did not load");
        const clip_t *k = &I->tracks[4].clips[c];
        HX_ASSERT((uint32_t)k->length * k->ticks_per_step == 40u * TICKS_PER_STEP && k->loop_start == 0,
                  "the clip is not the span's exact length");
        HX_ASSERT(cl->bpm10 == 1000, "the clip's Tempo is not the take's");
        HX_ASSERT(hx_get_param(h, "song_comps", out, sizeof out) > 0 && !strchr(out, ';'), "song_comps still lists it");
        /* saved and loaded: one clip */
        song_save_blob(I, song_blob);
        {   /* (from the project's own path: its samples folder is beside it) */
            FILE *f = fopen(I->state_path, "w");
            HX_ASSERT(f && fputs(song_blob, f) >= 0, "scratch write");
            fclose(f);
            seq8_load_state(I);
        }
        for (int i = 0; i < 40; i++) wait_loaded(h, 4, c);
        cl = au_slot(I, 4, c);
        HX_ASSERT(!cl->npart && !strcmp(cl->name, "take.wav") && cl->state == 2, "after a load it is not the one clip");
        HX_ASSERT((uint32_t)I->tracks[4].clips[c].length * I->tracks[4].clips[c].ticks_per_step == 40u * TICKS_PER_STEP,
                  "after a load: its length");
        /* and it plays in the song */
        song_play_from(h, 0);
        hx_render(h, 32);
        HX_ASSERT(I->tracks[4].active_clip == c && I->tracks[4].clip_playing, "the song does not play the baked clip");
        hx_set_param(h, "transport", "stop");
        hx_render(h, 4);
    }
    printf("  ok   — baked: one clip, the span's exact length at the take's tempo, the parts' rows gone, saved\n");

    /* ---- a span no clip can be exactly as long as (257 steps): refused
     * before anything renders ---- */
    {
        song_note(h, 7, 2, 0, 40);
        key(h, "song_link", "%d %d %d", 300, 7, 2); hx_set_param(h, "song_link_done", "");
        HX_ASSERT(song_dg(h).len > 257, "setup: a song past 257 steps");
        snprintf(v, sizeof v, "4 0 257 |%s/x.wav", g_root);
        hx_set_param(h, "song_take", v);
        HX_ASSERT(I->resample_state == RS_FAILED && I->resample_err == RS_ERR_SPAN && !I->playing,
                  "a span no clip holds was rendered");
        hx_set_param(h, "resample_clear", "1");
        snprintf(v, sizeof v, "4 0 260 |%s/x.wav", g_root);
        hx_set_param(h, "song_take", v);
        HX_ASSERT(I->resample_state == RS_ARMED, "control: a 260-step span (a clip at 1/8) is taken");
        hx_set_param(h, "transport", "stop");
        hx_render(h, 4);
        hx_set_param(h, "resample_clear", "1");
    }
    printf("  ok   — a span no clip holds exactly is refused before it renders\n");

    hx_destroy(h);                                  /* (hx_create_raw hands out one hx_t: the copy is made after) */

    /* ---- the copy itself: it plays the composite (both parts, silence
     * between) from the project's samples, into the slot, for the take ---- */
    {
        char snap[320];
        snprintf(snap, sizeof snap, "%s/snapshot.json", g_root);
        FILE *f = fopen(snap, "w");
        HX_ASSERT(f && fputs(g_state, f) >= 0 && fclose(f) == 0, "rig: the snapshot");
        snprintf(v, sizeof v, "4 0 40 |%s/off.wav", g_root);
        hx_t *cp = copy_of(snap, g_setup, "song_take", v);
        seq8_instance_t *C = (seq8_instance_t *)cp->inst;
        HX_ASSERT(C->offline && C->playing && song_rb_pos(cp).run && C->resample_state == RS_ARMED,
                  "the copy did not play the song for the take");
        const int slot = C->tracks[4].pfx.slot;
        static uint64_t eb[4000];
        int nb = 0;
        hx_stub_feed_reset();
        for (int i = 0; i < 20000 && C->resample_state != RS_RECORDING && C->resample_state != RS_FAILED; i++) hx_render(cp, 1);
        HX_ASSERT(C->resample_state == RS_RECORDING, "the copy's take did not record");
        uint64_t prev = 0;
        hx_stub_feed(slot, NULL, &prev);
        while (C->resample_state == RS_RECORDING && nb < 4000) {
            hx_render(cp, 1);
            uint64_t e = 0;
            hx_stub_feed(slot, NULL, &e);
            eb[nb++] = e - prev;
            prev = e;
        }
        HX_ASSERT(C->resample_state == RS_DONE, "the copy's take did not finish");
        /* 5512.5 frames a step: part 1 steps 0-16, the gap 16-24, part 2 24-40 */
        const double BPS = 5512.5 / 128.0;
        int loud1 = 0, gap = 0, loud2 = 0, n1 = 0, ng = 0, n2 = 0;
        for (int b = 0; b < nb; b++) {
            const double st = b / BPS;
            if (st >= 1 && st < 15) { n1++; loud1 += eb[b] > 0; }
            else if (st >= 17 && st < 23) { ng++; gap += eb[b] > 0; }
            else if (st >= 25 && st < 39) { n2++; loud2 += eb[b] > 0; }
        }
        snprintf(out, sizeof out, "the copy: part 1 %d/%d blocks sound, the gap %d/%d, part 2 %d/%d", loud1, n1, gap, ng, loud2, n2);
        HX_ASSERT(n1 && n2 && ng && loud1 == n1 && loud2 == n2 && gap == 0, out);
        hx_destroy(cp);
    }
    printf("  ok   — the copy plays the composite for the take: both parts, silence between\n");
    printf("PASS: a combined Audio region taken and baked to one file\n");
    return 0;
}
