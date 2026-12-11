/* tests/test_convert_grown_undo.c — an undoable conversion (to Audio or a
 * Slicer, or out of either) of a track holding a clip grown past 256 steps,
 * a drum lane grown as far, or an automation lane past 512 points keeps its
 * Undo step.
 *
 * The step holds every clip of the track. The room it needs — an Undo and a
 * Redo block for each grown clip and each long lane — is asked with the
 * conversion's own (tN_convert_prep, or the convert key, which waits) and
 * made by the feeder. The conversion empties a grown clip but keeps its
 * block, so Undo puts it back whole. Checked:
 *   - the room asked is held until the convert key comes, the feeder slow
 *   - a melodic track, clips 0 and 3 grown (one past 512 notes), a
 *     3,000-point lane on clip 5: -> Audio takes its step (tN_convert_undo 1);
 *     Undo: melodic, every clip and the lane whole; Redo: Audio, empty; Undo
 *   - leaving Audio again (for melodic, for drum), then Undo
 *   - a conversion taking no step afterwards lets its grown clip's block go
 *   - a drum track with a lane grown to 1,024 steps -> a Slicer, Undo, Redo
 *   - sent straight (no prep): the convert waits for its room, then converts
 *     with its step
 *   - the song's memory refusing the room: refused (tN_convert_ready -1),
 *     the track as it was */
#include "harness.h"

#define CAP 1024
#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static int ready(hx_t *h, int t) {
    char k[32], b[16];
    snprintf(k, sizeof k, "t%d_convert_ready", t);
    hx_get_param(h, k, b, sizeof b);
    return atoi(b);
}
static int undo_said(hx_t *h, int t) {
    char k[32], b[16];
    snprintf(k, sizeof k, "t%d_convert_undo", t);
    hx_get_param(h, k, b, sizeof b);
    return atoi(b);
}
static int wait_ready(hx_t *h, int t) {
    int r = 0;
    for (int k = 0; k < 400 && ((r = ready(h, t)) == 0 || r == 2); k++) hx_render(h, 1);
    return r;
}
/* the UI's way: asked ahead, waited for, then sent with "u". The answer:
 * tN_convert_undo once converted (0 or 1), or the refusal (< 0) */
static int convert(hx_t *h, int t, const char *kind) {
    char k[40];
    snprintf(k, sizeof k, "t%d_convert_prep", t);
    hx_set_param(h, k, kind);
    const int r = wait_ready(h, t);
    if (r != 1) return r < 0 ? r : -9;
    hx_render(h, CB_GRACE_PASSES + 4);   /* the UI sends the key a tick on, blocks later */
    snprintf(k, sizeof k, "t%d_convert_to_%s", t, kind);
    hx_set_param(h, k, "u");
    if (wait_ready(h, t) != 1) return -8;
    return undo_said(h, t);
}

static int notes_at(const clip_t *cl, uint32_t tick) {
    int n = 0;
    for (int i = 0; i < cl->note_count; i++) n += cl->notes[i].active && cl->notes[i].tick == tick;
    return n;
}
static const pa_entry_t *lane9(seq8_instance_t *inst, int t, int c) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && !strcmp(inst->pa_targets[e->target], "cc:9")) return e;
    }
    return NULL;
}
static int g_n0, g_n3;
/* track 1 as set up: clip 0 1,024 steps (more than 512 notes, one at step
 * 900), clip 3 512 steps (a note at step 400), clip 5's 3,000-point lane */
static int t1_whole(seq8_instance_t *I) {
    const clip_t *a = &I->tracks[1].clips[0], *b = &I->tracks[1].clips[3];
    const pa_entry_t *e = lane9(I, 1, 5);
    return I->tracks[1].pad_mode == PAD_MODE_MELODIC_SCALE
        && a->ext && a->length == CAP && a->note_count == g_n0 && notes_at(a, ST(900)) == 1 && a->steps[900]
        && b->ext && b->length == 512 && b->note_count == g_n3 && notes_at(b, ST(400)) == 1 && b->steps[400]
        && e && e->count == 3000 && e->points[2999].tick == 2999 * 24;
}
static int t1_empty(seq8_instance_t *I) {
    const clip_t *a = &I->tracks[1].clips[0], *b = &I->tracks[1].clips[3];
    return a->note_count == 0 && b->note_count == 0 && (!a->ext || !a->steps[900]) && (!b->ext || !b->steps[400]);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;

    /* ---- track 1: two grown clips and a long lane ---- */
    {
        clip_t *a = &I->tracks[1].clips[0], *b = &I->tracks[1].clips[3];
        HX_ASSERT(clip_grow(a, CAP) && clip_grow(b, 512), "setup: grown clips");
        a->length = CAP; b->length = 512;
        for (uint32_t s = 0; s < 1000; s++) clip_insert_note(a, ST(s), 6, (uint8_t)(60 + s % 5), 100);
        clip_insert_note(b, ST(400), 6, 64, 100);
        clip_insert_note(b, ST(2), 6, 65, 100);
        clip_build_steps_from_notes(a);
        clip_build_steps_from_notes(b);
        g_n0 = a->note_count; g_n3 = b->note_count;
        HX_ASSERT(g_n0 > MAX_NOTES_PER_CLIP, "setup: past 512 notes");
        char kv[64];
        for (int k = 0; k < 3000; k++) {
            snprintf(kv, sizeof kv, "5 cc:9 %d %d", k * 24, (k * 37) % 16000);
            hx_set_param(h, "t1_pa_set", kv);
            if (k % 64 == 63) hx_render(h, 1);
        }
        hx_render(h, 6);
        HX_ASSERT(t1_whole(I), "setup: track 1 whole");
    }

    /* ---- the room held while it waits for the key, the feeder slow ---- */
    {
        clip_t *c = &I->tracks[7].clips[4];
        HX_ASSERT(clip_grow(c, 512), "setup: a grown clip on track 7 (Undo slot 4)");
        c->length = 512;
        clip_insert_note(c, ST(400), 6, 60, 100);
        clip_build_steps_from_notes(c);
        hx_render(h, CB_GRACE_PASSES + 4);
        hx_set_param(h, "t7_convert_prep", "audio");
        HX_ASSERT(wait_ready(h, 7) == 1, "control: the room made");
        I->lane_pump_inline = 0;                             /* the feeder held off, as a slow one */
        hx_render(h, CB_GRACE_PASSES + 4);
        hx_set_param(h, "t7_convert_to_audio", "u");
        hx_render(h, 4);
        I->lane_pump_inline = 1;
        HX_ASSERT(wait_ready(h, 7) == 1 && I->tracks[7].pad_mode == PAD_MODE_AUDIO && undo_said(h, 7) == 1,
                  "the room asked was held until the key came: converted, with its step");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(I->tracks[7].pad_mode == PAD_MODE_MELODIC_SCALE && c->ext && c->steps[400], "Undo puts it back whole");
    }

    /* ---- -> Audio, undoably ---- */
    HX_ASSERT(convert(h, 1, "audio") == 1, "a grown track's conversion to Audio takes its Undo step");
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_AUDIO && t1_empty(I), "converted: Audio, the clips empty");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(t1_whole(I), "Undo: melodic again, both grown clips and the long lane whole");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_AUDIO && t1_empty(I), "Redo: Audio again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(t1_whole(I), "...and Undo once more");

    /* ---- a later conversion: -> Audio, then out of it ---- */
    HX_ASSERT(convert(h, 1, "audio") == 1, "converted again, undoably");
    HX_ASSERT(convert(h, 1, "melodic") == 1, "leaving Audio takes its Undo step too");
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_MELODIC_SCALE && t1_empty(I), "melodic, empty");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_AUDIO, "Undo: Audio again");
    HX_ASSERT(convert(h, 1, "drum") == 1, "leaving Audio for a drum track takes its Undo step");
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM, "a drum track");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_AUDIO, "Undo: Audio again (its clips kept their blocks)");

    /* ---- a conversion that takes no step lets a grown clip's block go ---- */
    {
        clip_t *c = &I->tracks[6].clips[1];
        HX_ASSERT(clip_grow(c, 512), "setup: a grown clip on track 6");
        c->length = 512;
        clip_insert_note(c, ST(400), 6, 60, 100);
        clip_build_steps_from_notes(c);
        hx_set_param(h, "t6_convert_to_audio", "");          /* not undoable */
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(I->tracks[6].pad_mode == PAD_MODE_AUDIO && !c->ext && !c->steps[400 % 256],
                  "converted with no step: emptied, its block given back");
    }

    /* ---- a drum track with a grown lane -> a Slicer ---- */
    {
        hx_set_param(h, "t2_l5_note_add", "72 100 12");    /* step 3: a drum track, lane 5 owned */
        HX_ASSERT(lane_grow_request(I, 2, 0, 5, CAP), "setup: lane 5 asked to grow");
        hx_render(h, 6);
        drum_lane_t *dl = I->tracks[2].drum_clips[0]->lane_p[5];
        HX_ASSERT(dl->clip.ext && dl->clip.cap == CAP, "setup: lane 5 grew");
        dl->clip.length = CAP;
        clip_insert_note(&dl->clip, ST(900), 12, I->tracks[2].drum_lane_note[5], 100);
        clip_build_steps_from_notes(&dl->clip);
        hx_render(h, 4);
        HX_ASSERT(convert(h, 2, "slicer") == 1, "a grown lane's conversion to a Slicer takes its Undo step");
        HX_ASSERT(I->tracks[2].pad_mode == PAD_MODE_SLICER, "a Slicer");
        hx_set_param(h, "undo_restore", "1");
        const drum_clip_t *dc = I->tracks[2].drum_clips[0];
        HX_ASSERT(I->tracks[2].pad_mode == PAD_MODE_DRUM && dc && dl_owned(dc, 5)
                  && dc->lane_p[5]->clip.ext && dc->lane_p[5]->clip.steps[900] && dc->lane_p[5]->clip.steps[3],
                  "Undo: a drum track again, lane 5 whole");
        hx_set_param(h, "redo_restore", "1");
        HX_ASSERT(I->tracks[2].pad_mode == PAD_MODE_SLICER, "Redo: a Slicer again");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(I->tracks[2].pad_mode == PAD_MODE_DRUM, "...and Undo once more");
    }

    /* ---- sent straight, with no prep: it waits for its room ---- */
    {
        clip_t *c = &I->tracks[4].clips[2];
        HX_ASSERT(clip_grow(c, 768), "setup: a grown clip on track 4");
        c->length = 768;
        clip_insert_note(c, ST(700), 6, 60, 100);
        clip_build_steps_from_notes(c);
        hx_render(h, CB_GRACE_PASSES + 4);
        hx_set_param(h, "t4_convert_to_audio", "u");
        HX_ASSERT(wait_ready(h, 4) == 1, "converted once its room was made");
        HX_ASSERT(I->tracks[4].pad_mode == PAD_MODE_AUDIO && undo_said(h, 4) == 1, "with its Undo step");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(I->tracks[4].pad_mode == PAD_MODE_MELODIC_SCALE && I->tracks[4].clips[2].steps[700], "Undo puts it back");
    }

    /* ---- the song's memory refusing the room: refused, nothing changed ---- */
    {
        clip_t *c = &I->tracks[5].clips[9];
        HX_ASSERT(clip_grow(c, 2048), "setup: a clip on track 5 longer than any Undo block made");
        c->length = 2048;
        clip_insert_note(c, ST(1700), 6, 60, 100);
        clip_build_steps_from_notes(c);
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 1;
        HX_ASSERT(convert(h, 5, "audio") == -1, "refused: tN_convert_ready -1");
        hx_set_param(h, "t5_convert_cancel", "1");
        g_cb_budget = saved;
        HX_ASSERT(I->tracks[5].pad_mode == PAD_MODE_MELODIC_SCALE && c->steps[1700] && undo_said(h, 5) == 0, "the track as it was");
    }

    hx_destroy(h);
    printf("PASS: convert grown undo (grown clips, a grown lane and a 3,000-point lane: -> Audio, "
           "-> Slicer and out of Audio keep their Undo step, whole; refused whole without room)\n");
    return 0;
}
