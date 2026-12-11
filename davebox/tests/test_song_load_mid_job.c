/* tests/test_song_load_mid_job.c — a project loaded while the song is busy
 * takes the song with it, whole, and nothing of the old one finishes into the
 * new project:
 *   - a Make unique still writing its copy out (several blocks): no region of
 *     the old song is left, no row is held, no job runs on, and the loaded
 *     project is as saved — its song, its clips;
 *   - a Merge still building, the same;
 *   - the song playing: the loaded song is stopped, at its start.
 * (A recording into the song at a load: test_song_sq.c, O.) */
#include "song_test_util.h"

static char other[SONG_BLOB_MAX];

static int regions(hx_t *h) { song_rb_region_t w[SONG_RB_MAX]; return song_regions(h, w); }
static uint64_t held(const seq8_instance_t *I) {
    uint64_t m = 0;
    for (int t = 0; t < SONG_TRACKS; t++) m |= I->song.hold[t];   /* internal: the rows an edit holds (song.hold) — no read-back */
    return m;
}
/* a long melodic clip on track 1 slot 0 (so a copy takes several blocks) */
static void busy_song(hx_t *h) {
    hx_set_param(h, "t1_c0_length", "256");
    for (int s = 0; s < 64; s++) song_note(h, 1, 0, s * 4, 60 + (s % 12));
    hx_set_param(h, "song_link", "0 1 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_link", "256 1 0"); hx_set_param(h, "song_link_done", "");
}

int main(void) {
    char m[200];
    /* the project loaded over the busy one: track 2's clip B linked at 32 */
    {
        hx_t *h = hx_create(NULL);
        song_note(h, 2, 1, 0, 72);
        hx_set_param(h, "song_link", "32 2 1"); hx_set_param(h, "song_link_done", "");
        song_save_blob((seq8_instance_t *)h->inst, other);
        hx_destroy(h);
    }

    static const char *const VERB[] = { "song_unique", "song_combine" };
    static const char *const ARG[] = { "0", "0 256" };
    for (int k = 0; k < 2; k++) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        busy_song(h);
        hx_set_param(h, VERB[k], ARG[k]);
        hx_render(h, 1);
        snprintf(m, sizeof m, "setup: %s still building after one block", VERB[k]);
        HX_ASSERT(song_jobs_busy(I), m);
        song_load_blob(I, other);                     /* the project switch */
        HX_ASSERT(song_jobs_wait_n(h, 4000, 0) >= 0, "a job ran on after the load");
        hx_render(h, 16);
        song_rb_entry_t e[SONG_RB_MAX];
        snprintf(m, sizeof m, "%s at a load: %d regions, %d entries on track 1, %d on track 2 (want 1, 0, 1)",
                 VERB[k], regions(h), song_entries(h, 1, e), song_entries(h, 2, e));
        HX_ASSERT(regions(h) == 1 && song_entries(h, 1, e) == 0 && song_entries(h, 2, e) == 1, m);
        snprintf(m, sizeof m, "%s at a load: rows held %llx, in use %d", VERB[k], (unsigned long long)held(I), song_uq_rows(&I->song));
        HX_ASSERT(!held(I) && song_uq_rows(&I->song) == 0, m);   /* internal: row indices in use song-wide (song_uq_rows) — no read-back */
        HX_ASSERT(I->tracks[1].clips[0].length != 256, "the old project's clip outlived the load");
        HX_ASSERT(I->tracks[2].clips[1].length > 0, "the loaded project's clip did not load");
        /* and the next save is the loaded project, not a mix */
        song_save_blob(I, song_blob);
        snprintf(m, sizeof m, "%s at a load: the next save holds the old song", VERB[k]);
        HX_ASSERT(!strstr(song_blob, ":256:") && strstr(song_blob, "\"sgr\":\"2:32:"), m);
        hx_destroy(h);
    }

    /* ---- the song playing at a load: the loaded one is stopped ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        busy_song(h);
        song_play_from(h, 0);
        hx_render(h, 64);
        HX_ASSERT(song_rb_pos(h).run, "setup: the song plays");
        song_load_blob(I, other);
        hx_render(h, 8);
        HX_ASSERT(!song_rb_pos(h).run && regions(h) == 1, "the loaded song runs, or is not the loaded one");
        hx_set_param(h, "transport", "stop");
        hx_render(h, 4);
        hx_destroy(h);
    }

    printf("PASS: a project loaded while the song is busy takes the song with it, whole\n");
    return 0;
}
