/* tests/test_remote_ask.c — the browser editor's side of the engine:
 *   - ui_ask: asks wait in a ring, read back by number; the count is the last
 *     field of state_snapshot; one too long is not taken; an ask never makes
 *     the device re-read its clips
 *   - ui_ans / ui_busy / ui_cat reach the snapshot, which stays valid JSON
 *     whatever the text holds
 *   - the snapshot carries the song: its length and loop, regions, entries
 *   - a drum clip that is not the active one is shown when selected and edited
 *     by tN_cC_lL_*: the active clip, the playheads and the sounding notes are
 *     not touched
 *   - the same for tN_cC_all_lanes_* and the melodic transforms tN_cC_<op> */
#include "song_test_util.h"

#define HX_ASSERT_EQ_INT(a, b) do { int _a = (int)(a), _b = (int)(b); char _m[160]; \
    snprintf(_m, sizeof _m, "%s = %d, want %d", #a, _a, _b); HX_ASSERT(_a == _b, _m); } while (0)

static char snap[131072];
static const char *field(hx_t *h, const char *k, char *out, int cap) {
    char pat[48];
    HX_ASSERT(hx_get_param(h, "state", snap, (int)sizeof snap) > 0, "no snapshot");
    HX_ASSERT(snap[strlen(snap) - 1] == '}', "the snapshot does not close");
    snprintf(pat, sizeof pat, "\"%s\":\"", k);
    const char *p = strstr(snap, pat);
    HX_ASSERT(p, k);
    p += strlen(pat);
    const char *e = strchr(p, '"');
    HX_ASSERT(e && e - p < cap, "field too long");
    memcpy(out, p, (size_t)(e - p)); out[e - p] = '\0';
    return out;
}
static int last_count(hx_t *h) {
    char b[1024];
    HX_ASSERT(hx_get_param(h, "state_snapshot", b, sizeof b) > 0, "state_snapshot");
    int n = 1; for (char *p = b; *p; p++) if (*p == ' ') n++;
    HX_ASSERT_EQ_INT(n, 70);
    return atoi(strrchr(b, ' ') + 1);
}

static void test_asks(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    char b[300], k[24], v[24];
    HX_ASSERT_EQ_INT(last_count(h), 0);
    HX_ASSERT_EQ_INT(hx_get_param(h, "ui_ask_0", b, sizeof b), 0);
    hx_get_param(h, "rui_dirty", b, sizeof b);
    const uint32_t rev = I->rui_rev;
    hx_set_param(h, "ui_ask", "1 song.link 0 1 2");
    HX_ASSERT_EQ_INT(last_count(h), 1);
    hx_get_param(h, "ui_ask_0", b, sizeof b);
    HX_ASSERT(!strcmp(b, "1 song.link 0 1 2"), b);
    HX_ASSERT_EQ_INT((int)(I->rui_rev - rev), 0);
    HX_ASSERT_EQ_INT(I->rui_dirty_full, 0);
    for (int i = 2; i <= 10; i++) { snprintf(v, sizeof v, "%d x", i); hx_set_param(h, "ui_ask", v); }
    HX_ASSERT_EQ_INT(last_count(h), 10);
    hx_get_param(h, "ui_ask_1", b, sizeof b);
    HX_ASSERT(!b[0], "an ask overwritten by a newer one reads empty");
    for (int i = 2; i < 10; i++) {
        snprintf(k, sizeof k, "ui_ask_%d", i); snprintf(v, sizeof v, "%d x", i + 1);
        hx_get_param(h, k, b, sizeof b);
        HX_ASSERT(!strcmp(b, v), b);
    }
    char big[400]; memset(big, 'a', sizeof big); big[399] = 0;
    hx_set_param(h, "ui_ask", big);
    HX_ASSERT_EQ_INT(last_count(h), 10);
    hx_destroy(h);
}

static void test_answers(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    char b[16384];
    HX_ASSERT(!field(h, "rui_ans", b, sizeof b)[0], "no answer yet");
    const uint32_t c0 = I->rui_content_rev, r0 = I->rui_rev;
    hx_set_param(h, "ui_ans", "7 ok all \"good\" \\ here\n");
    HX_ASSERT(!strcmp(field(h, "rui_ans", b, sizeof b), "7 ok all  good    here "), b);
    HX_ASSERT_EQ_INT((int)(I->rui_content_rev - c0), 1);
    HX_ASSERT_EQ_INT((int)(I->rui_rev - r0), 0);
    hx_set_param(h, "ui_busy", "RENDERING AUDIO|Track 1|40");
    HX_ASSERT(!strcmp(field(h, "rui_busy", b, sizeof b), "RENDERING AUDIO|Track 1|40"), b);
    hx_set_param(h, "ui_busy", "");
    HX_ASSERT(!field(h, "rui_busy", b, sizeof b)[0], b);
    /* a list as long as it can be, cut inside a two-byte character */
    static char cat[20000];
    for (int i = 0; i < 19998; i += 2) { cat[i] = (char)0xC3; cat[i + 1] = (char)0xA9; }
    hx_set_param(h, "ui_cat", cat);
    field(h, "rui_cat", b, sizeof b);
    HX_ASSERT(strlen(b) % 2 == 0 && strlen(b) > 12000, "cut on a whole character");
    hx_destroy(h);
}

static void test_song_fields(void) {
    hx_t *h = hx_create(NULL);
    char b[8192];
    hx_set_param(h, "t1_pad_mode", "0");
    song_note(h, 1, 2, 0, 60);
    HX_ASSERT(!strcmp(field(h, "rui_song", b, sizeof b), "0:0:0:0:0"), b);
    HX_ASSERT(!field(h, "rui_song_sr", b, sizeof b)[0], b);
    hx_set_param(h, "song_link", "16 1 2");
    hx_set_param(h, "song_link_done", "");
    song_jobs_wait(h);
    HX_ASSERT(!strcmp(field(h, "rui_song", b, sizeof b), "32:0:0:0:0"), b);
    field(h, "rui_song_sr", b, sizeof b);
    HX_ASSERT(strstr(b, ":16:16:0:2:0;"), b);
    field(h, "rui_song_rg", b, sizeof b);
    HX_ASSERT(!strncmp(b, "/16:16:0:2:", 11), b);
    field(h, "rui_song_cs", b, sizeof b);
    int n = 1; for (char *p = b; *p; p++) if (*p == ' ') n++;
    HX_ASSERT_EQ_INT(n, 128);
    HX_ASSERT(!strcmp(field(h, "rui_song_pos", b, sizeof b), "0:0:0:0:0"), b);
    /* the loop is nobody's edit: the snapshot's rev has to move for it */
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_render(h, 1);
    uint32_t c0 = I->rui_content_rev;
    hx_set_param(h, "song_loop", "16 32");
    hx_render(h, 1);
    HX_ASSERT(I->rui_content_rev != c0, "a loop change moves the rev");
    HX_ASSERT(!strcmp(field(h, "rui_song", b, sizeof b), "32:1:0:16:32"), b);
    song_play_from(h, 16);
    hx_render(h, 4);
    HX_ASSERT(!strncmp(field(h, "rui_song_pos", b, sizeof b), "1:16:0:", 7), b);
    /* the loop coming round is an edit of nothing: the browser runs the place
     * on by itself, and must be told */
    hx_set_param(h, "song_loop_on", "1");
    hx_render(h, 200);
    c0 = I->rui_content_rev;
    hx_render(h, 60);
    HX_ASSERT_EQ_INT((int)(I->rui_content_rev - c0), 0);          /* (and nothing said while it only plays) */
    hx_render(h, 700);                                            /* 2 s: once round at 120 */
    HX_ASSERT(I->rui_content_rev != c0, "the loop coming round moves the rev");
    hx_destroy(h);
}

/* Each clip the song plays has its picture: the notes where they start, high
 * and low apart; an edit redraws it; more notes than one snapshot may read
 * are drawn over several, the rev moving until they are. */
static void test_song_pictures(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    static char b[65536];
    hx_set_param(h, "t1_pad_mode", "0");
    song_note(h, 1, 2, 0, 60);
    song_note(h, 1, 2, 8, 72);
    HX_ASSERT(!field(h, "rui_song_pic", b, sizeof b)[0], "a clip the song does not play");
    hx_set_param(h, "song_link", "0 1 2");
    hx_set_param(h, "song_link_done", "");
    song_jobs_wait(h);
    field(h, "rui_song_pic", b, sizeof b);
    HX_ASSERT(!strcmp(b, "1:2:16:A...............X...............;"), b);
    const uint32_t settled = I->rui_content_rev;
    field(h, "rui_song_pic", b, sizeof b);
    HX_ASSERT_EQ_INT((int)(I->rui_content_rev - settled), 0);     /* drawn: the rev rests */
    hx_set_param(h, "t1_c2_note_del", "0 60");
    hx_render(h, 1);
    field(h, "rui_song_pic", b, sizeof b);
    HX_ASSERT(b[7] == '.', b);
    /* far more than one snapshot's worth */
    char k[32], v[48];
    for (int c = 0; c < 16; c++) {
        for (int i = 0; i < 256; i++) {
            snprintf(k, sizeof k, "t2_c%d_note_add", c);
            snprintf(v, sizeof v, "%d %d 100 6", (i % 64) * 6, 40 + i / 64);
            hx_set_param(h, k, v);
        }
        hx_set_param(h, "song_link", (snprintf(v, sizeof v, "%d 2 %d", 16 * (c + 2), c), v));
        hx_set_param(h, "song_link_done", "");
        song_jobs_wait(h);
    }
    int reads = 0, full = 0;
    for (uint32_t r = I->rui_content_rev - 1; r != I->rui_content_rev && reads < 40; reads++) {
        r = I->rui_content_rev;
        field(h, "rui_song_pic", b, sizeof b);
    }
    HX_ASSERT(reads > 1 && reads < 40, "drawn at once, or never done");
    for (char *p = b; (p = strstr(p, "2:")); p++)
        if (p == b || p[-1] == ';') { char *e = strchr(strchr(p + 2, ':') + 1, ':'); full += e && e[1] != '.' && e[RPIC_W] != '.'; }
    HX_ASSERT_EQ_INT(full, 16);
    hx_destroy(h);
}

static int lane_notes(hx_t *h, int t, int c, int l) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    const clip_t *cl = &dl_r(I->tracks[t].drum_clips[c], l)->clip;
    int n = 0;
    for (int i = 0; i < cl->note_count; i++) n += cl->notes[i].active;
    return n;
}

static void test_drum_clip_named(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    seq8_track_t *tr = &I->tracks[0];
    char b[8192];
    hx_set_param(h, "t0_l0_step_0_toggle", "100");          /* the active clip, 0 */
    HX_ASSERT_EQ_INT(tr->pad_mode, PAD_MODE_DRUM);
    hx_set_param(h, "t0_l0_clip_length", "16");
    const int hid = CLIP_HID0 + 3;
    char k[64];
    snprintf(k, sizeof k, "t0_c%d_ruisel", hid);
    hx_set_param(h, k, "2");
    HX_ASSERT(!field(h, "rui_dnotes", b, sizeof b)[0], "the selected clip is the one shown: empty");
    for (int play = 0; play < 2; play++) {
        if (play) { hx_set_param(h, "transport", "play"); hx_render(h, 40); HX_ASSERT(I->playing, "plays"); }
        const uint16_t st = tr->drum_current_step[2];
        const uint32_t ti = tr->drum_tick_in_step[2];
        const uint8_t gate = tr->drum_repeat_gate[2];
        static drum_pfx_t px; px = tr->drum_lane_pfx[2];
#define K(op, v) do { snprintf(k, sizeof k, "t0_c%d_l2_" op, hid); hx_set_param(h, k, v); } while (0)
        K("note_add", "0 100 24");
        K("note_add", "48 90 24");
        HX_ASSERT_EQ_INT(lane_notes(h, 0, hid, 2), 2);
        HX_ASSERT_EQ_INT(lane_notes(h, 0, 0, 2), 0);
        K("step_4_toggle", "70");
        HX_ASSERT_EQ_INT(lane_notes(h, 0, hid, 2), 3);
        K("loop_set", "8");                                  /* 0..8 */
        K("loop_double_fill", "");
        HX_ASSERT_EQ_INT(dl_r(tr->drum_clips[hid], 2)->clip.length, 16);
        HX_ASSERT_EQ_INT(dl_r(tr->drum_clips[0], 2)->clip.length, 16);
        K("loop_set", "525320");                             /* start 8, 1032.. */
        K("crop", "");
        K("pfx_set", "gate_time 250");
        K("pfx_set", "delay_level 0");
        HX_ASSERT_EQ_INT(dl_r(tr->drum_clips[hid], 2)->pfx_params.gate_time, 250);
        HX_ASSERT_EQ_INT(dl_r(tr->drum_clips[0], 2)->pfx_params.gate_time, 100);
        K("playback_dir", "1");
        K("clip_resolution", "2");
        K("beat_stretch", "-1");
        K("euclid_stamp", "0 3 100");
        snprintf(k, sizeof k, "t0_c%d_all_lanes_length", hid); hx_set_param(h, k, "12");
        snprintf(k, sizeof k, "t0_c%d_all_lanes_double_fill", hid); hx_set_param(h, k, "");
        HX_ASSERT_EQ_INT(dl_r(tr->drum_clips[hid], 5)->clip.length, 24);
        HX_ASSERT_EQ_INT(dl_r(tr->drum_clips[0], 5)->clip.length, 16);
        snprintf(k, sizeof k, "t0_c%d_all_lanes_clip_resolution", hid); hx_set_param(h, k, "3");
        snprintf(k, sizeof k, "t0_c%d_all_lanes_playback_dir", hid); hx_set_param(h, k, "1");
        snprintf(k, sizeof k, "t0_c%d_all_lanes_crop", hid); hx_set_param(h, k, "");
        K("hard_reset", "");
        HX_ASSERT_EQ_INT(lane_notes(h, 0, hid, 2), 0);
        /* what the track plays: exactly as it was */
        HX_ASSERT_EQ_INT(tr->drum_current_step[2], st);
        HX_ASSERT_EQ_INT((int)tr->drum_tick_in_step[2], (int)ti);
        HX_ASSERT_EQ_INT(tr->drum_repeat_gate[2], gate);
        HX_ASSERT(!memcmp(&px, &tr->drum_lane_pfx[2], sizeof px), "the lane's live effects were touched");
        HX_ASSERT_EQ_INT(lane_notes(h, 0, 0, 0), 1);
        HX_ASSERT_EQ_INT(lane_notes(h, 0, 0, 2), 0);
#undef K
        hx_set_param(h, "undo_restore", "1");
        snprintf(k, sizeof k, "t0_c%d_drum_clear", hid); hx_set_param(h, k, "1");
    }
    /* a lane key that names a clip never makes a melodic track a drum one */
    hx_set_param(h, "transport", "stop");
    HX_ASSERT_EQ_INT(I->tracks[1].pad_mode, 0);
    hx_set_param(h, "t1_c3_l0_note_add", "0 100 24");
    HX_ASSERT_EQ_INT(I->tracks[1].pad_mode, 0);
    hx_destroy(h);
}

static void test_transform_named(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    seq8_track_t *tr = &I->tracks[1];
    song_note(h, 1, 0, 1, 50);
    song_note(h, 1, 4, 1, 60);
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    hx_render(h, 40);
    HX_ASSERT_EQ_INT(tr->active_clip, 0);
    const uint16_t st = tr->current_step;
    hx_set_param(h, "t1_c4_clock_shift", "1");
    HX_ASSERT_EQ_INT(tr->clips[4].steps[2], 1);
    HX_ASSERT_EQ_INT(tr->clips[4].steps[1], 0);
    HX_ASSERT_EQ_INT(tr->clips[0].steps[1], 1);
    const int l0 = tr->clips[4].length;
    hx_set_param(h, "t1_c4_loop_double_fill", "");
    HX_ASSERT_EQ_INT(tr->clips[4].length, 2 * l0);
    hx_set_param(h, "t1_c4_beat_stretch", "-1");
    HX_ASSERT_EQ_INT(tr->clips[4].length, l0);
    HX_ASSERT_EQ_INT(tr->clips[0].length, l0);
    hx_set_param(h, "t1_c4_nudge", "1");
    hx_set_param(h, "t1_c4_lgto_apply", "1");
    hx_set_param(h, "t1_c4_crop", "");
    HX_ASSERT_EQ_INT(tr->current_step, st);
    /* a drum key on a melodic track, and the reverse, do nothing */
    hx_set_param(h, "t1_c4_all_lanes_length", "3");
    HX_ASSERT_EQ_INT(tr->clips[4].length, l0);
    hx_destroy(h);
}

int main(void) {
    test_asks();
    test_answers();
    test_song_fields();
    test_song_pictures();
    test_drum_clip_named();
    test_transform_named();
    printf("PASS: test_remote_ask\n");
    return 0;
}
