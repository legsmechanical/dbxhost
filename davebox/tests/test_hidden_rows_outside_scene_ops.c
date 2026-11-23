/* tests/test_hidden_rows_outside_scene_ops.c — the grid's verbs stay on the 16
 * Session rows: nothing that names a row can reach a hidden one by accident. */
#include "s8_common.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    s8_own_rows(h, 2);
    const int C = CLIP_HID0 + 1;
    s8_note(h, 0, C, 2, 60);
    s8_note(h, 0, 3, 2, 62);

    hx_set_param(h, "row_clear", "3");
    HX_ASSERT(inst->tracks[0].clips[3].note_count == 0 || !s8_has(inst, 0, 3, 2, 62), "control: the row cleared");
    HX_ASSERT(s8_has(inst, 0, C, 2, 60), "row_clear reached a hidden row");

    /* a row index past the grid is clamped to the last Session row */
    s8_note(h, 0, 15, 1, 66);
    hx_set_param(h, "row_clear", "18");
    HX_ASSERT(!s8_has(inst, 0, 15, 1, 66), "control: row 18 means row 15");
    HX_ASSERT(s8_has(inst, 0, C, 2, 60), "row_clear 18 reached hidden row 18");

    hx_set_param(h, "row_copy", "18 2");
    HX_ASSERT(!s8_has(inst, 0, 2, 2, 60), "row_copy read a hidden row");

    hx_set_param(h, "t0_launch_clip", "18");
    HX_ASSERT((inst->tracks[0].active_clip < NUM_CLIPS) &&
              (inst->tracks[0].queued_clip < NUM_CLIPS), "a launch reached a hidden row");
    hx_set_param(h, "launch_scene", "18");
    for (int t = 0; t < NUM_TRACKS; t++)
        HX_ASSERT(inst->tracks[t].active_clip < NUM_CLIPS, "a scene launch reached a hidden row");

    /* index 16 names no clip */
    { char v[32] = {0};
      HX_ASSERT(!clip_idx_ok(16) && clip_idx_ok(15) && clip_idx_ok(17) && clip_idx_ok(80) && !clip_idx_ok(81) && !clip_idx_ok(-1),
                "the index check");
      hx_set_param(h, "t0_c16_length", "7");
      HX_ASSERT(inst->tracks[0].clips[16].length != 7, "index 16 took a clip write");
      HX_ASSERT(hx_get_param(h, "t0_c81_length", v, sizeof v) <= 0, "index 81 answered"); }

    /* the grid's own listing still has 16 rows */
    { static char b[4096];
      hx_get_param(h, "state", b, sizeof b);
      const char *r = strstr(b, "\"rui_index\":\"");
      if (r) { const char *e = strchr(r + 13, ';'); HX_ASSERT(e, "index"); } }

    hx_destroy(h);
    printf("PASS: hidden rows stay out of the grid's verbs\n");
    return 0;
}
