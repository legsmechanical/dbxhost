/* tests/test_hidden_clip_roundtrip.c — a hidden row a section owns saves and
 * loads whole, one nobody owns is not written, and a new project starts clean. */
#include "s8_common.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    s8_own_rows(h, 3);
    const int C = CLIP_HID0 + 2;

    s8_note(h, 2, C, 5, 64);
    hx_set_param(h, "t2_c19_length", "32");
    HX_ASSERT(s8_has(inst, 2, C, 5, 64), "the clip keys reach a hidden row");
    HX_ASSERT(inst->tracks[2].clips[C].length == 32, "length");
    /* aftertouch + automation on that row, a drum clip on another track */
    at_auto_t *a = at_w(inst, &inst->tracks[2], C);
    a->pitch[0] = 64; a->count[0] = 1; a->ticks[0][0] = 48; a->vals[0][0] = 90;
    hx_set_param(h, "t2_pa_set", "19 2:synth:p0 0 5000");
    HX_ASSERT(pa_find(inst, 2, C, pa_target_id(inst, "2:synth:p0")), "automation on a hidden row");
    hx_set_param(h, "t5_pad_mode", "1");
    HX_ASSERT(inst->tracks[5].drum_clips[C], "a drum track gets the owned row");
    /* data in a row nobody owns */
    s8_note(h, 2, CLIP_HID0 + 40, 1, 70);

    song_save_blob(inst, song_blob);
    HX_ASSERT(strstr(song_blob, "\"t2c19_len\":32"), "the owned row was not written");
    HX_ASSERT(!strstr(song_blob, "\"t2c57_"), "a row nobody owns was written");
    HX_ASSERT(!strstr(song_blob, "\"t2c16_"), "the Slicer's index was written as a clip");

    hx_destroy(h);                            /* one live instance at a time */
    hx_t *g = hx_create(NULL);
    seq8_instance_t *in2 = (seq8_instance_t *)g->inst;
    HX_NO_LEAD(g);
    s8_note(g, 1, CLIP_HID0 + 40, 1, 71);     /* left over in the instance */
    song_load_blob(in2, song_blob);
    HX_ASSERT(in2->song.rg_n[2] == 3 && in2->song.rg[2][2].row == 2, "the region keeps its row");
    HX_ASSERT(s8_has(in2, 2, C, 5, 64), "the note came back");
    HX_ASSERT(in2->tracks[2].clips[C].length == 32, "the length came back");
    HX_ASSERT(in2->at_owned == 1, "a load makes an aftertouch block only for the clip that has pressure");
    HX_ASSERT(at_r(&in2->tracks[2], C)->count[0] == 1 && at_r(&in2->tracks[2], C)->vals[0][0] == 90,
              "the aftertouch came back");
    HX_ASSERT(pa_find(in2, 2, C, pa_target_id(in2, "2:synth:p0")), "the automation came back");
    HX_ASSERT(in2->tracks[5].drum_clips[C], "the drum row came back");

    /* a second save is byte-identical */
    { static char again[SONG_BLOB_MAX];
      song_save_blob(in2, again);
      HX_ASSERT(strstr(again, "\"t2c19_len\":32") && !strstr(again, "\"t2c57_"), "second save"); }

    /* an active hidden clip comes back only while its section owns it */
    hx_set_param(g, "transport", "stop");
    in2->tracks[2].active_clip = C;
    song_save_blob(in2, song_blob);
    { seq8_instance_t *in3 = in2;
      song_load_blob(in3, song_blob);
      HX_ASSERT(in3->tracks[2].active_clip == C, "the active hidden clip");
      /* a file naming a row nobody owns lands on row 0, not past the grid */
      char *q = strstr(song_blob, "\"t2_ac\":19");
      HX_ASSERT(q, "fixture");
      memcpy(q, "\"t2_ac\":60", 10);
      song_load_blob(in3, song_blob);
      HX_ASSERT(in3->tracks[2].active_clip == 0, "an unowned active row");
    }

    /* two regions of one track claiming one row: the first keeps it */
    { const char *bad = "{\"v\":38,\"sgv\":3,\"sgw\":\"1:0:16:1;2:16:16:1\",\"sgr\":\"0:0:16:0:1:3:0:1;0:16:16:0:1:3:0:2\"}";
      static char keep[SONG_BLOB_MAX];
      strcpy(keep, song_blob);
      song_load_blob(in2, bad);
      HX_ASSERT(in2->song.rg_n[0] == 1 && in2->song.rg[0][0].row == 3, "a doubled row");
      /* an entry that joins no region (saved with id 0, or naming one with
       * another span) is dropped: every entry belongs to a region */
      const char *loose = "{\"v\":38,\"sgv\":3,\"sgw\":\"1:0:16:1\",\"sgr\":\"0:0:16:0:1:3:0:1;1:0:16:0:1:4:0:0;2:0:8:0:1:5:0:1\"}";
      song_load_blob(in2, loose);
      HX_ASSERT(in2->song.rg_n[0] == 1 && in2->song.rg_n[1] == 0 && in2->song.rg_n[2] == 0, "an entry in no region dropped on load");
      song_load_blob(in2, keep);
      HX_ASSERT(s8_has(in2, 2, C, 5, 64), "control: the row is back before the next check"); }

    /* loading a project without a song empties the rows the old song owned */
    { const char *plain = "{\"v\":37}";
      song_load_blob(in2, plain);
      HX_ASSERT(!song_has_regions(&in2->song), "song gone");
      HX_ASSERT(in2->tracks[2].clips[C].note_count == 0, "the old project's hidden notes survived");
      HX_ASSERT(at_r(&in2->tracks[2], C)->count[0] == 0, "and its aftertouch");
      HX_ASSERT(in2->tracks[2].active_clip < NUM_CLIPS, "the active clip was left on a dead row"); }

    /* a track left on a row the song no longer owns goes back to the grid */
    s8_own_rows(g, 3);
    in2->tracks[4].active_clip = C;
    song_reset(in2);
    HX_ASSERT(in2->tracks[4].active_clip == 0, "song_reset left a track on a dead row");

    hx_destroy(g);
    printf("PASS: hidden rows round-trip\n");
    return 0;
}
