/* tests/test_slicer_slot_still_16.c — the Slicer's slot stays at column 16, and
 * the hidden rows around it never disturb it. */
#include "s8_common.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    HX_ASSERT(AU_SLC == 16 && CLIP_HID0 == 17 && CLIP_SLOTS == 81, "the layout");
    HX_ASSERT(CLIP_SLOTS - CLIP_HID0 == SONG_MAX_SECTIONS, "a hidden row per section");

    hx_set_param(h, "t4_pad_mode", "1");
    hx_set_param(h, "t4_convert_to_slicer", "1");
    HX_ASSERT(inst->tracks[4].pad_mode == PAD_MODE_SLICER, "setup");
    au_clip_t *slot = &inst->au_store[4][AU_SLC];
    slot->pitch = 7;

    /* every clip of a Slicer, hidden ones included, plays the one slot */
    HX_ASSERT(au_cl(inst, 4, 3) == slot && au_cl(inst, 4, CLIP_HID0 + 5) == slot, "au_cl");

    /* the hidden store maps back to its own clip, and the slot to none */
    HX_ASSERT(au_lclip(&inst->au_store[4][CLIP_HID0 + 5]) == &inst->tracks[4].clips[CLIP_HID0 + 5], "hidden");
    HX_ASSERT(au_lclip(&inst->au_store[4][3]) == &inst->tracks[4].clips[3], "session");
    HX_ASSERT(au_lclip(slot) == NULL, "the slot is no clip's");

    /* releasing the song's rows leaves the Slicer's sound alone */
    s8_own_rows(h, 3);
    song_reset(inst);
    HX_ASSERT(slot->pitch == 7, "resetting hidden rows wiped the Slicer's slot");

    /* the progress key still resolves */
    { char b[32];
      au_ld_key = 4 * CLIP_SLOTS + AU_SLC; au_ld_done = 5; au_ld_total = 10;
      hx_get_param(h, "t4_au_progress_3", b, sizeof b);
      HX_ASSERT(!strcmp(b, "5 10"), "progress");
      au_ld_key = -1; au_ld_done = au_ld_total = 0; }

    hx_destroy(h);
    printf("PASS: the Slicer's slot is still column 16\n");
    return 0;
}
