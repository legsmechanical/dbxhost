/* tests/test_capture_region_copy.c — a clip copy may read a song region's
 * copy (an owned hidden row), so Capture + a scene side button copies what a
 * track playing a region actually plays.
 *
 * Capture sends clip_copy / drum_clip_copy with the track's playing clip as
 * the source, which is a hidden row while a region plays; the engine clamped
 * the source to the Session rows, so the row got Session clip 15 (or nothing
 * on row 15). Checked:
 *   - clip_copy from an owned hidden row: its notes land in the Session row
 *   - drum_clip_copy from an owned hidden row: its lanes' hits land there
 *   - a hidden row no region owns is not read (still the old clamp: row 15)
 *   - a cut from a hidden row is not taken from it (a region's copy is never
 *     emptied by a Session edit)
 *   - the destination stays a Session row */
#include "s8_common.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    s8_own_rows(h, 2);
    const int C = CLIP_HID0 + 1;
    char v[64];

    /* melodic */
    s8_note(h, 0, C, 2, 60);
    s8_note(h, 0, 15, 3, 70);
    HX_ASSERT(s8_has(inst, 0, C, 2, 60), "setup: the region's copy has its note");
    snprintf(v, sizeof v, "0 %d 0 5", C);
    hx_set_param(h, "clip_copy", v);
    HX_ASSERT(s8_has(inst, 0, 5, 2, 60), "clip_copy from a region's copy: its note in row 5");
    HX_ASSERT(!s8_has(inst, 0, 5, 3, 70), "...not Session clip 15's");
    HX_ASSERT(s8_has(inst, 0, C, 2, 60), "...and the region's copy kept");

    /* a hidden row no region owns: not read */
    {
        const int U = CLIP_HID0 + 30;
        snprintf(v, sizeof v, "0 %d 0 6", U);
        hx_set_param(h, "clip_copy", v);
        HX_ASSERT(s8_has(inst, 0, 6, 3, 70), "an unowned hidden row: clamped to row 15, as before");
    }

    /* a cut from a region's copy: the copy keeps its note */
    snprintf(v, sizeof v, "0 %d 0 7", C);
    hx_set_param(h, "clip_cut", v);
    HX_ASSERT(s8_has(inst, 0, C, 2, 60), "a cut never empties a region's copy");

    /* the destination stays a Session row */
    snprintf(v, sizeof v, "0 5 0 %d", CLIP_HID0);
    s8_note(h, 0, 5, 9, 72);
    hx_set_param(h, "clip_copy", v);
    HX_ASSERT(!s8_has(inst, 0, CLIP_HID0, 9, 72), "a copy never writes a hidden row");

    /* a grown region copy: asked ahead like any grown clip, refused without
     * its room, whole with it */
    {
        clip_t *g = &inst->tracks[0].clips[C];
        HX_ASSERT(clip_grow(g, 1024), "setup: the region's copy grown");
        g->length = 1024;
        clip_insert_note(g, 900u * g->ticks_per_step, 12, 64, 100);
        clip_build_steps_from_notes(g);
        char k[64];
        snprintf(k, sizeof k, "copy_need_1_0_0_%d_0_8", C);
        hx_get_param(h, k, v, sizeof v);
        HX_ASSERT(!strcmp(v, "1"), "a grown region copy's copy is asked ahead");
        snprintf(v, sizeof v, "0 %d 0 8", C);
        hx_set_param(h, "clip_copy", v);
        HX_ASSERT(inst->tracks[0].clips[8].length != 1024, "without its room: refused, nothing copied");
        snprintf(v, sizeof v, "7 1 0 0 %d 0 8", C);
        hx_set_param(h, "copy_prep", v);
        for (int i = 0; i < 400; i++) {
            hx_get_param(h, "copy_ready", v, sizeof v);
            if (!strcmp(v, "7 1")) break;
            hx_render(h, 1);
        }
        HX_ASSERT(!strcmp(v, "7 1"), "its room is made");
        snprintf(v, sizeof v, "0 %d 0 8", C);
        hx_set_param(h, "clip_copy", v);
        HX_ASSERT(inst->tracks[0].clips[8].length == 1024 && s8_has(inst, 0, 8, 900, 64), "with its room: copied whole, step 900 in it");
    }

    /* drum: track 1, the region's drum clip, a hit on lane 5 */
    {
        seq8_track_t *tr = &inst->tracks[1];
        hx_set_param(h, "t1_l5_note_add", "0 100 6");     /* makes it a drum track */
        HX_ASSERT(tr->pad_mode == PAD_MODE_DRUM, "setup: track 1 is a drum track");
        HX_ASSERT(drum_clip_ensure(inst, tr, C) && tr->drum_clips[C], "setup: the region's drum clip");
        const uint8_t keep = tr->active_clip;
        tr->active_clip = (uint8_t)C;                     /* the lane write lands in the region's copy */
        hx_set_param(h, "t1_l5_note_add", "48 100 6");
        tr->active_clip = keep;
        HX_ASSERT(dl_owned(tr->drum_clips[C], 5) && tr->drum_clips[C]->lane_p[5]->clip.note_count == 1,
                  "setup: the region's drum clip holds its hit");
        snprintf(v, sizeof v, "1 %d 1 4", C);
        hx_set_param(h, "drum_clip_copy", v);
        const drum_clip_t *d4 = tr->drum_clips[4];
        HX_ASSERT(d4 && dl_owned(d4, 5) && d4->lane_p[5]->clip.note_count == 1
                  && d4->lane_p[5]->clip.notes[0].tick == tr->drum_clips[C]->lane_p[5]->clip.notes[0].tick,
                  "drum_clip_copy from a region's copy: its hit in row 4");
    }

    hx_destroy(h);
    printf("PASS: capture region copy (clip_copy and drum_clip_copy read an owned hidden row; an unowned one and a cut do not; "
           "the destination stays a Session row)\n");
    return 0;
}
