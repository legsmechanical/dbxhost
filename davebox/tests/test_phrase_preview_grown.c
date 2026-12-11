/* tests/test_phrase_preview_grown.c — the MIDI browser's in-time preview
 * (tN_audclip) into a clip grown past 256 steps, or into a drum lane grown
 * as far.
 *
 * The preview swaps the phrase in and keeps what it replaced, putting it back
 * when it ends. A grown clip's block goes with it into the backup (moved,
 * nothing copied and nothing allocated: the SPI thread never allocates), so
 * it comes back whole. Checked:
 *   - a 1,024-step clip with more than 512 notes: the phrase in place of it
 *     (built on its settings), a save meanwhile writes the original, "off"
 *     puts it back whole, and so does a load key ending it at once
 *   - a drum lane grown to 1,024 steps, previewed as one of several lanes:
 *     the same
 *   - the Undo blocks are not let go while a preview holds a grown clip
 *     (another grown clip given back meanwhile): an edit of the clip right
 *     after the preview ends is undoable whole */
#include "harness.h"

#define CAP 1024
#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static int active_notes(const clip_t *cl) {
    int n = 0;
    for (int i = 0; i < cl->note_count; i++) n += cl->notes[i].active;
    return n;
}
static int note_at(const clip_t *cl, uint32_t tick) {
    for (int i = 0; i < cl->note_count; i++) if (cl->notes[i].active && cl->notes[i].tick == tick) return 1;
    return 0;
}
static int g_n0;
static int t1_whole(const clip_t *cl) {
    return cl->ext && cl->cap == CAP && cl->length == CAP && cl->ticks_per_step == TICKS_PER_STEP
        && active_notes(cl) == g_n0 && note_at(cl, ST(900)) && cl->steps[900];
}
static char g_st[1 << 22];

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    clip_t *cl = &I->tracks[1].clips[0];

    /* ---- track 1, clip 0: 1,024 steps, more than 512 notes ---- */
    HX_ASSERT(clip_grow(cl, CAP), "setup: grown");
    hx_set_param(h, "t1_c0_length", "1024");
    for (uint32_t s = 0; s < 1000; s++) clip_insert_note(cl, ST(s), 6, (uint8_t)(50 + s % 7), 100);
    clip_build_steps_from_notes(cl);
    g_n0 = active_notes(cl);
    cl->playback_dir = 2;                                  /* a setting the phrase carries over */
    HX_ASSERT(g_n0 > MAX_NOTES_PER_CLIP && t1_whole(cl), "setup: past 512 notes, a note at step 900");
    hx_render(h, 6);

    /* ---- previewed, stopped: the phrase in place of it ---- */
    hx_set_param(h, "t1_audclip", "1 16 -1|a 0 72 100 12;a 48 74 100 12");
    HX_ASSERT(active_notes(cl) == 2 && note_at(cl, 0) && note_at(cl, 48) && cl->length == 16 && cl->steps[0],
              "the phrase is in place of the grown clip");
    HX_ASSERT(cl->playback_dir == 2, "...built on the original: its direction carried over");
    hx_get_param(h, "state_full", g_st, (int)sizeof g_st);
    {
        char want[32];
        snprintf(want, sizeof want, "%u:", (unsigned)ST(900));
        HX_ASSERT(strstr(g_st, want) && strstr(g_st, "\"t1c0_len\":1024"), "a save meanwhile writes the original, step 900 and its length");
    }
    hx_set_param(h, "t1_audclip", "off");
    HX_ASSERT(t1_whole(cl), "off: the grown clip back whole");

    /* ---- a load key ending the preview at once (aud_release_track) ---- */
    hx_set_param(h, "t1_audclip", "1 16 -1|a 0 72 100 12");
    HX_ASSERT(active_notes(cl) == 1, "control: previewing");
    aud_release_track(I, 1);
    HX_ASSERT(t1_whole(cl), "ended at once: the grown clip back whole");

    /* ---- a grown drum lane, one of several lanes previewed ---- */
    {
        hx_set_param(h, "t2_l5_note_add", "72 100 12");      /* step 3: a drum track, lane 5 owned */
        hx_set_param(h, "t2_l9_note_add", "24 100 12");      /* step 1 */
        HX_ASSERT(lane_grow_request(I, 2, 0, 5, CAP), "setup: lane 5 asked to grow");
        hx_render(h, 6);
        drum_lane_t *dl = I->tracks[2].drum_clips[0]->lane_p[5];
        HX_ASSERT(dl->clip.ext && dl->clip.cap == CAP, "setup: lane 5 grew");
        dl->clip.length = CAP;
        clip_insert_note(&dl->clip, ST(900), 12, I->tracks[2].drum_lane_note[5], 100);
        clip_build_steps_from_notes(&dl->clip);
        hx_render(h, 4);
        hx_set_param(h, "t2_audclip", "0 16 -2|L5;a 0 100 12;L9;a 48 100 12");
        dl = I->tracks[2].drum_clips[0]->lane_p[5];
        HX_ASSERT(!dl->clip.steps[3] && dl->clip.steps[0] && dl->clip.length == 16, "lane 5 holds the phrase");
        hx_set_param(h, "t2_audclip", "off");
        dl = I->tracks[2].drum_clips[0]->lane_p[5];
        HX_ASSERT(dl->clip.ext && dl->clip.cap == CAP && dl->clip.length == CAP && dl->clip.steps[3] && dl->clip.steps[900]
                  && !dl->clip.steps[0] && I->tracks[2].drum_clips[0]->lane_p[9]->clip.steps[1],
                  "off: lane 5 back whole, lane 9 as it was");
    }

    /* ---- the Undo blocks kept while a preview holds a grown clip ---- */
    {
        clip_t *other = &I->tracks[3].clips[0];
        HX_ASSERT(clip_grow(other, 512), "setup: another grown clip");
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(I->ub_blk[0][0] && I->ub_cap[0][0] >= CAP, "setup: slot 0's Undo block sized for the 1,024-step clip");
        hx_set_param(h, "t1_audclip", "1 16 -1|a 0 72 100 12");
        HX_ASSERT(clip_release_request(I, 3, 0), "setup: the other grown clip given back");
        hx_render(h, CB_GRACE_PASSES + 4);
        hx_set_param(h, "t1_audclip", "off");
        HX_ASSERT(t1_whole(cl), "control: back whole");
        hx_set_param(h, "t1_c0_clear", "1");
        HX_ASSERT(active_notes(cl) == 0, "control: cleared");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(t1_whole(cl), "an edit right after the preview is undoable whole (its Undo block kept)");
    }

    hx_destroy(h);
    printf("PASS: phrase preview grown (a 1,024-step clip past 512 notes and a 1,024-step drum lane: "
           "previewed, saved meanwhile as the original, back whole; the Undo blocks kept meanwhile)\n");
    return 0;
}
