/* tests/test_unused_song_rows.c — a song row nobody has used yet.
 *
 * The song's rows past the Session clips are memory only backed once a row is
 * first used (hid_row_ensure). Until then a row holds no clip at all, not
 * even an empty one: its step arrays point nowhere. Anything that names such
 * a row by index must leave it alone:
 *   - reading a clip value on it answers "nothing there" (-1)
 *   - an audio wipe or chop aimed at it does nothing
 * and neither may make the row appear used. */
#include "harness.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    const int c = CLIP_HID0 + 3;
    char key[48], b[512];
    HX_ASSERT(!hid_row_inited(inst, c), "control: the row is unused");

    const char *subs[] = { "_step_0", "_steps", "_step_0_notes", "_length", "_active" };
    for (int i = 0; i < (int)(sizeof subs / sizeof subs[0]); i++) {
        snprintf(key, sizeof key, "t0_c%d%s", c, subs[i]);
        HX_ASSERT(hx_get_param(h, key, b, sizeof b) < 0, "a read on an unused row answers nothing there");
    }
    hx_set_param(h, "t4_pad_mode", "3");          /* an Audio track: its keys are live */
    snprintf(b, sizeof b, "%d", c);
    hx_set_param(h, "t4_au_wipe", b);
    hx_set_param(h, "t5_pad_mode", "4");          /* a Slicer: chop is live there */
    snprintf(key, sizeof key, "t5_au_chop");
    hx_set_param(h, key, b);
    HX_ASSERT(!hid_row_inited(inst, c), "an audio wipe or chop left the row unused");

    /* control: a used row still answers */
    hx_set_param(h, "t0_c0_step_0_toggle", "60 100");
    HX_ASSERT(hx_get_param(h, "t0_c0_step_0", b, sizeof b) > 0, "control: a Session clip answers");

    hx_destroy(h);
    printf("PASS: unused song rows (reads answer nothing; audio wipe/chop leave them alone)\n");
    return 0;
}
