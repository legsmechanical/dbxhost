/* tests/test_song_mute_auto_roundtrip.c — recorded mutes survive a save and
 * load, refuse a damaged file, and move with their sections. */
#include "song_test_util.h"

static void rec(hx_t *h, uint32_t tick, const char *key, const char *v) {
    song_run_to(h, tick);
    hx_set_param(h, key, v);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    static char a[SONG_BLOB_MAX], b[SONG_BLOB_MAX];
    HX_NO_LEAD(h);
    song_fill(h, 4);
    hx_set_param(h, "t6_mute", "1");
    hx_set_param(h, "song_rec", "1");
    song_play_from(h, 0);
    rec(h, 2 * TICKS_PER_STEP + 1, "t1_mute", "1");            /* section 0 */
    rec(h, SONG_BAR + 3 * TICKS_PER_STEP + 1, "t2_mute", "1"); /* section 1 */
    rec(h, 2 * SONG_BAR + 4 * TICKS_PER_STEP + 1, "t3_solo", "1"); /* section 2 */
    rec(h, 3 * SONG_BAR + 5 * TICKS_PER_STEP + 1, "t4_mute", "1"); /* section 3 */
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(inst->song.ms_n == 4, "control: four events");
    song_ms_ev_t saved[4];
    memcpy(saved, inst->song.ms, sizeof saved);

    song_save_blob(inst, a);
    HX_ASSERT(strstr(a, "\"sgm\":\"64.0|0:2:"), "the events are not in the file");
    song_load_blob(inst, a);
    HX_ASSERT(inst->song.ms_n == 4 && inst->song.ms_base_mute == 64 && inst->song.ms_base_solo == 0, "load");
    HX_ASSERT(!memcmp(saved, inst->song.ms, sizeof saved), "the events changed on load");
    song_save_blob(inst, b);
    HX_ASSERT(!strcmp(a, b), "save, load, save is not identical");

    /* damage: an event for a section that is not there ends the list there */
    {
        static char bad[SONG_BLOB_MAX];
        char *p;
        strcpy(bad, a);
        p = strstr(bad, ";2:4:");
        HX_ASSERT(p, "control: the event to damage");
        p[1] = '9';
        song_load_blob(inst, bad);
        HX_ASSERT(inst->song.ms_n == 2, "a damaged event was kept");
        strcpy(bad, a);
        p = strstr(bad, ";1:3:");
        HX_ASSERT(p, "control: out of order");
        p[1] = '3';                       /* section 3 before section 2 */
        song_load_blob(inst, bad);
        HX_ASSERT(inst->song.ms_n == 2, "an out-of-order event was kept");
        song_load_blob(inst, a);
    }

    /* insert before section 1: it and those after move on */
    hx_set_param(h, "song_ins1", "0");
    HX_ASSERT(inst->song.ms_n == 4 && inst->song.ms[0].sec == 0 && inst->song.ms[1].sec == 2 &&
              inst->song.ms[2].sec == 3 && inst->song.ms[3].sec == 4, "insert");
    /* delete the inserted one: back */
    hx_set_param(h, "song_del1", "");
    HX_ASSERT(!memcmp(saved, inst->song.ms, sizeof saved), "delete of an empty section");
    /* move the last section to the front: order is kept sorted, steps intact */
    hx_set_param(h, "song_mv3", "0");
    HX_ASSERT(inst->song.ms[0].sec == 0 && inst->song.ms[0].step == 5 &&
              inst->song.ms[1].sec == 1 && inst->song.ms[1].step == 2 &&
              inst->song.ms[2].sec == 2 && inst->song.ms[3].sec == 3, "move");
    /* a length change moves nothing */
    hx_set_param(h, "song_b0", "3");
    HX_ASSERT(inst->song.ms[0].sec == 0 && inst->song.ms[0].step == 5 && inst->song.ms_n == 4, "length");
    /* delete a section with an event: its event goes */
    hx_set_param(h, "song_del2", "");
    HX_ASSERT(inst->song.ms_n == 3 && inst->song.ms[2].sec == 2 && inst->song.ms[2].step == 4, "delete");

    /* clear: gone from the file, and the rest of the song stays */
    hx_set_param(h, "song_ms_clear", "1");
    song_save_blob(inst, b);
    HX_ASSERT(inst->song.ms_n == 0 && !strstr(b, "\"sgm\""), "clear");
    HX_ASSERT(inst->song.count == 3, "clear touched the sections");

    /* a project with no song is byte-identical to before */
    hx_set_param(h, "song_clear", "");
    HX_ASSERT(!song_has_data(inst), "no song, still data");
    hx_destroy(h);
    printf("PASS: recorded mutes save, load and move with their sections\n");
    return 0;
}
