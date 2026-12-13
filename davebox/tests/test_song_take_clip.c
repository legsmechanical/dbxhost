/* tests/test_song_take_clip.c — Resample clip, and Bake clip on an Audio
 * track, for a unique region's OWN copy (a hidden row): resample_clip hands it
 * to the song's take, which plays the region alone, as the song plays it
 * (seq8_song_take.c).
 *
 *   1. resample_span_tT_cC: the region's song steps; "0 0" for a Session clip,
 *      a row no region plays, or a copy with nothing in it;
 *   2. Wet: the mix, exactly the region's frames (not whole bars), no other
 *      track, nothing after it; the tracks, and the region clip editor's loop,
 *      back after it;
 *   3. Dry with Warm-up and Tail: one pass first, then the take; what the copy
 *      rings past its end (its baked echoes) sounds at the take's start and in
 *      its tail, and the region does not start again in the tail;
 *   4. refused: muted, no instrument, a row no region plays, a bad tail; a Move
 *      instrument's own bus;
 *   5. offline: the copy of the engine is given song_take, the same take; one
 *      that fails is recorded in real time;
 *   6. In place on an Audio track: the file becomes the region's clip, exactly
 *      its length, its settings and their automation gone, its effects'
 *      automation kept; one Undo step, Redo; a file that does not load, or the
 *      wrong length, changes nothing. */
#include "unroll_fuzz.h"
#include <sys/stat.h>

static char g_root[256], g_state[1u << 20];
static const char *get(hx_t *h, const char *k) {
    static char b[64];
    b[0] = 0;
    hx_get_param(h, k, b, sizeof b);
    return b;
}
static const char *span(hx_t *h, int t, int c) {
    char k[48];
    snprintf(k, sizeof k, "resample_span_t%d_c%d", t, c);
    return get(h, k);
}
static int row_of(hx_t *h, int t, int start) {
    song_rb_entry_t e;
    HX_ASSERT(song_entry_at(h, t, (uint32_t)start, &e) >= 0 && e.slot < 0, "rig: the copy");
    return CLIP_HID0 + e.row;
}
static void take(hx_t *h, int t, int c, int warm, int tail, int src, const char *path) {
    char v[300];
    snprintf(v, sizeof v, "%d %d 0 %d %d %d |%s", t, c, warm, tail, src, path);
    hx_set_param(h, "resample_clip", v);
}
/* note-ons on a chain slot, by the render block they came in */
static int ons(int slot, int b0, int b1, int vel) {
    int n = 0;
    for (int i = 0; i < hx_stub_event_count(); i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind != HX_PARAM_SET && (slot < 0 || e->slot == slot) && (e->bytes[1] & 0xF0) == 0x90 && e->bytes[3]
            && (vel < 0 || e->bytes[3] == vel) && e->block >= b0 && e->block < b1) n++;
    }
    return n;
}
static int run(hx_t *h) {          /* to the end of the take: the block it began in */
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    int b = -1;
    for (int i = 0; i < 40000 && I->resample_state >= RS_ARMED && I->resample_state <= RS_RECORDING; i++) {
        hx_render(h, 1);
        if (b < 0 && I->resample_state == RS_RECORDING) hx_stub_capture(NULL, &b, NULL, NULL);
    }
    return b;
}
static void over(hx_t *h) { hx_set_param(h, "transport", "stop"); hx_render(h, 4); hx_set_param(h, "resample_clear", "1"); }
static void bake(hx_t *h, int t, int c) {
    char v[64];
    snprintf(v, sizeof v, "%d %d 0 1 0 0 77", t, c);
    hx_set_param(h, "bake", v);
    for (int i = 0; i < 4000 && strcmp(get(h, "bake_ready"), "77 1"); i++) hx_render(h, 1);
    HX_ASSERT(!strcmp(get(h, "bake_ready"), "77 1"), "rig: baked");
}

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
static int lanes(const seq8_instance_t *I, int t, int c, int seq) {
    int n = 0;
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &I->pa_entries[i];
        n += e->used && e->track == t && e->clip == c && e->count && pa_target_is_seq(I->pa_targets[e->target], NULL, NULL) == seq;
    }
    return n;
}
static int land(hx_t *h, const char *v) {      /* song_au_bake, to its answer */
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "song_au_bake", v);
    for (int i = 0; i < 4000 && I->song.bk_on; i++) { hx_render(h, 1); usleep(500); }   /* internal: waits on the file's load (song.bk_on) */
    unsigned q; int ok = -1;
    char b[1024];
    hx_get_param(h, "song_comps", b, sizeof b);
    HX_ASSERT(sscanf(b, "%u %d|", &q, &ok) == 2, "song_comps");
    return ok;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "bpm", "120");
    for (int t = 1; t <= 3; t++) { char k[16]; snprintf(k, sizeof k, "t%d_route", t); hx_set_param(h, k, "schwung"); }
    hx_set_param(h, "t1_c0_step_0_toggle", "48 100");
    hx_set_param(h, "t1_c0_step_15_toggle", "60 100");
    hx_set_param(h, "t2_c0_step_0_toggle", "50 100");
    /* [0,16) link; [16,36) unique, 20 steps (1.25 bars), tracks 1 and 2; more song after it */
    HX_ASSERT(sv_link_len(h, 0, 1, 0, 16) == 0 && sv_link_len(h, 16, 1, 0, 20) == 0 && sv_link_len(h, 16, 2, 0, 20) == 0
              && sv_link_len(h, 36, 1, 0, 16) == 0 && sv_unique(h, 16) == 0, "rig: a unique region of 20 steps");
    const int c = row_of(h, 1, 16);
    uint32_t frames; int kind, idx, stops;
    const char *path;
    int lead;                                                /* a take's first block, with no warm-up */

    /* ---- 1: its span ---- */
    HX_ASSERT(!strcmp(span(h, 1, c), "16 36"), "the region's steps");
    HX_ASSERT(!strcmp(span(h, 1, 0), "0 0") && !strcmp(span(h, 3, c), "0 0") && !strcmp(span(h, 1, CLIP_SLOTS), "0 0"), "no region plays it");
    {
        HX_ASSERT(sv_link_len(h, 64, 2, 0, 16) == 0 && sv_unique(h, 64) == 0, "rig");
        const int e = row_of(h, 2, 64);
        char k[48];
        HX_ASSERT(!strcmp(span(h, 2, e), "64 80"), "CONTROL: the copy has a note");
        snprintf(k, sizeof k, "t2_c%d_clear", e);
        hx_set_param(h, k, "1");
        HX_ASSERT(!strcmp(span(h, 2, e), "0 0"), "an empty copy");
    }

    /* ---- 2: Wet ---- */
    {
        I->tracks[1].active_clip = 3;
        hx_set_param(h, "song_aud", "0 16");
        hx_clear_capture(h); hx_stub_capture_reset();
        take(h, 1, c, 0, 0, RS_SRC_WET, "/x/w.wav");
        HX_ASSERT(I->playing && I->resample_state == RS_ARMED && song_rb_pos(h).run, "the song plays it");
        const int b0 = run(h);
        HX_ASSERT(I->resample_state == RS_DONE && hx_stub_capture(&stops, NULL, &frames, &path) == 1, "one take, done");
        hx_stub_capture_src(&kind, &idx);
        HX_ASSERT(kind == MOVE_CAPTURE_MIX && frames == rs_ticks_to_frames(I, ST(20)) && !strcmp(path, "/x/w.wav"), "Wet: the mix, the region's frames");
        lead = b0;
        hx_render(h, 400);                                   /* (the UI's stop comes later) */
        HX_ASSERT(ons(1, 0, 1 << 30, -1) == 3 && b0 > 0, "the copy's three notes, once");
        HX_ASSERT(ons(-1, 0, 1 << 30, -1) == 3, "another track played");
        over(h);
        HX_ASSERT(I->tracks[1].active_clip == 3 && !song_rb_pos(h).run && I->song.aud && I->song.aud_b == 16,   /* internal: the editor's loop (song.aud) — no read-back */
                  "the clip and the editor's loop back");
        hx_set_param(h, "song_aud", "-1");
    }

    /* ---- 3: Dry, Warm-up, Tail: a baked copy's echoes past its end ---- */
    {
        char k[48];
        snprintf(k, sizeof k, "t1_c%d_pfx_set", c);
        snprintf(g_state, sizeof g_state, "t1_c%d_step_19_toggle", c);
        hx_set_param(h, g_state, "72 100");
        hx_set_param(h, k, "delay_level 127"); hx_set_param(h, k, "delay_repeats 2"); hx_set_param(h, k, "delay_time 5");
        hx_set_param(h, k, "delay_vel_fb -30");
        bake(h, 1, c);
        const clip_t *cl = &I->tracks[1].clips[c];
        int tn = 0;
        for (int i = 0; i < cl->note_count; i++) tn += cl->notes[i].active && cl->notes[i].tick >= ST(20);
        HX_ASSERT(tn >= 2, "rig: echoes past the region's end");
        hx_set_param(h, k, "delay_retrig 0");               /* (the next pass's first note leaves them be) */
        hx_clear_capture(h); hx_stub_capture_reset();
        take(h, 1, c, 1, 2, RS_SRC_DRY, "/x/d.wav");
        const int b0 = run(h);
        HX_ASSERT(I->resample_state == RS_DONE, "done");
        hx_stub_capture(&stops, NULL, &frames, &path); hx_stub_capture_src(&kind, &idx);
        HX_ASSERT(kind == MOVE_CAPTURE_SLOT && idx == 1 && frames == rs_ticks_to_frames(I, ST(20 + 32)), "Dry: its slot, the region and two bars");
        const int pass = (int)(rs_ticks_to_frames(I, ST(20)) / MOVE_FRAMES_PER_BLOCK), end = b0 + pass;
        char m[160]; snprintf(m, sizeof m, "one pass before it: %d blocks, a pass %d", b0 - lead, pass);
        HX_ASSERT(b0 - lead >= pass && b0 - lead <= pass + 1, m);
        const int first = ons(1, 0, b0 - 1, -1), in = ons(1, b0 - 1, end - 1, -1), after = ons(1, end - 1, 1 << 30, -1);
        snprintf(m, sizeof m, "warm-up %d, take %d, tail %d (the copy: %d, %d past its end)", first, in, after, cl->note_count - tn, tn);
        HX_ASSERT(first == cl->note_count - tn && in == cl->note_count && after == tn, m);
        over(h);
    }

    /* ---- 4: refused; a Move instrument ---- */
    {
        hx_set_param(h, "t1_mute", "1");
        take(h, 1, c, 0, 0, 0, "/x/r.wav");
        HX_ASSERT(!I->playing && atoi(get(h, "resample_err")) == RS_ERR_MUTED, "muted");
        hx_set_param(h, "t1_mute", "0"); hx_set_param(h, "resample_clear", "1");
        hx_set_param(h, "t1_route", "external");
        take(h, 1, c, 0, 0, 0, "/x/r.wav");
        HX_ASSERT(!I->playing && atoi(get(h, "resample_err")) == RS_ERR_ROUTE, "no instrument");
        hx_set_param(h, "t1_route", "schwung"); hx_set_param(h, "resample_clear", "1");
        take(h, 3, c, 0, 0, 0, "/x/r.wav");
        HX_ASSERT(!I->playing && atoi(get(h, "resample_err")) == RS_ERR_ARGS, "a row no region plays");
        hx_set_param(h, "resample_clear", "1");
        take(h, 1, c, 0, 9, 0, "/x/r.wav");
        HX_ASSERT(!I->playing && atoi(get(h, "resample_err")) == RS_ERR_ARGS, "a tail too long");
        hx_set_param(h, "resample_clear", "1");
        hx_set_param(h, "t1_route", "move");
        I->tracks[1].channel = 2;
        hx_stub_capture_reset();
        take(h, 1, c, 0, 0, RS_SRC_DRY, "/x/m.wav");
        run(h);
        hx_stub_capture_src(&kind, &idx);
        HX_ASSERT(I->resample_state == RS_DONE && kind == MOVE_CAPTURE_MOVE && idx == 2 && I->resample_rt_why == RS_RT_MOVE, "a Move instrument's bus");
        over(h);
        hx_set_param(h, "t1_route", "schwung");
    }

    /* ---- 5: offline ---- */
    {
        const char *st = NULL, *setup = NULL;
        hx_stub_ot_enable(1);
        take(h, 1, c, 1, 2, RS_SRC_DRY, "/x/o.wav");
        HX_ASSERT(hx_stub_ot_begins() == 1 && I->resample_offline && !I->playing, "not offline");
        const move_offline_take_t *ot = hx_stub_ot_take(&st, &setup);
        HX_ASSERT(!strcmp(ot->key, "song_take") && !strcmp(ot->val, "1 16 36 1 2 1 |/x/o.wav") && ot->kind == MOVE_CAPTURE_SLOT && ot->slot == 1,
                  "the copy is not given this take");
        HX_ASSERT(I->resample_frames == rs_ticks_to_frames(I, ST(20 + 32)), "offline: its frames");
        hx_stub_ot_set(MOVE_OFFLINE_FAILED, 0, 0);
        hx_render(h, 1);
        HX_ASSERT(I->playing && song_rb_pos(h).run && I->resample_rt_why == RS_RT_FAILED, "a failed one is not recorded in real time");
        over(h);
        take(h, 1, c, 0, 0, RS_SRC_WET, "/x/o.wav");
        HX_ASSERT(I->playing && I->resample_rt_why == RS_RT_MIX && hx_stub_ot_begins() == 1, "Wet: the mix is real time");
        over(h);
        hx_stub_ot_enable(0);
    }
    printf("  ok   — the region's span, Wet, Dry with Warm-up and Tail, refusals, a Move bus, offline\n");

    /* ---- 6: an Audio track, In place ---- */
    {
        char pth[400], v[512], k[64];
        snprintf(g_root, sizeof g_root, "/tmp/hx_sclip_%d", (int)getpid());
        mkdir(g_root, 0775);
        snprintf(pth, sizeof pth, "%s/src", g_root); mkdir(pth, 0775);
        snprintf(pth, sizeof pth, "%s/proj", g_root); mkdir(pth, 0775);
        snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", g_root); mkdir(pth, 0775);
        snprintf(pth, sizeof pth, "%s/src/ramp.wav", g_root); write_ramp(pth, 4.0, 1);
        snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
        hx_set_param(h, "t4_convert_to_audio", "");
        snprintf(v, sizeof v, "0|%s/src/ramp.wav", g_root);
        hx_set_param(h, "t4_au_pick", v);
        for (int i = 0; i < 4000 && au_slot(I, 4, 0)->state == 1; i++) { hx_render(h, 1); usleep(500); }
        HX_ASSERT(sv_link_len(h, 100, 4, 0, 20) == 0 && sv_unique(h, 100) == 0, "rig: an Audio region");
        song_rb_entry_t e;
        song_entry_at(h, 4, 100, &e);
        const int ac = CLIP_HID0 + e.row;
        au_clip_t *a = au_slot(I, 4, ac);
        for (int i = 0; i < 4000 && a->state == 1; i++) { hx_render(h, 1); usleep(500); }
        HX_ASSERT(a->state == 2 && !strcmp(a->name, "ramp.wav"), "rig: its sample");
        snprintf(v, sizeof v, "%d 5", ac);
        hx_set_param(h, "t4_au_set_pitch", v);
        HX_ASSERT(a->pitch == 5, "rig: its Pitch");
        pa_set_point(pa_get(I, 4, ac, pa_target_id(I, "seq:4:au_gain")), 0, 100);
        pa_set_point(pa_get(I, 4, ac, pa_target_id(I, "4:fx1:mix")), 0, 100);
        HX_ASSERT(lanes(I, 4, ac, 1) == 1 && lanes(I, 4, ac, 0) == 1, "rig: a lane of its own, one of an effect");
        HX_ASSERT(!strcmp(span(h, 4, ac), "100 120"), "its steps");
        const uint16_t len0 = I->tracks[4].clips[ac].length;

        /* the take: before the effects */
        hx_stub_capture_reset();
        snprintf(v, sizeof v, "4 100 120 1 0 2 |%s/t.wav", g_root);
        hx_set_param(h, "song_take", v);
        run(h);
        hx_stub_capture(&stops, NULL, &frames, &path); hx_stub_capture_src(&kind, &idx);
        HX_ASSERT(I->resample_state == RS_DONE && kind == MOVE_CAPTURE_SLOT_PRE && frames == rs_ticks_to_frames(I, ST(20)), "Pre, the region's frames");
        over(h);

        char dir[256];
        au_samples_dir(I, dir, sizeof dir);
        mkdir(dir, 0775);
        snprintf(pth, sizeof pth, "%s/take.wav", dir); write_ramp(pth, 2.5, 2);
        snprintf(v, sizeof v, "4 %d 19 |%s", e.id, pth);
        HX_ASSERT(land(h, v) == 0 && !strcmp(a->name, "ramp.wav"), "the wrong length");
        snprintf(v, sizeof v, "4 %d 20 |%s/none.wav", e.id, dir);
        HX_ASSERT(land(h, v) == 3 && !strcmp(a->name, "ramp.wav") && a->pitch == 5 && lanes(I, 4, ac, 1) == 1, "a file that does not load");
        snprintf(v, sizeof v, "4 %d 20 |%s", e.id, pth);
        HX_ASSERT(land(h, v) == 2, "loaded");
        const clip_t *cl = &I->tracks[4].clips[ac];
        HX_ASSERT(a->state == 2 && !strcmp(a->name, "take.wav") && a->pitch == 0 && a->bpm10 == 1200, "the file, at its defaults and its tempo");
        HX_ASSERT((uint32_t)cl->length * cl->ticks_per_step == ST(20) && cl->loop_start == 0, "as long as the region");
        HX_ASSERT(lanes(I, 4, ac, 1) == 0 && lanes(I, 4, ac, 0) == 1, "its own lane gone, its effect's kept");
        song_entry_at(h, 4, 100, &e);
        HX_ASSERT(e.len == 20 && CLIP_HID0 + e.row == ac, "the region unmoved");
        hx_set_param(h, "undo_restore", "1");
        for (int i = 0; i < 4000 && a->state != 2; i++) { hx_render(h, 1); usleep(500); }
        HX_ASSERT(!strcmp(a->name, "ramp.wav") && a->pitch == 5 && cl->length == len0 && lanes(I, 4, ac, 1) == 1, "Undo: the clip as it was");
        hx_set_param(h, "redo_restore", "1");
        for (int i = 0; i < 4000 && a->state != 2; i++) { hx_render(h, 1); usleep(500); }
        HX_ASSERT(!strcmp(a->name, "take.wav") && a->pitch == 0 && (uint32_t)cl->length * cl->ticks_per_step == ST(20) && lanes(I, 4, ac, 1) == 0, "Redo");
        snprintf(k, sizeof k, "rm -rf %s", g_root);
        if (system(k)) { /* (a temp folder) */ }
    }
    printf("PASS: song take of a region's own copy (its span; Wet; Dry with Warm-up and Tail; refused; offline; an Audio track In place, Undo and Redo)\n");
    return 0;
}
