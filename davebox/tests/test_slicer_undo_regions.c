/* tests/test_slicer_undo_regions.c — a Slicer chop edit takes its Undo step
 * whatever the song holds.
 *
 * A chop edit renumbers the steps of every clip of the track: the Session
 * rows and the song's region copies (owned hidden rows) alike. The step held
 * only the 16 Session rows, so with any region copy in the song it was not
 * taken at all. Now the step holds the track's region copies' notes too.
 * Checked:
 *   - with region copies, opening the chop editor takes the step
 *   - a split and a merge in one visit: Undo brings back the slot, the Session
 *     clip and every region copy's notes, the merged notes apart again
 *   - Redo puts the visit back, and Undo after it again
 *   - a region copy let go since (its row now another region's): the step
 *     goes, the row is never written with the old notes
 *   - a row owned since that holds notes on the track: refused whole
 *   - no room yet for the copies' notes (the feeder has not made it): no
 *     step, as before, and nothing half */
#include "s8_common.h"
#include <sys/stat.h>
#include <unistd.h>

#define AUS(t)    (&inst->au_store[(t)][AU_SLC])

static char g_root[256];
static void put_le16(FILE *f, int v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put_le32(FILE *f, uint32_t v) { put_le16(f, (int)(v & 0xFFFF)); put_le16(f, (int)(v >> 16)); }
static void write_ramp(const char *path, double secs) {
    FILE *f = fopen(path, "wb");
    uint32_t n = (uint32_t)(44100 * secs), i;
    fwrite("RIFF", 1, 4, f); put_le32(f, 36 + n * 2); fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16); put_le16(f, 1); put_le16(f, 1); put_le32(f, 44100); put_le32(f, 88200);
    put_le16(f, 2); put_le16(f, 16);
    fwrite("data", 1, 4, f); put_le32(f, n * 2);
    for (i = 0; i < n; i++) put_le16(f, (int)(1 + i % 30000));
    fclose(f);
}
static int wait_loaded(hx_t *h, int t, int c) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int i = 0; i < 4000; i++) {
        hx_render(h, 1);
        if (au_cl(inst, t, c)->state != 1) return au_cl(inst, t, c)->state;
        usleep(1000);
    }
    return au_cl(inst, t, c)->state;
}
/* the song owns rows 0..n-1 (as a store write, gen moves: the run checks it) */
static void own(hx_t *h, int n) {
    s8_own_rows(h, n);
    song_gen_bump(&((seq8_instance_t *)h->inst)->song);
}
/* a Slicer on t4, the ramp in 16 even chops, the song owning `rows` rows
 * (the feeder has not run since: no room for the copies yet) */
static hx_t *rig(int rows) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    HX_NO_LEAD(h);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char p[400];
    snprintf(inst->state_path, sizeof inst->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
    snprintf(p, sizeof p, "%s/proj/dAVEBOx", g_root);
    mkdir(p, 0775);
    hx_set_param(h, "t4_convert_to_slicer", "");
    HX_ASSERT(inst->tracks[4].pad_mode == PAD_MODE_SLICER, "rig: t4 is not a Slicer");
    snprintf(p, sizeof p, "%d|%s/src/ramp.wav", AU_SLC, g_root);
    hx_set_param(h, "t4_au_pick", p);
    HX_ASSERT(wait_loaded(h, 4, AU_SLC) == 2, "rig: the ramp did not load");
    hx_set_param(h, "t4_au_set_even", "16 16");
    own(h, rows);
    return h;
}
static void split3(hx_t *h) {                /* a chop inside 3: chops 3.. move up */
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char b[64];
    snprintf(b, sizeof b, "16 %u", (AUS(4)->sl[2].start + AUS(4)->sl[3].start) / 2);
    hx_set_param(h, "t4_au_mark_add", b);
}

int main(void) {
    char p[400];
    snprintf(g_root, sizeof g_root, "/tmp/hx_slcundo_%d", (int)getpid());
    mkdir(g_root, 0775);
    snprintf(p, sizeof p, "%s/src", g_root); mkdir(p, 0775);
    snprintf(p, sizeof p, "%s/proj", g_root); mkdir(p, 0775);
    snprintf(p, sizeof p, "%s/src/ramp.wav", g_root); write_ramp(p, 1.0);

    hx_t *h = rig(2);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    const int C = CLIP_HID0 + 1, D = CLIP_HID0;

    /* the Session clip and two region copies */
    s8_note(h, 4, 0, 0, 5);
    s8_note(h, 4, C, 0, 5);
    s8_note(h, 4, C, 3, 4);
    s8_note(h, 4, C, 4, 6);
    s8_note(h, 4, C, 6, 2);
    s8_note(h, 4, D, 1, 9);
    hx_render(h, 2);
    HX_ASSERT(s8_has(inst, 4, C, 3, 4) && s8_has(inst, 4, D, 1, 9), "setup: the region copies hold their notes");

    /* ---- the step is taken ---- */
    hx_set_param(h, "t4_au_undo_slc", "");
    HX_ASSERT(inst->undo_valid && inst->undo_slc_t == 4, "with region copies the chop editor took no Undo step");

    /* ---- a split, then a merge, in one visit ---- */
    split3(h);                                   /* C: 5->6, 4->5, 6->7; D: 9->10; Session 5->6 */
    HX_ASSERT(AUS(4)->nslices == 17 && s8_has(inst, 4, C, 3, 5) && s8_has(inst, 4, D, 1, 10), "setup: the split renumbered the copies");
    hx_set_param(h, "t4_au_mark_del", "16 6");   /* chop 6 into 5: C 6->5, 7->6; D 10->9 */
    HX_ASSERT(AUS(4)->nslices == 16 && s8_has(inst, 4, C, 0, 5) && s8_has(inst, 4, C, 3, 5) && s8_has(inst, 4, C, 4, 6),
              "setup: the merge put two of the copy's notes on one chop");

    s8_note(h, 4, C, 8, 3);                      /* a step added since (not an Undo step of its own) */
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(strcmp(inst->last_restore_info, "none"), "Undo refused the visit");
    HX_ASSERT(AUS(4)->nslices == 16 && s8_has(inst, 4, 0, 0, 5), "Undo: the slot and the Session clip back");
    HX_ASSERT(s8_has(inst, 4, C, 0, 5) && s8_has(inst, 4, C, 3, 4) && s8_has(inst, 4, C, 4, 6) && s8_has(inst, 4, C, 6, 2)
              && !s8_has(inst, 4, C, 3, 5) && inst->tracks[4].clips[C].note_count == 4
              && !inst->tracks[4].clips[C].notes[4].active,
              "Undo: the region copy's notes back, the merged ones apart, nothing past them");
    HX_ASSERT(s8_has(inst, 4, D, 1, 9) && inst->tracks[4].clips[D].note_count == 1, "Undo: the other copy back");
    HX_ASSERT(inst->tracks[4].clips[C].steps[3] && inst->tracks[4].clips[C].step_notes[3][0] == 4,
              "Undo: the copy's steps rebuilt from its notes");

    /* ---- Redo (which takes the Undo side again), and Undo again ---- */
    inst->shu_n[0] = 0;                          /* (what the Undo side held: Redo must take it anew) */
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(strcmp(inst->last_restore_info, "none") && s8_has(inst, 4, C, 3, 5) && !s8_has(inst, 4, C, 3, 4),
              "Redo did not put the visit back in the copy");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(s8_has(inst, 4, C, 3, 4) && !s8_has(inst, 4, C, 3, 5), "Undo after Redo did not bring the copy back again");
    HX_ASSERT(inst->redo_valid, "setup: a Redo step");
    song_row_release(inst, 4, 0);                /* row D let go: the Redo step naming it goes */
    HX_ASSERT(!inst->redo_valid, "a released copy's Redo step was kept");

    /* ---- a copy let go since: the step goes, the row is not written ---- */
    hx_set_param(h, "t4_au_undo_slc", "");
    split3(h);
    HX_ASSERT(inst->undo_valid && inst->undo_slc_t == 4, "setup: a second visit's step");
    song_row_release(inst, 4, 1);                /* row C let go (Clear Song, any edit that frees it) */
    HX_ASSERT(!inst->tracks[4].clips[C].note_count, "setup: the row is empty");
    HX_ASSERT(!inst->undo_valid, "a released copy's step was kept");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(AUS(4)->nslices == 17 && !inst->tracks[4].clips[C].note_count,
              "a released copy's step still wrote its old notes into the row");

    hx_destroy(h);

    /* ---- a row owned since, holding notes on the track: refused whole ---- */
    h = rig(1);
    inst = (seq8_instance_t *)h->inst;
    s8_note(h, 4, 0, 0, 5);
    s8_note(h, 4, D, 2, 7);
    hx_render(h, 2);
    hx_set_param(h, "t4_au_undo_slc", "");
    split3(h);
    HX_ASSERT(inst->undo_valid && inst->undo_slc_t == 4, "setup: the step");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(strcmp(inst->last_restore_info, "none") && AUS(4)->nslices == 16 && s8_has(inst, 4, D, 2, 7), "setup: Undo");
    own(h, 2);                                   /* a region copy made since... */
    {
        clip_t *g = &inst->tracks[4].clips[C];
        clip_insert_note(g, 5u * g->ticks_per_step, 24, 10, 100);  /* ...numbered by the chops Redo brings */
        clip_build_steps_from_notes(g);
    }
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(!strcmp(inst->last_restore_info, "none") && AUS(4)->nslices == 16 && s8_has(inst, 4, D, 2, 7),
              "a copy made since the Undo: Redo was not refused whole");
    /* the Undo side */
    hx_set_param(h, "t4_au_undo_slc", "");
    split3(h);                                   /* D 7->8, C 10->11 */
    own(h, 3);
    {
        clip_t *g = &inst->tracks[4].clips[CLIP_HID0 + 2];
        clip_insert_note(g, 5u * g->ticks_per_step, 24, 9, 100);
        clip_build_steps_from_notes(g);
    }
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!strcmp(inst->last_restore_info, "none") && AUS(4)->nslices == 17 && s8_has(inst, 4, D, 2, 8),
              "a copy made since the step: Undo was not refused whole");
    /* a copy with no room left for the step's notes (its block let go since) */
    hx_set_param(h, "t4_au_undo_slc", "");
    split3(h);                                   /* D 8->9 */
    {
        clip_t *g = &inst->tracks[4].clips[D];
        const uint16_t nc = g->note_cap;
        g->note_cap = 0;
        hx_set_param(h, "undo_restore", "1");
        g->note_cap = nc;
    }
    HX_ASSERT(!strcmp(inst->last_restore_info, "none") && AUS(4)->nslices == 18 && s8_has(inst, 4, D, 2, 9),
              "a copy without room for the step's notes: Undo was not refused whole");
    /* a row no longer a region copy (the song's regions changed under it) */
    hx_set_param(h, "t4_au_undo_slc", "");
    split3(h);                                   /* D 9->10 */
    own(h, 1);                                   /* rows C and E no longer the song's */
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!strcmp(inst->last_restore_info, "none") && AUS(4)->nslices == 19 && s8_has(inst, 4, D, 2, 10),
              "a row no longer a region copy: Undo was not refused whole");
    hx_destroy(h);

    /* ---- no room yet for the copies (the feeder has not run): no step ---- */
    h = rig(1);
    inst = (seq8_instance_t *)h->inst;
    for (int s = 0; s < 64; s++) s8_note(h, 1, D, s, 60);  /* a melodic track's copy: no room for it */
    hx_render(h, 2);
    HX_ASSERT(inst->shu_cap[0] == 0, "room was made for a track that is not a Slicer");
    s8_note(h, 4, 0, 0, 5);
    for (int s = 0; s < 64; s++) s8_note(h, 4, D, s, 8);   /* more than any room made before */
    HX_ASSERT(inst->shu_cap[0] < 64, "setup: the copies' room is not made yet");
    hx_set_param(h, "t4_au_undo_slc", "");
    HX_ASSERT(!inst->undo_valid, "no room for the copies, yet the step was taken");
    split3(h);
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(AUS(4)->nslices == 17 && s8_has(inst, 4, D, 0, 9), "a step not taken still undid something");
    /* once the feeder has run, the next visit takes it */
    hx_render(h, 2);
    hx_set_param(h, "t4_au_undo_slc", "");
    HX_ASSERT(inst->undo_valid && inst->undo_slc_t == 4, "the feeder ran, yet the next visit took no step");
    /* the room has some to spare: a step added before the feeder runs again fits */
    s8_note(h, 4, D, 100, 2);
    hx_set_param(h, "t4_au_undo_slc", "");
    HX_ASSERT(inst->undo_valid && inst->undo_slc_t == 4, "a step added since the feeder ran left no room for the next visit");
    /* ...but not past it: copies grown beyond the room since refuse the step */
    own(h, 3);
    for (int r = 1; r <= 2; r++) {
        clip_t *g = &inst->tracks[4].clips[CLIP_HID0 + r];
        for (int i = 0; i < 300; i++) clip_insert_note(g, (uint32_t)(i % 16) * g->ticks_per_step, 12, (uint8_t)(i / 16), 100);
        clip_build_steps_from_notes(g);
    }
    HX_ASSERT(inst->tracks[4].clips[CLIP_HID0 + 1].note_count + inst->tracks[4].clips[CLIP_HID0 + 2].note_count
              + inst->tracks[4].clips[D].note_count > inst->shu_cap[0], "setup: the copies hold more than the room");
    hx_set_param(h, "t4_au_undo_slc", "");
    HX_ASSERT(!inst->undo_valid, "copies grown beyond the room: the step was taken");
    hx_destroy(h);

    printf("PASS: slicer undo regions (a chop-editor visit is one Undo step with region copies: the copies' notes "
           "come back, merged ones apart; Redo and Undo again; a released copy's step goes; a copy made since, a copy "
           "without room and a row no longer the song's refuse it; no room yet: no step; room only for Slicers, with some to spare)\n");
    return 0;
}
