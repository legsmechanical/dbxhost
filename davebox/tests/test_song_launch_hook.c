/* tests/test_song_launch_hook.c — every kind of launch lands in the song
 * through one call, song_track_launched (the end of track_launch_at): a
 * hand's at its quantized boundary, Now, a scene queued to the bar (the page
 * stop's queued clip) and a song section's. What must follow any launch is
 * written once, there; this pins that each kind reaches it, with the clip
 * that landed and the kind it was. (Under the tests the song keeps the last
 * call per track: song_t.t_launched / t_launch_clip / t_launch_how.) */
#include "song_test_util.h"

static hx_t *H;
static seq8_instance_t *I;

static void fresh(void) {
    H = hx_create(NULL);
    I = (seq8_instance_t *)H->inst;
    HX_NO_LEAD(H);
    for (int c = 0; c < 4; c++) song_note(H, 1, c, 0, 60 + c);
}

/* the hook was called on track 1 since n0, last with this clip and kind */
static void landed(uint32_t n0, int clip, uint32_t how, const char *what) {
    char m[200];
    const song_t *s = &I->song;
    snprintf(m, sizeof m, "%s: the launch did not land in the song (calls %u -> %u)", what, n0, s->t_launched[1]);
    HX_ASSERT(s->t_launched[1] > n0, m);
    snprintf(m, sizeof m, "%s: landed clip %d, kind %u (want clip %d, kind %u)", what,
             s->t_launch_clip[1], s->t_launch_how[1], clip, how);
    HX_ASSERT(s->t_launch_clip[1] == clip && s->t_launch_how[1] == how, m);
    HX_ASSERT(I->tracks[1].active_clip == clip && I->tracks[1].clip_playing, what);
}

int main(void) {
    uint32_t n0;

    /* Now (the default launch_quant): at once, on the SPI thread */
    fresh();
    hx_set_param(H, "transport", "play_focus:1:0");
    hx_render(H, 50);
    n0 = I->song.t_launched[1];
    hx_set_param(H, "t1_launch_clip", "1");
    landed(n0, 1, TRACK_LAUNCH_NOW, "Now");

    /* a hand's, quantized: at its boundary */
    hx_set_param(H, "launch_quant", "1");          /* 1/16 */
    n0 = I->song.t_launched[1];
    hx_set_param(H, "t1_launch_clip", "2");
    HX_ASSERT(I->song.t_launched[1] == n0, "quantized: landed before its boundary");
    hx_render(H, 40);
    landed(n0, 2, TRACK_LAUNCH_HAND, "1/16");

    /* a scene queued to the bar: the page stop launches the queued clip */
    n0 = I->song.t_launched[1];
    hx_set_param(H, "launch_scene_quant", "3");
    HX_ASSERT(I->tracks[1].pending_page_stop, "scene to the bar: no page stop armed");
    hx_render(H, 800);                             /* (a bar is ~750 blocks at 120 BPM) */
    landed(n0, 3, TRACK_LAUNCH_PAGE, "scene to the bar");
    hx_set_param(H, "transport", "stop");
    hx_destroy(H);

    /* a song section: its clip, a tick count into it */
    fresh();
    hx_set_param(H, "song_link", "0 1 2");
    hx_set_param(H, "song_link_done", "");
    song_jobs_wait(H);
    n0 = I->song.t_launched[1];
    song_play_from(H, 0);
    for (int k = 0; k < 50; k++) hx_render(H, 1);
    HX_ASSERT(song_rb_pos(H).run == 1, "song: not playing");
    HX_ASSERT(I->song.t_launched[1] > n0, "song: its section's launch did not land in the song");
    HX_ASSERT(I->song.t_launch_clip[1] == 2 && I->song.t_launch_how[1] < TRACK_LAUNCH_NOW,
              "song: the section's launch landed as another kind or clip");
    hx_set_param(H, "transport", "stop");
    hx_destroy(H);

    printf("PASS: every kind of launch lands in the song through song_track_launched\n");
    return 0;
}
