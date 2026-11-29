/* tests/test_convert_grown.c — changing the type of a track whose clips are
 * longer than 16 bars (grown): its own Session clip of 32 bars, and copies of
 * 32 bars in a unique song region (one of that clip, one of a short clip
 * written out). Every conversion does across the whole length what it does
 * to a 16-bar clip — melodic -> drum (notes past bar 16 become lane hits past
 * bar 16), drum -> melodic, to and from Audio (emptied, the memory let go),
 * the pad_mode flips, the lane write that makes a drum track. The memory a
 * conversion needs is made by the feeder, never on the audio thread, and the
 * conversion waits for it (on its own, or asked ahead: tN_convert_prep /
 * tN_convert_ready); refused, nothing changes and tN_convert_ready says so.
 * Every committed byte stays bound to a clip, lane, lane of automation or
 * undo step (nothing leaked), no lane block is on the free stack twice, the
 * song plays every hit past bar 16, and it all saves and loads. */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static int sr_at(seq8_instance_t *I, uint32_t start) {
    for (int k = 0; k < I->song.sr_n; k++) if (I->song.sr[k].start == start) return k;
    return -1;
}
static const song_rg_t *ent(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++) if (I->song.rg[t][i].start == start) return &I->song.rg[t][i];
    return NULL;
}
static void wait_jobs(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    HX_ASSERT(!inst->song.ur.busy && inst->song.job_head == inst->song.job_tail, "the jobs never finished");
}
/* every conversion waiting runs (its memory made a block or two later) */
static void settle(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 400; k++) {
        int busy = 0;
        for (int t = 0; t < NUM_TRACKS; t++) busy |= I->cv[t].defer;
        hx_render(h, 1);
        if (!busy && k > CB_GRACE_PASSES + 4) break;
    }
}

static size_t blk(const void *b) { return b ? ((const cb_hdr_t *)b)->bytes : 0; }
/* every committed byte is bound to something: nothing leaked, nothing counted twice */
static void bytes_ok(seq8_instance_t *I, const char *what) {
    size_t n = 0;
    char m[200];
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int c = 0; c < CLIP_SLOTS; c++) {
            if (!clip_idx_ok(c) || !hid_row_inited(I, c)) continue;
            n += blk(I->tracks[t].clips[c].ext);
            const drum_clip_t *dc = I->tracks[t].drum_clips[c];
            if (dc) for (int l = 0; l < DRUM_LANES; l++) if (dl_owned(dc, l)) n += blk(dc->lane_p[l]->clip.ext);
        }
    for (int k = 0; k < PA_MAX_ENTRIES; k++) n += blk(I->pa_entries[k].pblk);
    for (int i = 0; i < 2; i++) { n += blk(I->ub_blk[i]); for (int l = 0; l < DRUM_LANES; l++) n += blk(I->dub_blk[i][l]); }
    snprintf(m, sizeof m, "%s: %zu bytes committed, %zu bound", what, g_cb_bytes, n);
    HX_ASSERT(g_cb_bytes == n, m);
}
static void free_stack_ok(seq8_instance_t *I, const char *what) {
    static const lane_blk_t *seen[4096];
    int n = 0;
    for (const lane_blk_t *b = I->lane_free; b; b = b->free_next) {
        for (int i = 0; i < n; i++) HX_ASSERT(seen[i] != b, what);
        HX_ASSERT(n < 4096, "free stack runs on");
        seen[n++] = b;
    }
}
static int notes_in(const clip_t *c, uint32_t from_tick) {
    int n = 0;
    for (int i = 0; i < c->note_count; i++) n += c->notes[i].active && c->notes[i].tick >= from_tick;
    return n;
}
static int hits(seq8_instance_t *I, int t, int c, uint32_t from_tick) {
    int n = 0;
    const drum_clip_t *dc = I->tracks[t].drum_clips[c];
    if (!dc) return 0;
    for (int l = 0; l < DRUM_LANES; l++) if (dl_owned(dc, l)) n += notes_in(&dl_r(dc, l)->clip, from_tick);
    return n;
}
#define PAST ST(256)      /* bar 17 on */

/* the song played start to end: note-ons per track */
static void play_counts(hx_t *h, int *per) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    memset(per, 0, sizeof(int) * NUM_TRACKS);
    song_cap_reset(h);
    song_play_from(h, 0);
    int seen = 0;
    while (I->playing && song_now(h) < ST(520)) {
        hx_render(h, 1);
        for (; seen < hx_stub_event_count(); seen++) {
            const hx_midi_event *e = hx_stub_event(seen);
            if (e->kind == HX_PARAM_SET) continue;
            if ((e->bytes[1] & 0xF0) == 0x90 && e->bytes[3] > 0) {
                const int n = e->bytes[2];
                if (n >= 60 && n <= 64) per[1]++;
                else if (n == 70 || n == 72) per[2]++;
            }
        }
    }
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung");
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_t *s = &I->song;
    HX_NO_LEAD(h);

    /* track 1: a 32-bar Session clip, notes in bar 1, 19 and 32 */
    HX_ASSERT(clip_grow_request(I, 1, 0, 512), "setup: grow");
    hx_render(h, 2);
    I->tracks[1].clips[0].length = 512;
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    hx_set_param(h, "t1_c0_step_300_toggle", "62 100");
    hx_set_param(h, "t1_c0_step_500_toggle", "64 100");
    HX_ASSERT(I->tracks[1].clips[0].ext && notes_in(&I->tracks[1].clips[0], 0) == 3, "setup: the long clip");
    /* track 2: a one-bar clip; track 7: the song's end */
    song_note(h, 2, 0, 0, 70);
    song_note(h, 2, 0, 8, 72);
    song_note(h, 7, 2, 0, 40);
    /* a unique region of 32 bars on tracks 1 and 2 */
    hx_set_param(h, "song_link", "0 1 0"); hx_set_param(h, "song_link", "0 2 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 512");
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    hx_set_param(h, "song_link", "512 7 2"); hx_set_param(h, "song_link_done", "");
    HX_ASSERT(s->job_err == SONG_JOB_OK && (s->sr[sr_at(I, 0)].flags & SONG_SR_UNIQUE), "setup: the unique region");
    const int r1 = CLIP_HID0 + ent(I, 1, 0)->row, r2 = CLIP_HID0 + ent(I, 2, 0)->row;
    HX_ASSERT(I->tracks[1].clips[r1].ext && notes_in(&I->tracks[1].clips[r1], PAST) == 2, "setup: track 1's long copy");
    HX_ASSERT(I->tracks[2].clips[r2].ext && notes_in(&I->tracks[2].clips[r2], 0) == 64 && notes_in(&I->tracks[2].clips[r2], PAST) == 32,
              "setup: track 2's copy written out");
    settle(h);
    bytes_ok(I, "setup");
    int per[NUM_TRACKS];
    play_counts(h, per);
    HX_ASSERT(per[1] == 3 && per[2] == 64, "setup: the song plays every note");

    /* ---- melodic -> drum: waits for its lanes, then every note a hit ---- */
    hx_set_param(h, "t1_convert_to_drum", "1");
    hx_set_param(h, "t2_convert_to_drum", "1");
    HX_ASSERT(I->tracks[1].pad_mode != PAD_MODE_DRUM && I->cv[1].defer && I->cv[1].state == 0,
              "the conversion did not wait for its lanes' memory");
    settle(h);
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM && I->tracks[2].pad_mode == PAD_MODE_DRUM && I->cv[1].state == 1,
              "melodic -> drum never ran");
    HX_ASSERT(hits(I, 1, 0, 0) == 3 && hits(I, 1, 0, PAST) == 2, "the long Session clip's hits past bar 16");
    HX_ASSERT(hits(I, 1, r1, PAST) == 2 && hits(I, 2, r2, 0) == 64 && hits(I, 2, r2, PAST) == 32, "the long copies' hits past bar 16");
    HX_ASSERT(!I->tracks[1].clips[0].ext && !I->tracks[1].clips[r1].ext, "the melodic clips kept their blocks");
    HX_ASSERT((s->sr[sr_at(I, 0)].flags & SONG_SR_UNIQUE) && ent(I, 1, 0) && CLIP_HID0 + ent(I, 1, 0)->row == r1, "the region changed");
    bytes_ok(I, "melodic -> drum");
    free_stack_ok(I, "melodic -> drum");
    play_counts(h, per);
    HX_ASSERT(per[1] == 3 && per[2] == 64, "the drum copies do not play every hit past bar 16");

    /* ---- save / load ---- */
    {
        static char blob[SONG_BLOB_MAX];
        song_save_blob(I, blob);
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        s = &I->song;
        HX_NO_LEAD(h);
        song_load_blob(I, blob);
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM && hits(I, 1, 0, PAST) == 2 && hits(I, 1, r1, PAST) == 2
                  && hits(I, 2, r2, PAST) == 32, "the long drum clips did not round-trip");
        play_counts(h, per);
        HX_ASSERT(per[1] == 3 && per[2] == 64, "loaded: not every hit plays");
        settle(h);
        bytes_ok(I, "loaded");
    }

    /* ---- drum -> melodic: back, every note ---- */
    hx_set_param(h, "t1_convert_to_melodic", "1");
    hx_set_param(h, "t2_convert_to_melodic", "1");
    settle(h);
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_MELODIC_SCALE && I->tracks[2].pad_mode == PAD_MODE_MELODIC_SCALE, "drum -> melodic never ran");
    HX_ASSERT(notes_in(&I->tracks[1].clips[0], PAST) == 2 && notes_in(&I->tracks[1].clips[r1], PAST) == 2
              && notes_in(&I->tracks[2].clips[r2], 0) == 64 && notes_in(&I->tracks[2].clips[r2], PAST) == 32,
              "drum -> melodic lost notes past bar 16");
    HX_ASSERT(hits(I, 1, 0, 0) == 0 && hits(I, 2, r2, 0) == 0, "the lanes kept their hits");
    bytes_ok(I, "drum -> melodic");
    free_stack_ok(I, "drum -> melodic");
    play_counts(h, per);
    HX_ASSERT(per[1] == 3 && per[2] == 64, "melodic again: not every note plays");

    /* ---- asked ahead (the UI's way): prep, wait, then at once ---- */
    hx_set_param(h, "t1_convert_prep", "drum");
    {
        char b[16];
        hx_get_param(h, "t1_convert_ready", b, sizeof b);
        HX_ASSERT(atoi(b) == 0, "prep: the lanes' memory was ready before it was made");
        settle(h);
        hx_get_param(h, "t1_convert_ready", b, sizeof b);
        HX_ASSERT(atoi(b) == 1, "prep: never ready");
        HX_ASSERT(I->tracks[1].pad_mode != PAD_MODE_DRUM, "prep converted");
    }
    hx_set_param(h, "t1_convert_to_drum", "1");
    conv_wait(h, 1);                                   /* (a grown clip: a slice a block) */
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM && hits(I, 1, 0, PAST) == 2 && !I->cv[1].defer,
              "after prep the conversion did not happen");
    hx_set_param(h, "t1_convert_to_melodic", "1");
    settle(h);

    /* ---- refused: the song's memory full — nothing changes, and it is said ---- */
    {
        const size_t keep = g_cb_budget;
        g_cb_budget = g_cb_bytes;
        hx_set_param(h, "t1_convert_to_drum", "1");
        settle(h);
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_MELODIC_SCALE && notes_in(&I->tracks[1].clips[0], PAST) == 2,
                  "a refused conversion changed the track");
        char b[16];
        hx_get_param(h, "t1_convert_ready", b, sizeof b);
        HX_ASSERT(atoi(b) == -1, "the refusal is not said");
        g_cb_budget = keep;
        bytes_ok(I, "refused");
        free_stack_ok(I, "refused");
        hx_set_param(h, "t1_convert_to_drum", "1");       /* asked again, with room: made */
        settle(h);
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM && hits(I, 1, 0, PAST) == 2, "asked again after a refusal: not made");
        hx_set_param(h, "t1_convert_to_melodic", "1");
        settle(h);
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_MELODIC_SCALE && notes_in(&I->tracks[1].clips[0], PAST) == 2, "and back");
    }

    /* ...and a long drum lane's merge refused the same way */
    {
        hx_set_param(h, "t5_l0_note_add", "0 100 6");
        drum_lane_t *dl = I->tracks[5].drum_clips[0]->lane_p[0];
        HX_ASSERT(lane_grow_request(I, 5, 0, 0, 512), "setup: grow track 5's lane");
        hx_render(h, 2);
        dl->clip.length = 512;
        clip_insert_note(&dl->clip, ST(400), 12, dl->midi_note, 100);
        clip_build_steps_from_notes(&dl->clip);
        const size_t keep = g_cb_budget;
        g_cb_budget = g_cb_bytes;
        hx_set_param(h, "t5_convert_to_melodic", "1");
        settle(h);
        char b[16];
        hx_get_param(h, "t5_convert_ready", b, sizeof b);
        HX_ASSERT(I->tracks[5].pad_mode == PAD_MODE_DRUM && hits(I, 5, 0, PAST) == 1 && atoi(b) == -1,
                  "a refused merge changed the track, or was not said");
        g_cb_budget = keep;
        hx_set_param(h, "t5_convert_to_melodic", "1");
        settle(h);
        HX_ASSERT(I->tracks[5].pad_mode == PAD_MODE_MELODIC_SCALE && notes_in(&I->tracks[5].clips[0], PAST) == 1,
                  "with room, the merge kept the note past bar 16");
        bytes_ok(I, "the merge");
    }

    /* ---- melodic -> Audio: emptied, the memory let go; and back ---- */
    hx_set_param(h, "t1_convert_to_audio", "1");
    settle(h);
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_AUDIO && !I->tracks[1].clips[0].ext && !I->tracks[1].clips[r1].ext
              && !notes_in(&I->tracks[1].clips[0], 0) && !notes_in(&I->tracks[1].clips[r1], 0), "melodic -> audio kept notes or memory");
    bytes_ok(I, "melodic -> audio");
    hx_set_param(h, "t1_convert_to_melodic", "1");
    settle(h);
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_MELODIC_SCALE, "audio -> melodic");
    bytes_ok(I, "audio -> melodic");

    /* ---- drum -> Audio: the long lanes let go, nothing merged first ---- */
    hx_set_param(h, "t2_convert_to_drum", "1");
    settle(h);
    HX_ASSERT(hits(I, 2, r2, PAST) == 32, "setup: track 2's long lanes");
    hx_set_param(h, "t2_convert_to_audio", "1");
    HX_ASSERT(I->tracks[2].pad_mode == PAD_MODE_AUDIO && !I->cv[2].defer, "drum -> audio waited for memory it does not need");
    settle(h);
    HX_ASSERT(!hits(I, 2, r2, 0) && !I->tracks[2].clips[r2].ext, "drum -> audio kept hits or memory");
    bytes_ok(I, "drum -> audio");
    free_stack_ok(I, "drum -> audio");
    hx_set_param(h, "t2_convert_to_melodic", "1");
    settle(h);

    /* ---- the pad_mode flips and the lane write, on a long clip ---- */
    hx_set_param(h, "t3_c0_step_0_toggle", "50 100");
    HX_ASSERT(clip_grow_request(I, 3, 0, 512), "setup: grow track 3's clip");
    hx_render(h, 2);
    I->tracks[3].clips[0].length = 512;
    hx_set_param(h, "t3_c0_step_400_toggle", "51 100");
    hx_set_param(h, "t3_pad_mode", "1");                /* melodic -> drum: the melodic notes stay as they are */
    HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_DRUM && notes_in(&I->tracks[3].clips[0], PAST) == 1, "the pad_mode flip");
    hx_set_param(h, "t3_l0_note_add", "6000 100 6");    /* a hit past bar 16 on a lane grown for it? (a lane edit's own business) */
    hx_set_param(h, "t3_pad_mode", "0");                /* drum -> melodic: the lanes go */
    settle(h);
    HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_MELODIC_SCALE && !hits(I, 3, 0, 0), "the flip back");
    hx_set_param(h, "t3_l1_note_add", "0 100 6");       /* the lane write that makes a drum track */
    HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_DRUM && notes_in(&I->tracks[3].clips[0], PAST) == 1, "the lane write");
    settle(h);
    bytes_ok(I, "the flips");
    free_stack_ok(I, "the flips");

    hx_destroy(h);
    printf("PASS: conversions of clips longer than 16 bars: drum, melodic, Audio, the flips; waited for, refused, saved\n");
    return 0;
}
