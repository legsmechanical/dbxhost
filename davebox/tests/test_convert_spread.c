/* tests/test_convert_spread.c — a track-type conversion's work and memory.
 *   - Melodic <-> drum on a track holding many notes runs a clip a block
 *     (tN_convert_ready 2 meanwhile): no block converts more than its share,
 *     the type flips only at the end, the track is silent until then, and no
 *     lane is allocated on the audio thread.
 *   - Memory asked for a conversion that does not happen goes back: refused,
 *     cancelled (tN_convert_cancel), asked again for another kind.
 *   - Never while the transport runs (tN_convert_ready -2): the convert keys,
 *     the pad_mode flip, a lane write that would flip, and a waiting
 *     conversion when Play is pressed meanwhile.
 *   - A melodic clip merged from grown lanes is sized by what they hold.
 *   - A stale lane write never makes the Conductor a drum track.
 *   - "u": the engine says whether it took the undo step (tN_convert_undo):
 *     not with a grown clip nor with unique song regions.
 *   - A project load forgets every conversion; Flatten's step going lets go
 *     of the drum lanes it kept. */
#include "song_test_util.h"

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
    for (int k = 0; k < 3000 && (r = ready(h, t)) == 0; k++) hx_render(h, 1);
    return r;
}
/* clip (t,c) `cap` steps long, two notes a step over `npitch` pitches */
static void fill(hx_t *h, int t, int c, uint32_t cap, int npitch) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    clip_t *cl = &I->tracks[t].clips[c];
    if (cap > 256) {
        HX_ASSERT(clip_grow_request(I, t, c, cap), "setup: grow");
        for (int k = 0; k < 50 && cl->cap < cap; k++) hx_render(h, 1);
        HX_ASSERT(cl->cap >= cap, "setup: grown");
    }
    cl->length = (uint16_t)cap;
    for (uint32_t s = 0; s < cap; s++)
        for (int q = 0; q < 2; q++)
            clip_insert_note(cl, ST(s), 6, (uint8_t)(36 + (int)((s * 2 + q) % (uint32_t)npitch)), 100);
    clip_build_steps_from_notes(cl);
}
static int notes(const clip_t *c) {
    int n = 0;
    for (int i = 0; i < c->note_count; i++) n += c->notes[i].active;
    return n;
}
static int hits(seq8_instance_t *I, int t, int c) {
    int n = 0;
    const drum_clip_t *dc = I->tracks[t].drum_clips[c];
    if (!dc) return 0;
    for (int l = 0; l < DRUM_LANES; l++) if (dl_owned(dc, l)) n += notes(&dl_r(dc, l)->clip);
    return n;
}
/* lanes owned in track t's drum clips, and how many of them are grown */
static int lanes_owned(seq8_instance_t *I, int t, int *grown) {
    int n = 0, g = 0, c;
    FOR_LIVE_CLIPS(I, c) {
        const drum_clip_t *dc = I->tracks[t].drum_clips[c];
        if (!dc) continue;
        for (int l = 0; l < DRUM_LANES; l++)
            if (dl_owned(dc, l)) { n++; g += dc->lane_p[l]->clip.ext != NULL; }
    }
    if (grown) *grown = g;
    return n;
}
static void settle(hx_t *h) { for (int k = 0; k < 40; k++) hx_render(h, 1); }   /* (a block let go is freed a few feeder passes on) */
static drum_clip_t *g_kept[DC_RING];
static int g_nk;
static void ring_drain(seq8_instance_t *I) {
    I->lane_pump_inline = 0;                          /* the feeder stopped */
    for (drum_clip_t *dc; (dc = dc_ring_take(I)); ) g_kept[g_nk++] = dc;
}
static void ring_back(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int i = 0; i < g_nk; i++) free(g_kept[i]);
    g_nk = 0;
    I->lane_pump_inline = 1;
    hx_render(h, 2);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    g_cb_budget = (size_t)1 << 31;
    hx_render(h, 2);

    /* ---- many notes: a clip a block, silent until done, the type at the end ---- */
    {
        const int NC = 16, PER = 1024, KEPT = PER;   /* 32 pitches, a lane each */
        for (int c = 0; c < NC; c++) fill(h, 1, c, 512, 32);
        hx_set_param(h, "t1_convert_prep", "drum");
        {   /* lanes taken from the pool: a block's worth at a time (a lane taken is work) */
            int prev = lanes_owned(I, 1, NULL), most = prev;
            for (int k = 0; k < 3000 && ready(h, 1) == 0; k++) {
                hx_render(h, 1);
                const int now = lanes_owned(I, 1, NULL);
                if (now - prev > most) most = now - prev;
                prev = now;
            }
            char m[96]; snprintf(m, sizeof m, "readiness took %d lanes in one go", most);
            HX_ASSERT(most <= CONV_ASK_WORK / CONV_SMALL_CLIP + 1, m);
        }
        HX_ASSERT(wait_ready(h, 1) == 1, "setup: ready");
        const uint32_t a0 = I->lane_rt_allocs;
        g_conv_block_work_max = 0;
        hx_set_param(h, "t1_convert_to_drum", "1");
        HX_ASSERT(ready(h, 1) == 2 && I->tracks[1].pad_mode != PAD_MODE_DRUM, "converted at once (one set_param did all of it)");
        HX_ASSERT(note_mute(I, 1), "heard while half converted");
        int blocks = 0;
        for (; blocks < 2000 && ready(h, 1) == 2; blocks++) {
            hx_render(h, 1);
            if (ready(h, 1) == 2) HX_ASSERT(I->tracks[1].pad_mode != PAD_MODE_DRUM, "the type flipped before the last clip");
        }
        { char m[128]; snprintf(m, sizeof m, "melodic -> drum: %d blocks, at most %u work a block", blocks, g_conv_block_work_max);
          HX_ASSERT(blocks >= NC && g_conv_block_work_max <= CONV_BLOCK_WORK + 2 * CONV_SMALL_CLIP, m); }
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM && ready(h, 1) == 1 && !note_mute(I, 1), "not done");
        for (int c = 0; c < NC; c++) { char m[96]; snprintf(m, sizeof m, "clip %d not converted whole: %d hits, %d notes left", c, hits(I, 1, c), notes(&I->tracks[1].clips[c])); HX_ASSERT(hits(I, 1, c) == KEPT && !notes(&I->tracks[1].clips[c]), m); }
        HX_ASSERT(I->lane_rt_allocs == a0, "melodic -> drum allocated a lane on the audio thread");

        /* and back: drum -> melodic, the lanes merged a few clips a block */
        hx_set_param(h, "t1_convert_prep", "melodic");
        HX_ASSERT(wait_ready(h, 1) == 1, "setup: ready (melodic)");
        g_conv_block_work_max = 0;
        hx_set_param(h, "t1_convert_to_melodic", "1");
        HX_ASSERT(ready(h, 1) == 2 && I->tracks[1].pad_mode == PAD_MODE_DRUM, "drum -> melodic at once");
        for (blocks = 0; blocks < 2000 && ready(h, 1) == 2; blocks++) hx_render(h, 1);
        { char m[128]; snprintf(m, sizeof m, "drum -> melodic: %d blocks, at most %u work a block", blocks, g_conv_block_work_max);
          HX_ASSERT(blocks >= NC / 2 && g_conv_block_work_max <= CONV_BLOCK_WORK + 2 * CONV_SMALL_CLIP, m); }
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_MELODIC_SCALE, "not melodic");
        for (int c = 0; c < NC; c++) HX_ASSERT(notes(&I->tracks[1].clips[c]) == KEPT, "a clip not merged whole");
        HX_ASSERT(I->lane_rt_allocs == a0, "drum -> melodic allocated a lane");

        /* while one runs, nothing else converts the track */
        hx_set_param(h, "t1_convert_prep", "drum");
        HX_ASSERT(wait_ready(h, 1) == 1, "setup: ready again");
        hx_set_param(h, "t1_convert_to_drum", "1");
        HX_ASSERT(ready(h, 1) == 2, "setup: running");
        hx_set_param(h, "t1_convert_to_audio", "1");
        hx_set_param(h, "t1_pad_mode", "0");
        hx_set_param(h, "t1_convert_cancel", "1");
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_MELODIC_SCALE && ready(h, 1) == 2, "another conversion cut into a running one");
        for (int k = 0; k < 2000 && ready(h, 1) == 2; k++) hx_render(h, 1);
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM && hits(I, 1, 0) == KEPT, "the running one did not finish");
        hx_set_param(h, "t1_convert_to_audio", "1");                 /* (clears it for what follows) */
        settle(h);
    }

    /* ---- memory for a conversion that does not happen goes back: all of it,
     * the Undo blocks too (they follow what is grown) ---- */
    {
        fill(h, 2, 0, 512, 20);                            /* a 32-bar clip, 20 pitches: 20 grown lanes */
        settle(h);
        const size_t base = g_cb_bytes;
        int grown;
        /* refused: the song's memory short */
        g_cb_budget = g_cb_bytes + 1;
        hx_set_param(h, "t2_convert_prep", "drum");
        HX_ASSERT(wait_ready(h, 2) == -1, "setup: refused");
        settle(h);
        HX_ASSERT(lanes_owned(I, 2, &grown) == 0 && g_cb_bytes == base, "a refused conversion kept its lanes or blocks");
        g_cb_budget = (size_t)1 << 31;
        /* cancelled: asked ahead, then given up */
        hx_set_param(h, "t2_convert_prep", "drum");
        HX_ASSERT(wait_ready(h, 2) == 1 && lanes_owned(I, 2, &grown) == 20 && grown == 20 && g_cb_bytes > base, "setup: asked ahead");
        hx_set_param(h, "t2_convert_cancel", "1");
        settle(h);
        { char m[128]; snprintf(m, sizeof m, "a cancelled conversion kept what it asked for: %d lanes, %zu bytes over, kind %d", lanes_owned(I, 2, &grown), g_cb_bytes - base, I->cv[2].kind);
          HX_ASSERT(lanes_owned(I, 2, &grown) == 0 && g_cb_bytes == base && !I->cv[2].kind, m); }
        HX_ASSERT(I->tracks[2].pad_mode != PAD_MODE_DRUM && notes(&I->tracks[2].clips[0]) == 1024, "a cancel changed the track");
        /* asked again for another kind */
        hx_set_param(h, "t2_convert_prep", "drum");
        HX_ASSERT(wait_ready(h, 2) == 1 && lanes_owned(I, 2, NULL) == 20, "setup: asked ahead again");
        hx_set_param(h, "t2_convert_prep", "conduct");
        settle(h);
        HX_ASSERT(lanes_owned(I, 2, NULL) == 0 && g_cb_bytes == base, "another kind asked: the first kept its memory");
        hx_set_param(h, "t2_convert_cancel", "1");
        /* a drum track's: the melodic clips grown for it go back */
        hx_set_param(h, "t2_convert_to_drum", "1");
        for (int k = 0; k < 200 && ready(h, 2) != 1; k++) hx_render(h, 1);
        HX_ASSERT(I->tracks[2].pad_mode == PAD_MODE_DRUM, "setup: drum");
        settle(h);
        const size_t dbase = g_cb_bytes;
        hx_set_param(h, "t2_convert_prep", "melodic");
        HX_ASSERT(wait_ready(h, 2) == 1 && I->tracks[2].clips[0].ext, "setup: the melodic clip grown ahead");
        hx_set_param(h, "t2_convert_cancel", "1");
        settle(h);
        HX_ASSERT(!I->tracks[2].clips[0].ext && g_cb_bytes == dbase, "a cancelled drum -> melodic kept the clip's block");
        hx_set_param(h, "t2_convert_to_audio", "1");
        settle(h);
    }

    /* ---- the Undo blocks follow the grown set down, but never from under a
     * step that holds one ---- */
    {
        fill(h, 6, 2, 512, 4);
        fill(h, 6, 3, 1024, 4);
        settle(h);
        HX_ASSERT(I->ub_blk[0] && I->ub_cap[0] >= 1024, "setup: the Undo block as long as the longest clip");
        undo_begin_single(I, 6, 2);                         /* a step holding the 512-step clip */
        HX_ASSERT(I->undo_valid && I->undo_clips[0].ext, "setup: the step holds the block");
        void *held = I->undo_clips[0].ext;
        clip_release_request(I, 6, 3);                     /* the longest goes: the set shrinks */
        settle(h);
        HX_ASSERT(I->undo_valid && I->undo_clips[0].ext == held && I->ub_blk[0] == held,
                  "the Undo blocks dropped from under a step that holds one");
        undo_begin_single(I, 4, 0);                         /* the step goes (a plain clip's) */
        clip_release_request(I, 6, 2);
        settle(h);
        HX_ASSERT(!I->ub_blk[0] && !I->ub_blk[1], "nothing grown, no step: the Undo blocks stayed");
    }

    /* ---- never while the transport runs ---- */
    {
        song_note(h, 3, 0, 0, 60);
        hx_set_param(h, "transport", "play");
        hx_render(h, 4);
        hx_set_param(h, "t3_convert_to_drum", "1");
        HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_MELODIC_SCALE && ready(h, 3) == -2, "converted while playing");
        hx_set_param(h, "t3_convert_to_conduct", "1");
        HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_MELODIC_SCALE && I->conductor_track != 3, "made the Conductor while playing");
        hx_set_param(h, "t3_pad_mode", "1");
        HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_MELODIC_SCALE, "the pad_mode flip while playing");
        hx_set_param(h, "t3_l0_note_add", "0 100 6");
        HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_MELODIC_SCALE, "a lane write flipped it while playing");
        hx_set_param(h, "transport", "stop");
        for (int k = 0; k < 64; k++) hx_render(h, 1);
        /* waiting for its drum clips when Play is pressed: refused, not run playing */
        ring_drain(I);
        hx_set_param(h, "t3_convert_to_drum", "1");
        HX_ASSERT(ready(h, 3) == 0 && I->cv[3].defer, "setup: waiting");
        hx_set_param(h, "transport", "play");
        hx_render(h, 2);
        ring_back(h);
        for (int k = 0; k < 20; k++) hx_render(h, 1);
        HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_MELODIC_SCALE && ready(h, 3) == -2 && !I->cv[3].defer,
                  "a waiting conversion ran once playing");
        hx_set_param(h, "transport", "stop");
        for (int k = 0; k < 64; k++) hx_render(h, 1);
        hx_set_param(h, "t3_convert_to_drum", "1");                  /* control: stopped, it converts */
        settle(h);
        HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_DRUM && ready(h, 3) == 1, "control: stopped");
    }

    /* ---- a melodic clip merged from grown lanes: as long as what they hold ---- */
    {
        HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_DRUM, "setup: track 3 drum");
        drum_clip_t *dc = I->tracks[3].drum_clips[2];
        HX_ASSERT(dc && dl_w(I, dc, 4), "setup: a lane");
        HX_ASSERT(lane_grow_request(I, 3, 2, 4, 1024), "setup: grow the lane");
        for (int k = 0; k < 50 && !dc->lane_p[4]->clip.ext; k++) hx_render(h, 1);
        HX_ASSERT(dc->lane_p[4]->clip.cap >= 1024, "setup: grown");
        dc->lane_p[4]->clip.length = 16;
        clip_insert_note(&dc->lane_p[4]->clip, ST(3), 6, 50, 100);
        clip_build_steps_from_notes(&dc->lane_p[4]->clip);
        hx_set_param(h, "t3_convert_to_melodic", "1");
        settle(h);
        HX_ASSERT(I->tracks[3].pad_mode == PAD_MODE_MELODIC_SCALE && notes(&I->tracks[3].clips[2]) == 1, "setup: merged");
        HX_ASSERT(!I->tracks[3].clips[2].ext && I->tracks[3].clips[2].cap == SEQ_STEPS,
                  "a one-bar clip grown to the lane's capacity, not to what it holds");
    }

    /* ---- the Conductor: a stale lane write does not make it a drum track ---- */
    {
        song_note(h, 5, 0, 0, 60);
        hx_set_param(h, "t5_convert_to_conduct", "1");
        HX_ASSERT(I->tracks[5].pad_mode == PAD_MODE_CONDUCT && I->conductor_track == 5, "setup: the Conductor");
        hx_set_param(h, "t5_l0_note_add", "0 100 6");
        HX_ASSERT(I->tracks[5].pad_mode == PAD_MODE_CONDUCT && I->conductor_track == 5, "a lane write made the Conductor a drum track");
        hx_set_param(h, "t5_convert_to_melodic", "1");
        HX_ASSERT(I->conductor_track == -1, "setup: the role given up");
    }

    /* ---- "u": the engine says whether it took the step ---- */
    {
        fill(h, 6, 0, 512, 4);                             /* a grown clip */
        hx_set_param(h, "t6_convert_to_audio", "u");
        settle(h);
        HX_ASSERT(I->tracks[6].pad_mode == PAD_MODE_AUDIO, "setup: Audio");
        HX_ASSERT(undo_said(h, 6) == 0 && !I->undo_valid && I->flat_state == 0, "a grown clip's conversion said it took a step");
        song_note(h, 7, 0, 0, 60);                          /* control: 16 bars */
        hx_set_param(h, "t7_convert_to_audio", "u");
        HX_ASSERT(undo_said(h, 7) == 1 && I->undo_valid && I->flat_state == 1, "control: undoable");
        /* a drum track with a grown lane */
        hx_set_param(h, "t0_pad_mode", "1");
        hx_set_param(h, "t0_l0_note_add", "0 100 6");
        HX_ASSERT(lane_grow_request(I, 0, 0, 0, 512), "setup: grow");
        for (int k = 0; k < 50 && !dl_r(I->tracks[0].drum_clips[0], 0)->clip.ext; k++) hx_render(h, 1);
        hx_set_param(h, "t0_convert_to_audio", "u");
        HX_ASSERT(undo_said(h, 0) == 0 && !I->undo_valid && I->flat_state == 0, "a grown lane's conversion said it took a step");
        /* leaving Audio with a grown clip */
        HX_ASSERT(clip_grow_request(I, 7, 0, 512), "setup: grow an Audio clip");
        for (int k = 0; k < 50 && !I->tracks[7].clips[0].ext; k++) hx_render(h, 1);
        hx_set_param(h, "t7_convert_to_melodic", "u");
        HX_ASSERT(undo_said(h, 7) == 0 && !I->undo_valid && I->flat_state == 0, "leaving Audio with a grown clip said it took a step");
    }

    /* ---- Flatten's step going lets go of the drum lanes it kept ---- */
    {
        hx_set_param(h, "t4_pad_mode", "1");
        hx_set_param(h, "t4_l0_note_add", "0 100 6");
        hx_set_param(h, "t4_l3_note_add", "4 100 6");
        hx_set_param(h, "t4_convert_to_audio", "u");
        HX_ASSERT(undo_said(h, 4) == 1 && I->flat_has_drum && I->flat_drum[0] && I->flat_drum[0]->real_mask, "setup: kept");
        undo_begin_single(I, 2, 0);                         /* a new step: Flatten's goes */
        HX_ASSERT(I->flat_state == 0, "setup: Flatten's step gone");
        int owned = 0;
        for (int c = 0; c < NUM_CLIPS; c++) if (I->flat_drum[c]) owned += __builtin_popcount(I->flat_drum[c]->real_mask);
        HX_ASSERT(owned == 0, "Flatten's step gone, its drum lanes still held");
    }

    /* ---- a project load forgets every conversion ---- */
    {
        song_note(h, 5, 1, 0, 60);
        ring_drain(I);
        hx_set_param(h, "t5_convert_to_drum", "1");
        HX_ASSERT(I->cv[5].defer && ready(h, 5) == 0, "setup: waiting");
        hx_set_param(h, "state_load", "0c0c0c0c-0000-4000-8000-00000000c0de");
        HX_ASSERT(!I->cv[5].kind && !I->cv[5].defer && !I->cv[5].run, "a load kept a waiting conversion");
        ring_back(h);
        for (int k = 0; k < 20; k++) hx_render(h, 1);
        HX_ASSERT(I->tracks[5].pad_mode != PAD_MODE_DRUM, "the old project's conversion ran in the new one");
    }

    hx_destroy(h);

    /* ---- a unique edit asked while a track converts: it waits for the
     * conversion, then copies the converted clips (never a half-converted
     * clip, never an old-type row) ---- */
    {
        hx_t *k = hx_create(NULL);
        seq8_instance_t *J = (seq8_instance_t *)k->inst;
        HX_NO_LEAD(k);
        hx_render(k, 2);
        for (int c = 0; c < 8; c++) fill(k, 2, c, 256, 8);          /* 8 clips, 512 notes each */
        hx_set_param(k, "song_link", "0 2 0"); hx_set_param(k, "song_link_done", "");
        hx_set_param(k, "song_len", "0 64");
        hx_set_param(k, "t2_convert_prep", "drum");
        HX_ASSERT(wait_ready(k, 2) == 1, "setup: ready");
        hx_set_param(k, "t2_convert_to_drum", "1");
        HX_ASSERT(J->cv[2].run, "setup: running");
        const uint32_t seq = J->song.job_seq;
        hx_set_param(k, "song_unique", "0");                        /* mid-run */
        int during = 0;
        while (J->cv[2].run) {
            hx_render(k, 1);
            if (J->cv[2].run) during++;
            HX_ASSERT(!J->cv[2].run || (song_track_rows(&J->song, 2) == 0 && J->song.job_seq == seq), "the edit went on while the track converted");
        }
        HX_ASSERT(during > 0 && J->tracks[2].pad_mode == PAD_MODE_DRUM, "setup: the run spanned blocks");
        for (int b = 0; b < 4000 && (J->song.ur.busy || J->song.job_head != J->song.job_tail); b++) hx_render(k, 1);
        const uint64_t rows = song_track_rows(&J->song, 2);
        HX_ASSERT(J->song.job_seq == seq + 1 && J->song.job_err == SONG_JOB_OK && rows, "the edit never ran after the conversion");
        for (int r = 0; r < 64; r++) {
            if (!((rows >> r) & 1u)) continue;
            char m[128]; snprintf(m, sizeof m, "the copy is not the converted clip: %d hits, %d notes (want 128 hits: 64 steps)", hits(J, 2, CLIP_HID0 + r), notes(&J->tracks[2].clips[CLIP_HID0 + r]));
            HX_ASSERT(hits(J, 2, CLIP_HID0 + r) == 128 && !notes(&J->tracks[2].clips[CLIP_HID0 + r]), m);
        }
        hx_destroy(k);
    }

    /* ---- a row released while its track converts: a copy out of it waits
     * for the conversion (never made of a half-converted clip) ---- */
    {
        hx_t *k = hx_create(NULL);
        seq8_instance_t *J = (seq8_instance_t *)k->inst;
        HX_NO_LEAD(k);
        hx_render(k, 2);
        for (int c = 0; c < 8; c++) fill(k, 2, c, 256, 8);
        hx_set_param(k, "song_link", "0 2 0"); hx_set_param(k, "song_link_done", "");
        hx_set_param(k, "song_len", "0 64");
        hx_set_param(k, "song_link", "64 2 1"); hx_set_param(k, "song_link_done", "");
        hx_set_param(k, "song_len", "64 64");
        hx_set_param(k, "song_unique", "0");
        for (int b = 0; b < 4000 && (J->song.ur.busy || J->song.job_head != J->song.job_tail); b++) hx_render(k, 1);
        hx_set_param(k, "song_unique", "64");
        for (int b = 0; b < 4000 && (J->song.ur.busy || J->song.job_head != J->song.job_tail); b++) hx_render(k, 1);
        const uint64_t rows = song_track_rows(&J->song, 2);
        HX_ASSERT(__builtin_popcountll(rows) == 2, "setup: two unique rows");
        const int r1 = __builtin_ctzll(rows);
        hx_set_param(k, "t2_convert_prep", "drum");
        HX_ASSERT(wait_ready(k, 2) == 1, "setup: ready");
        hx_set_param(k, "t2_convert_to_drum", "1");
        for (int b = 0; b < 4000 && J->cv[2].run && J->cv[2].below <= CLIP_HID0 + r1; b++) hx_render(k, 1);
        HX_ASSERT(J->cv[2].run && J->cv[2].below > CLIP_HID0 + r1, "setup: the first row converted, the run not done");
        const int h2 = song_free_row(J, 2, 0);
        HX_ASSERT(h2 >= 0, "setup: a free row");
        hid_row_ensure(J, h2);
        HX_ASSERT(song_fill_push(J, 2, CLIP_HID0 + r1, h2), "setup: a copy out of the row, queued");
        song_row_release(J, 2, r1);                         /* the row goes while the track converts */
        conv_wait(k, 2);
        for (int b = 0; b < 4000 && (J->song.ur.busy || J->song.job_head != J->song.job_tail); b++) hx_render(k, 1);
        { char m[96]; snprintf(m, sizeof m, "the copy out of the released row: %d hits, %d notes", hits(J, 2, CLIP_HID0 + h2), notes(&J->tracks[2].clips[CLIP_HID0 + h2]));
          HX_ASSERT(hits(J, 2, CLIP_HID0 + h2) == 128 && !notes(&J->tracks[2].clips[CLIP_HID0 + h2]), m); }
        hx_destroy(k);
    }

    /* ---- one clip at full capacity: sliced, no block past its work ---- */
    {
        hx_t *k = hx_create(NULL);
        seq8_instance_t *J = (seq8_instance_t *)k->inst;
        HX_NO_LEAD(k);
        hx_render(k, 2);
        const uint32_t cap = CLIP_CAP_MAX;
        fill(k, 3, 0, cap, 2);                                     /* 2 pitches: 2 lanes as long */
        const int N = notes(&J->tracks[3].clips[0]);
        HX_ASSERT(N == (int)CLIP_NOTE_CAP(cap), "setup: the clip full");
        for (int to = 0; to < 2; to++) {
            hx_set_param(k, "t3_convert_prep", to ? "melodic" : "drum");
            HX_ASSERT(wait_ready(k, 3) == 1, "setup: ready (full clip)");
            g_conv_block_work_max = 0;
            hx_set_param(k, to ? "t3_convert_to_melodic" : "t3_convert_to_drum", "1");
            int blocks = 0, moved = 0;
            int prev = to ? notes(&J->tracks[3].clips[0]) : hits(J, 3, 0);
            for (; blocks < 100000 && ready(k, 3) == 2; blocks++) {
                HX_ASSERT(note_mute(J, 3), "heard while half converted (full clip)");
                hx_render(k, 1);
                /* notes routed / merged in a block: never more than its work */
                const int now = ready(k, 3) == 2 ? (to ? notes(&J->tracks[3].clips[0]) : hits(J, 3, 0)) : prev;
                if (now - prev > moved) moved = now - prev;
                prev = now;
            }
            { char m[96]; snprintf(m, sizeof m, "full clip: %d notes moved in one block", moved);
              HX_ASSERT(moved > 0 && moved <= CONV_BLOCK_WORK, m); }
            { char m[128]; snprintf(m, sizeof m, "full clip %s: %d blocks, at most %u work a block", to ? "drum -> melodic" : "melodic -> drum", blocks, g_conv_block_work_max);
              HX_ASSERT(blocks > 2 * N / CONV_BLOCK_WORK && g_conv_block_work_max <= CONV_BLOCK_WORK + 2 * CONV_SMALL_CLIP, m); }
            HX_ASSERT(to ? J->tracks[3].pad_mode == PAD_MODE_MELODIC_SCALE && notes(&J->tracks[3].clips[0]) == N
                         : J->tracks[3].pad_mode == PAD_MODE_DRUM && hits(J, 3, 0) == N, "the full clip not converted whole");
        }
        hx_destroy(k);
    }

    printf("PASS: conversions spread a clip a block, give back memory, never while playing, say their undo\n");
    return 0;
}
