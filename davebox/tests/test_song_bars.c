/* tests/test_song_bars.c — how long a section plays: its own bars, else its
 * scene's bars, else the scene's longest clip. The digest reports what was set
 * apart from what is in effect, so the UI can show AUTO. */
#include "song_test_util.h"

static void digest_raw(hx_t *h, char *out, int n) {
    char b[320];
    hx_get_param(h, "song_digest", b, sizeof b);
    const char *p = strchr(b, '|');
    HX_ASSERT(p, "digest has lengths");
    p = strchr(p + 1, '|');
    HX_ASSERT(p, "digest has the set scene lengths");
    snprintf(out, (size_t)n, "%s", p + 1);
}

/* The tick the song moved off section 0. */
static uint32_t first_change(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    song_play_from(h, 0);
    song_run_to(h, 1);
    int guard = 4000000;
    while (inst->playing && inst->song.cur == 0 && guard-- > 0) hx_render(h, 1);
    HX_ASSERT(guard > 0 && inst->playing, "the song moved on");
    uint32_t t = inst->song.sec_start * TICKS_PER_STEP;
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    return t;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char raw[128];
    HX_NO_LEAD(h);
    inst->tracks[1].clips[0].length = 32;      /* scene 0 is 2 bars by itself */
    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 1, 0, 62);
    song_fill(h, 2);

    digest_raw(h, raw, sizeof raw);
    HX_ASSERT(!strcmp(raw, "0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0"), raw);
    HX_ASSERT(first_change(h) == 2 * SONG_BAR, "auto: the longest clip");

    hx_set_param(h, "scene_bars_0", "3");
    digest_raw(h, raw, sizeof raw);
    HX_ASSERT(!strncmp(raw, "3.0.", 4), raw);
    HX_ASSERT(first_change(h) == 3 * SONG_BAR, "the scene's bars beat auto");

    hx_set_param(h, "song_b0", "1");
    HX_ASSERT(first_change(h) == SONG_BAR, "the section's bars beat the scene's");

    hx_set_param(h, "song_b0", "0");
    HX_ASSERT(first_change(h) == 3 * SONG_BAR, "section back to auto = the scene's");

    hx_set_param(h, "scene_bars_0", "0");
    digest_raw(h, raw, sizeof raw);
    HX_ASSERT(!strncmp(raw, "0.0.", 4), raw);
    HX_ASSERT(first_change(h) == 2 * SONG_BAR, "scene back to auto");

    hx_destroy(h);
    printf("PASS: song_bars\n");
    return 0;
}
