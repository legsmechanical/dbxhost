/* tests/test_transport_stop_resets.c — what the transport's stops reset, as
 * they are today: a plain Stop (transport=stop while playing) and a panic,
 * each with the song playing, one track taken off it by a hand, another
 * waiting on a quantized launch, and song recording armed.
 *   Stop:  the transport and the song stop; each track the song still
 *          held goes back to the Session clip it was on, stopped (one a hand
 *          took stays where it is); a clip that was
 *          playing relaunches at the next Play (will_relaunch); a queued
 *          launch, a page stop, an armed take go; the song's off mask and
 *          its record arm go; Play afterwards starts the clips, not the song.
 *   Panic: the same, except nothing relaunches at the next Play.
 * The song-side shapes of these stops (seq8_song_play.c) were written apart
 * and differ in what they leave in the song's run state; this pins only what
 * can be read: the transport, every track, song_pos and song_ms. */
#include "song_test_util.h"

static hx_t *H;
static seq8_instance_t *I;

static void setup(void) {
    H = hx_create(NULL);
    I = (seq8_instance_t *)H->inst;
    HX_NO_LEAD(H);
    song_note(H, 1, 0, 0, 60);
    song_note(H, 2, 1, 4, 64);
    song_note(H, 3, 2, 8, 67);
    hx_set_param(H, "t1_launch_clip", "3");          /* track 1 on Session clip 3 before the song */
    hx_set_param(H, "song_link", "0 1 0");
    hx_set_param(H, "song_link", "0 2 1");
    hx_set_param(H, "song_link", "0 3 2");
    hx_set_param(H, "song_link_done", "");
    song_jobs_wait(H);
    hx_set_param(H, "song_rec", "1");
    song_play_from(H, 0);
    for (int k = 0; k < 400; k++) hx_render(H, 1);
    HX_ASSERT(I->playing && song_rb_pos(H).run == 1, "setup: the song is not playing");
    HX_ASSERT(I->tracks[1].active_clip == 0 && I->tracks[2].active_clip == 1, "setup: the song did not place its tracks");
    hx_set_param(H, "launch_quant", "5");
    hx_set_param(H, "t3_launch_clip", "1");          /* a hand: track 3 off the song, its launch queued */
    HX_ASSERT(song_rb_pos(H).off == 8 && I->tracks[3].queued_clip == 1, "setup: track 3 was not taken off the song with a launch queued");
    hx_set_param(H, "t2_stop_at_end", "");           /* ...and track 2 waiting on a page stop */
    HX_ASSERT(I->tracks[2].pending_page_stop, "setup: track 2 has no page stop waiting");
    HX_ASSERT(song_rb_ms(H).rec == 1, "setup: song recording is not armed");
}

static void check(const char *what, int relaunch) {
    char m[200];
    HX_ASSERT(!I->playing && I->count_in_ticks == 0, what);
    song_rb_pos_t p = song_rb_pos(H);
    snprintf(m, sizeof m, "%s: song_pos %d %u %d (want 0 0 0)", what, p.run, p.pos, p.off);
    HX_ASSERT(p.run == 0 && p.pos == 0 && p.off == 0, m);
    snprintf(m, sizeof m, "%s: song recording still armed", what);
    HX_ASSERT(song_rb_ms(H).rec == 0, m);
    for (int t = 0; t < NUM_TRACKS; t++) {
        const seq8_track_t *tr = &I->tracks[t];
        snprintf(m, sizeof m, "%s: track %d playing %d queued %d page %d armed %d rec %d", what, t,
                 tr->clip_playing, tr->queued_clip, tr->pending_page_stop, tr->record_armed, tr->recording);
        HX_ASSERT(!tr->clip_playing && tr->queued_clip == -1 && !tr->pending_page_stop && !tr->record_armed && !tr->recording, m);
    }
    /* a track the song still held: back on the Session clip it was on
     * before it; one a hand took (track 2's page stop): left where it is */
    snprintf(m, sizeof m, "%s: tracks 1, 2 on clips %d, %d (want 3, 1)", what, I->tracks[1].active_clip, I->tracks[2].active_clip);
    HX_ASSERT(I->tracks[1].active_clip == 3 && I->tracks[2].active_clip == 1, m);
    snprintf(m, sizeof m, "%s: track 3 on clip %d (want 2: taken by a hand, its launch never landed)", what, I->tracks[3].active_clip);
    HX_ASSERT(I->tracks[3].active_clip == 2, m);
    snprintf(m, sizeof m, "%s: will_relaunch on tracks 1, 2, 3: %d %d %d (want %d)", what,
             I->tracks[1].will_relaunch, I->tracks[2].will_relaunch, I->tracks[3].will_relaunch, relaunch);
    HX_ASSERT(I->tracks[2].will_relaunch == relaunch && I->tracks[3].will_relaunch == relaunch, m);
    /* Play afterwards: the clips (as they were left), never the song */
    hx_set_param(H, "transport", "play");
    for (int k = 0; k < 200; k++) hx_render(H, 1);
    snprintf(m, sizeof m, "%s: Play afterwards started the song", what);
    HX_ASSERT(I->playing && song_rb_pos(H).run == 0, m);
    snprintf(m, sizeof m, "%s: Play afterwards: track 2 playing %d (want %d)", what, I->tracks[2].clip_playing, relaunch);
    HX_ASSERT(I->tracks[2].clip_playing == relaunch, m);
    hx_set_param(H, "transport", "stop");
    hx_destroy(H);
}

int main(void) {
    setup();
    hx_set_param(H, "transport", "stop");
    check("Stop", 1);
    setup();
    hx_set_param(H, "transport", "panic");
    check("panic", 0);
    printf("PASS: Stop and panic reset the transport, every track and the song as they do today\n");
    return 0;
}
