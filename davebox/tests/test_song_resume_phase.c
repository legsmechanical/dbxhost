/* tests/test_song_resume_phase.c — a resume lands on the bar with every playhead
 * where an uninterrupted song would have it, also mid-section and across a loop
 * wrap that happened while nobody was following. */
#include "song_test_util.h"

#define LEN 32   /* a 2-bar clip, so being in its second bar is visible */

typedef struct { uint16_t step, drum; uint32_t tis; uint8_t sec, clip; } snap_t;

static hx_t *make(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    for (int c = 0; c < 3; c++) {
        inst->tracks[1].clips[c].length = LEN;
        hx_lane_w(inst->tracks[0].drum_clips[c], 0)->clip.length = LEN;
        song_note(h, 1, c, 3, 60 + c);
        song_note(h, 1, c, 20, 70 + c);
    }
    song_fill(h, 3);
    hx_set_param(h, "song_b0", "4");
    hx_set_param(h, "song_b1", "3");
    hx_set_param(h, "song_b2", "2");
    hx_set_param(h, "song_loop", "1 2");
    hx_set_param(h, "song_loop_on", "1");
    return h;
}
static snap_t snap(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    snap_t s = { inst->tracks[1].current_step, inst->tracks[0].drum_current_step[0],
                 inst->tracks[1].tick_in_step, inst->song.cur, inst->tracks[1].active_clip };
    return s;
}

/* The same song with a hand launch at `leave` and a resume tapped at `tap`. */
static void check(uint32_t leave, uint32_t tap, uint32_t land) {
    static song_on_t ref[1024];
    char m[160];
    hx_t *a = make();
    song_cap_reset(a);
    song_play_from(a, 0);
    song_run_to(a, land + 2);
    snap_t want = snap(a);
    song_run_to(a, land + 6 * SONG_BAR);
    int ref_n = 0;
    for (int i = 0; i < song_on_n; i++) if (song_ons[i].tick >= land) ref[ref_n++] = song_ons[i];
    hx_destroy(a);

    hx_t *b = make();
    seq8_instance_t *inst = (seq8_instance_t *)b->inst;
    song_cap_reset(b);
    song_play_from(b, 0);
    song_run_to(b, leave);
    hx_set_param(b, "t1_launch_clip", "2");
    HX_ASSERT(inst->song.run == SONG_ENDED, "control: the hand ended the song");
    song_run_to(b, tap);
    hx_set_param(b, "song_resume", "0");
    HX_ASSERT(inst->song.run == SONG_ENDED, "the resume landed before the bar");
    song_run_to(b, land - 1);
    HX_ASSERT(inst->song.run == SONG_ENDED, "the resume landed early");
    song_run_to(b, land + 2);
    HX_ASSERT(inst->song.run == SONG_RUNNING, "the resume did not land on the bar");
    snap_t got = snap(b);
    snprintf(m, sizeof m, "at %u: section %u clip %u step %u.%u drum %u, want section %u clip %u step %u.%u drum %u",
             land, got.sec, got.clip, got.step, got.tis, got.drum, want.sec, want.clip, want.step, want.tis, want.drum);
    HX_ASSERT(got.sec == want.sec && got.clip == want.clip && got.step == want.step &&
              got.tis == want.tis && got.drum == want.drum, m);

    /* and it plays on exactly as if never left */
    song_run_to(b, land + 6 * SONG_BAR);
    int k = 0;
    while (k < song_on_n && song_ons[k].tick < land) k++;
    snprintf(m, sizeof m, "after the resume at %u: %d note-ons, want %d", land, song_on_n - k, ref_n);
    HX_ASSERT(song_on_n - k == ref_n, m);
    for (int i = 0; i < ref_n; i++) {
        snprintf(m, sizeof m, "note-on %d after the resume: %u@%u, want %u@%u", i,
                 song_ons[k + i].note, song_ons[k + i].tick, ref[i].note, ref[i].tick);
        HX_ASSERT(song_ons[k + i].tick == ref[i].tick && song_ons[k + i].note == ref[i].note, m);
    }
    hx_set_param(b, "transport", "stop");
    song_flush(b);
    HX_ASSERT(!song_hung(), "a note hung");
    hx_destroy(b);
}

int main(void) {
    /* mid-section, in the clip's second bar */
    check(SONG_BAR / 2, 2 * SONG_BAR + 10, 3 * SONG_BAR);
    /* on the first bar of the next section */
    check(SONG_BAR + 5, 3 * SONG_BAR + 10, 4 * SONG_BAR);
    /* past the loop's wrap (section 2 back to 1) */
    check(SONG_BAR, 9 * SONG_BAR + 10, 10 * SONG_BAR);
    printf("PASS: a resume lands where the song would be\n");
    return 0;
}
