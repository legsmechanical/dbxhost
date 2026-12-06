/* tests/test_song_sq.c — recording Session into the song (the recorder, and
 * the edit that writes it in). Every track is written with what it plays:
 * a Session clip a link from the same point, a song link that link, a song
 * copy that copy, a stopped track silence. Each launch starts a region where
 * it lands. One undo step takes the whole recording back.
 *
 *   A. the clips playing, the song off, Overwrite: it starts at the next bar
 *      from the song's start; a launch mid-way starts a second region; while
 *      it runs a song edit answers BUSY; Stop writes it in; Undo, Redo.
 *   B. the song running, Layer: armed at its next step; a track Session puts
 *      a clip on is recorded with it, the rest keep the song's part; the
 *      region it records into is re-expressed whole (the parts before and
 *      after stay as they were, offsets carried on).
 *   C. the transport stopped, Overwrite, a song loop on: a bar's count-in,
 *      the song starts at the loop start with the transport, and one pass
 *      ends it at the loop's end, the transport stopped.
 *   D. a song copy under Layer: the recorded region holds a copy, so it is
 *      unique — the Session clip in it is copied in too (ruling 7).
 *   E. called off before it starts (WAIT): nothing written, the song off.
 *   F. Overwrite over a song: every track taken off it plays on what it
 *      played (a link's clip, where it was), and is recorded so; the region
 *      it records over keeps its parts outside the recording.
 *   G. Layer, a track whose clip stops goes back to the song's part, and is
 *      written with it from there.
 *   H. a Record count-in started over its count-in takes it over: the
 *      recording is called off, the track arms, the song stays off.
 *   I. Layer with every track on the song: the song runs on past its end
 *      while recording; with no clip played nothing is written (EMPTY).
 *   J. Layer, a stopped clip beside another track's clip: the stopped track
 *      is the song's from that step (no step of silence written).
 *   K. while its copies build it is still on (a song edit answers BUSY), and
 *      the song changing under it meanwhile (a Session cut moving a link)
 *      refuses it: MOVED, nothing written.
 *   L. an Audio one-shot clip launched while recording (quantized, and at
 *      Now) is written from its top where it landed; a looping clip launched with it, from where the
 *      song position puts it.
 *   M. Overwrite across a song of 100 regions, a launch every 8 steps: the
 *      regions it empties go before the new ones are put (no table overflow;
 *      the shipped build corrupted the loop fields or crashed).
 *   N. refused for room while an Undo step keeps a row: the step goes and the
 *      recording is written in on the retry (not refused, the step lost too).
 *   O. a song reset (Clear Song, a project load) keeps the outcome counter
 *      running; one with a recording on says MOVED.
 *   P. a recorded link's offset past bar 999 (a transport running over half
 *      an hour) is saved and loads back as it was, not as 0.
 *   Q. Layer over part of an empty region (one made with New): its parts the
 *      recording leaves stay, empty, as any region's do (they were dropped). */
#include "song_test_util.h"

typedef struct { int st, mode, err; unsigned a, seq; } sq_rb_t;
static sq_rb_t sq_rb(hx_t *h) {
    char b[96];
    sq_rb_t r;
    memset(&r, 0, sizeof r);
    b[0] = 0;
    hx_get_param(h, "song_sq", b, sizeof b);
    HX_ASSERT(sscanf(b, "%d %d %u %u %d", &r.st, &r.mode, &r.a, &r.seq, &r.err) == 5, "song_sq did not parse");
    return r;
}
static void launch(hx_t *h, int t, int c) {
    char k[32], v[8];
    snprintf(k, sizeof k, "t%d_launch_clip", t);
    snprintf(v, sizeof v, "%d", c);
    hx_set_param(h, k, v);
}
/* render until the master clock reaches step g (its first tick) */
static void to_step(hx_t *h, uint32_t g) {
    seq8_instance_t *I = h->inst;
    int guard = 0;
    while (!(I->global_tick == g && I->master_tick_in_step == 0) && guard++ < 200000) hx_render(h, 1);
    HX_ASSERT(I->global_tick == g, "the clock never reached the step");
}
static void stop_and_write(hx_t *h, unsigned seq0) {
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 20000 && sq_rb(h).seq == seq0; i++) hx_render(h, 1);
    song_jobs_wait(h);
    HX_ASSERT(sq_rb(h).seq != seq0, "the recording never answered");
}
/* a fresh instance: t1..t3 clips 0..2 with a note on step 0, t2 c0 8 steps */
static hx_t *rig(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    HX_NO_LEAD(h);
    for (int t = 1; t <= 3; t++)
        for (int c = 0; c < 3; c++) song_note(h, t, c, 0, 60 + t * 4 + c);
    hx_set_param(h, "t2_c0_loop_set", "8");
    return h;
}
static void fresh(hx_t **h, seq8_instance_t **I) {
    if (*h) hx_destroy(*h);
    *h = rig();
    *I = (*h)->inst;
}

int main(void) {
    hx_t *h = NULL;
    seq8_instance_t *I = NULL;
    song_rb_region_t rg[SONG_RB_MAX];
    song_rb_entry_t e;
    fresh(&h, &I);

    /* ---- A. clips playing, song off, Overwrite -------------------------- */
    hx_set_param(h, "launch_quant", "5");                /* 1 bar */
    launch(h, 1, 0);
    hx_set_param(h, "transport", "play");
    to_step(h, 5);
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "1");
        HX_ASSERT(sq_rb(h).st == SONG_SQ_WAIT, "A: with the clips playing it should wait for the bar");
        to_step(h, 15);
        HX_ASSERT(!song_running(I), "A: the song started before the bar");
        to_step(h, 17);
        HX_ASSERT(song_running(I) && sq_rb(h).st == SONG_SQ_REC && sq_rb(h).a == 0, "A: not recording from the song's start at the bar");
        HX_ASSERT(song_rb_pos(h).pos == 1, "A: the song is not one step in");
        HX_ASSERT(sv_split(h, 4) == SONG_JOB_BUSY, "A: a song edit while recording did not answer BUSY");
        to_step(h, 20);
        launch(h, 2, 0);                                 /* lands at step 32 = song step 16 */
        to_step(h, 40);                                  /* song step 24 */
        HX_ASSERT(I->tracks[2].clip_playing && I->tracks[2].active_clip == 0, "A: t2's launch did not land");
        hx_set_param(h, "song_sq_end", "");
        HX_ASSERT(sq_rb(h).st == SONG_SQ_DUE, "A: ended, the log is not waiting to be written in");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "A: the recording was refused");
    }
    {
        const int n = song_regions(h, rg);
        HX_ASSERT(n == 2, "A: two regions expected");
        HX_ASSERT(rg[0].start == 0 && rg[0].len == 16 && rg[0].slot[1] == 0 && rg[0].slot[2] == -1 && !(rg[0].flags & SONG_SR_UNIQUE),
                  "A: region 1 is not t1's clip alone, linked, from 0 to 16");
        HX_ASSERT(rg[1].start == 16 && rg[1].len == 8 && rg[1].slot[1] == 0 && rg[1].slot[2] == 0,
                  "A: region 2 is not t1 and t2 linked from 16 to the end (step 24)");
        HX_ASSERT(song_entry_at(h, 1, 0, &e) >= 0 && e.off % 16 == 0, "A: t1 is not placed where it played (its top at the bar)");
        HX_ASSERT(song_entry_at(h, 1, 16, &e) >= 0 && e.off % 16 == 0, "A: t1 does not carry on into region 2");
        HX_ASSERT(song_entry_at(h, 2, 16, &e) >= 0 && e.off % 8 == 0, "A: t2 is not from its top where it landed");
        HX_ASSERT(song_entry_at(h, 3, 0, NULL) < 0, "A: a stopped track was written");
    }
    HX_ASSERT(sv_undo(h) == 0 && song_regions(h, rg) == 0, "A: one Undo did not take the whole recording back");
    HX_ASSERT(sv_redo(h) == 0 && song_regions(h, rg) == 2, "A: Redo did not bring it back");
    fresh(&h, &I);

    /* ---- B. song running, Layer ---------------------------------------- */
    HX_ASSERT(sv_link_len(h, 0, 1, 1, 32) == 0 && sv_link(h, 0, 3, 1) == 0, "B: rig");
    HX_ASSERT(song_regions(h, rg) == 1 && rg[0].slot[1] == 1 && rg[0].slot[3] == 1 && rg[0].len == 32, "B: rig region");
    hx_set_param(h, "launch_quant", "3");                /* 1/4 */
    song_play_from(h, 0);
    to_step(h, 4);
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "0");
        HX_ASSERT(sq_rb(h).st == SONG_SQ_ARM, "B: with the song running it should arm for its next step");
        to_step(h, 6);
        /* (to_step(g) stops before step g plays: armed there, it records from g) */
        HX_ASSERT(sq_rb(h).st == SONG_SQ_REC && sq_rb(h).a == 4, "B: not recording from the next step");
        to_step(h, 9);
        launch(h, 2, 0);                                 /* lands at 12 */
        to_step(h, 13);
        HX_ASSERT(I->tracks[2].clip_playing && I->tracks[1].clip_playing && I->tracks[3].clip_playing, "B: Layer: every track plays");
        to_step(h, 24);
        hx_set_param(h, "song_sq_end", "");              /* last sampled step 23: it ends at 24 */
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "B: the recording was refused");
    }
    {
        const int n = song_regions(h, rg);
        HX_ASSERT(n == 3, "B: the region recorded into should be in three");
        HX_ASSERT(rg[0].start == 0 && rg[0].len == 12 && rg[0].slot[1] == 1 && rg[0].slot[3] == 1 && rg[0].slot[2] == -1,
                  "B: before the launch: the song's part as it was");
        HX_ASSERT(rg[1].start == 12 && rg[1].len == 12 && rg[1].slot[1] == 1 && rg[1].slot[3] == 1 && rg[1].slot[2] == 0,
                  "B: the launch: t2's clip beside the song's part");
        HX_ASSERT(rg[2].start == 24 && rg[2].len == 8 && rg[2].slot[1] == 1 && rg[2].slot[3] == 1 && rg[2].slot[2] == -1,
                  "B: after the end: the song's part as it was");
        HX_ASSERT(song_entry_at(h, 1, 12, &e) >= 0 && e.off == 12, "B: t1 does not carry on into the recorded region");
        HX_ASSERT(song_entry_at(h, 1, 24, &e) >= 0 && e.off == 24, "B: t1 does not carry on after it");
        HX_ASSERT(song_entry_at(h, 2, 12, &e) >= 0 && e.off == 12, "B: t2 (at the song position, 1/4) is not where it played");
    }
    fresh(&h, &I);

    /* ---- C. stopped, Overwrite, a loop: count-in, one pass ------------- */
    hx_set_param(h, "song_loop", "16 48");
    hx_set_param(h, "song_loop_on", "1");
    hx_set_param(h, "launch_quant", "3");                /* 1/4 */
    launch(h, 1, 1);                                     /* (stopped: plays at the start) */
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "1");
        HX_ASSERT(sq_rb(h).st == SONG_SQ_COUNT && I->count_in_ticks > 0, "C: stopped: a count-in");
        int g = 0;
        while (I->count_in_ticks && g++ < 100000) hx_render(h, 1);
        HX_ASSERT(I->playing && song_running(I) && sq_rb(h).st == SONG_SQ_REC && sq_rb(h).a == 16, "C: not recording from the loop start with the transport");
        HX_ASSERT(!I->tracks[1].recording, "C: a track armed after the count-in");
        to_step(h, 21);
        launch(h, 2, 0);                                 /* 1/4: lands at 24, song 40 */
        g = 0;
        while (I->playing && g++ < 200000) hx_render(h, 1);
        HX_ASSERT(!I->playing, "C: the loop's end did not stop the transport");
        for (int i = 0; i < 20000 && sq_rb(h).seq == seq0; i++) hx_render(h, 1);
        song_jobs_wait(h);
        HX_ASSERT(sq_rb(h).seq != seq0 && sq_rb(h).err == SONG_JOB_OK, "C: the recording did not land");
    }
    {
        const int n = song_regions(h, rg);
        HX_ASSERT(n == 2, "C: two regions expected");
        HX_ASSERT(rg[0].start == 16 && rg[0].len == 24 && rg[0].slot[1] == 1 && rg[0].slot[2] == -1, "C: region 1");
        HX_ASSERT(rg[1].start == 40 && rg[1].len == 8 && rg[1].slot[1] == 1 && rg[1].slot[2] == 0, "C: region 2 ends at the loop end");
    }
    fresh(&h, &I);

    /* ---- D. a song copy under Layer: the region is unique -------------- */
    HX_ASSERT(sv_link_len(h, 0, 1, 1, 16) == 0 && sv_unique(h, 0) == 0, "D: rig");
    HX_ASSERT(song_regions(h, rg) == 1 && (rg[0].flags & SONG_SR_UNIQUE), "D: rig unique");
    hx_set_param(h, "launch_quant", "3");                /* 1/4 */
    song_play_from(h, 0);
    to_step(h, 2);
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "0");
        to_step(h, 3);
        launch(h, 2, 1);                                 /* 1/4: lands at 4 */
        to_step(h, 12);
        hx_set_param(h, "song_sq_end", "");
        HX_ASSERT(sq_rb(h).st == SONG_SQ_DUE, "D: not due");
        hx_render(h, 50);
        HX_ASSERT(sq_rb(h).st == SONG_SQ_DUE && sq_rb(h).seq == seq0, "D: copies built while the transport runs");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "D: refused");
    }
    {
        const int n = song_regions(h, rg);
        HX_ASSERT(n == 3, "D: three regions expected");
        HX_ASSERT(rg[1].start == 4 && rg[1].len == 8 && (rg[1].flags & SONG_SR_UNIQUE) && rg[1].slot[2] == -1,
                  "D: the recorded region is unique, t2 a copy");
        HX_ASSERT(song_entry_at(h, 2, 4, &e) >= 0 && e.row >= 0 && e.slot == -1, "D: t2 has no copy");
        HX_ASSERT(I->tracks[2].clips[CLIP_HID0 + e.row].length == I->tracks[2].clips[1].length
                  || I->tracks[2].clips[CLIP_HID0 + e.row].length == 8, "D: t2's copy is not its clip");
        HX_ASSERT((rg[0].flags & SONG_SR_UNIQUE) && (rg[2].flags & SONG_SR_UNIQUE), "D: the copy's pieces stay unique");
    }
    HX_ASSERT(sv_undo(h) == 0 && song_regions(h, rg) == 1 && rg[0].start == 0 && rg[0].len == 16 && (rg[0].flags & SONG_SR_UNIQUE),
              "D: Undo did not bring the one unique region back");
    HX_ASSERT(sv_redo(h) == 0 && song_regions(h, rg) == 3, "D: Redo did not bring the recording back");
    fresh(&h, &I);

    /* ---- E. called off while it waits --------------------------------- */
    launch(h, 1, 0);
    hx_set_param(h, "launch_quant", "5");
    hx_set_param(h, "transport", "play");
    to_step(h, 3);
    hx_set_param(h, "song_sq", "0");
    to_step(h, 6);
    hx_set_param(h, "song_sq_end", "");
    HX_ASSERT(sq_rb(h).st == SONG_SQ_IDLE, "E: not called off");
    to_step(h, 20);
    HX_ASSERT(!song_running(I) && song_regions(h, rg) == 0, "E: the song started anyway");

    fresh(&h, &I);

    /* ---- F. Overwrite over a song --------------------------------------- */
    HX_ASSERT(sv_link_len(h, 0, 1, 1, 32) == 0 && sv_link(h, 0, 3, 1) == 0, "F: rig");
    hx_set_param(h, "launch_quant", "3");
    song_play_from(h, 0);
    to_step(h, 8);
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "1");
        to_step(h, 9);
        HX_ASSERT(sq_rb(h).st == SONG_SQ_REC && sq_rb(h).a == 8 && song_rb_pos(h).off == 0xFF, "F: Overwrite did not take every track off");
        HX_ASSERT(I->tracks[1].clip_playing && I->tracks[1].active_clip == 1 && I->tracks[3].clip_playing, "F: the tracks did not play on");
        to_step(h, 13);
        launch(h, 3, 2);                                 /* lands at 16 */
        to_step(h, 20);
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "F: refused");
    }
    {
        const int n = song_regions(h, rg);
        HX_ASSERT(n == 4, "F: four regions expected");
        HX_ASSERT(rg[0].start == 0 && rg[0].len == 8 && rg[0].slot[1] == 1 && rg[0].slot[3] == 1, "F: before it: as it was");
        HX_ASSERT(rg[1].start == 8 && rg[1].len == 8 && rg[1].slot[1] == 1 && rg[1].slot[3] == 1, "F: recorded: the links played on");
        HX_ASSERT(rg[2].start == 16 && rg[2].len == 4 && rg[2].slot[1] == 1 && rg[2].slot[3] == 2, "F: recorded: t3's launch");
        HX_ASSERT(rg[3].start == 20 && rg[3].len == 12 && rg[3].slot[1] == 1 && rg[3].slot[3] == 1, "F: after it: as it was");
        HX_ASSERT(song_entry_at(h, 1, 8, &e) >= 0 && e.off == 8, "F: t1 is not where it played");
        HX_ASSERT(song_entry_at(h, 1, 20, &e) >= 0 && e.off == 20, "F: the part after does not carry on");
        HX_ASSERT(song_entry_at(h, 3, 16, &e) >= 0 && e.off == 16, "F: t3's launch (1/4: the song position) is not where it played");
    }
    fresh(&h, &I);

    /* ---- G. Layer: a stopped clip goes back to the song ----------------- */
    HX_ASSERT(sv_link_len(h, 0, 1, 1, 48) == 0 && sv_link(h, 0, 2, 1) == 0, "G: rig");
    hx_set_param(h, "launch_quant", "3");
    song_play_from(h, 0);
    to_step(h, 2);
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "0");
        to_step(h, 5);
        launch(h, 2, 0);                                 /* lands at 8 */
        to_step(h, 10);
        hx_set_param(h, "t2_stop_at_end", "");           /* stops at 16 */
        to_step(h, 19);
        HX_ASSERT(I->tracks[2].clip_playing && I->tracks[2].active_clip == 1, "G: t2 is not back on the song's part");
        to_step(h, 24);
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "G: refused");
    }
    {
        const int n = song_regions(h, rg);
        HX_ASSERT(n == 3, "G: three regions expected");
        HX_ASSERT(rg[0].start == 0 && rg[0].len == 8 && rg[0].slot[2] == 1, "G: before the launch");
        HX_ASSERT(rg[1].start == 8 && rg[1].len == 8 && rg[1].slot[1] == 1 && rg[1].slot[2] == 0, "G: t2's clip");
        HX_ASSERT(rg[2].start == 16 && rg[2].len == 32 && rg[2].slot[1] == 1 && rg[2].slot[2] == 1, "G: back on the song's part");
        HX_ASSERT(song_entry_at(h, 2, 16, &e) >= 0 && e.off == 16, "G: t2's song part does not carry on");
    }

    fresh(&h, &I);

    /* ---- H. a Record count-in takes the count-in over -------------------- */
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "0");
        HX_ASSERT(sq_rb(h).st == SONG_SQ_COUNT, "H: no count-in");
        hx_render(h, 20);
        hx_set_param(h, "record_count_in", "1");
        int g = 0;
        while (I->count_in_ticks && g++ < 100000) hx_render(h, 1);
        hx_render(h, 4);
        HX_ASSERT(I->playing && I->tracks[1].recording, "H: the Record count-in did not arm its track");
        HX_ASSERT(!song_running(I) && sq_rb(h).st == SONG_SQ_IDLE && sq_rb(h).seq != seq0, "H: the song recording was not called off");
    }

    fresh(&h, &I);

    /* ---- I. every track on the song: it runs on; nothing to write -------- */
    HX_ASSERT(sv_link_len(h, 0, 1, 1, 8) == 0, "I: rig");
    song_play_from(h, 0);
    to_step(h, 2);
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "0");
        to_step(h, 12);
        HX_ASSERT(I->playing && song_running(I) && sq_rb(h).st == SONG_SQ_REC, "I: the song's end stopped a recording");
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_EMPTY, "I: a Layer recording with no clip played did not answer EMPTY");
        HX_ASSERT(song_regions(h, rg) == 1 && rg[0].start == 0 && rg[0].len == 8, "I: the song changed");
    }
    fresh(&h, &I);

    /* ---- J. Layer: a stopped clip beside another track's clip ----------- */
    HX_ASSERT(sv_link_len(h, 0, 1, 1, 48) == 0 && sv_link(h, 0, 2, 1) == 0, "J: rig");
    hx_set_param(h, "launch_quant", "3");
    song_play_from(h, 0);
    to_step(h, 2);
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "0");
        to_step(h, 5);
        launch(h, 2, 0);                                 /* lands at 8 */
        launch(h, 3, 0);                                 /* lands at 8 */
        to_step(h, 10);
        hx_set_param(h, "t2_stop_at_end", "");           /* stops at 16 */
        to_step(h, 24);
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "J: refused");
    }
    {
        HX_ASSERT(song_region_at(h, 16, &rg[0]) >= 0, "J: no region at 16");
        HX_ASSERT(rg[0].start == 16 && rg[0].len == 8 && rg[0].slot[2] == 1 && rg[0].slot[3] == 0,
                  "J: from 16, t2 is not the song's part beside t3's clip (a step of silence?)");
        HX_ASSERT(song_entry_at(h, 2, 16, &e) >= 0 && e.off == 16, "J: t2's song part does not carry on");
    }

    fresh(&h, &I);

    /* ---- K. building: still on; the song changing refuses it ----------- */
    HX_ASSERT(sv_link_len(h, 0, 1, 1, 16) == 0 && sv_unique(h, 0) == 0 && sv_link_len(h, 32, 3, 1, 16) == 0, "K: rig");
    HX_ASSERT(song_regions(h, rg) == 2 && rg[1].slot[3] == 1, "K: rig regions");
    hx_set_param(h, "launch_quant", "3");
    song_play_from(h, 0);
    to_step(h, 2);
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "0");
        to_step(h, 3);
        launch(h, 2, 1);                                 /* lands at 4 */
        to_step(h, 12);
        hx_set_param(h, "song_sq_end", "");
        hx_set_param(h, "transport", "stop");
        int g = 0;
        while (!song_jobs_busy(I) && g++ < 2000) hx_render(h, 1);
        HX_ASSERT(song_jobs_busy(I) && sq_rb(h).seq == seq0, "K: rig: its copies are not building");
        HX_ASSERT(sq_rb(h).st == SONG_SQ_DUE, "K: it went idle while its copies build");
        {
            const unsigned j0 = song_dg(h).jseq;
            hx_set_param(h, "song_split", "36");         /* (raw: sv_split would run the jobs out first) */
            HX_ASSERT(song_dg(h).jseq != j0 && song_dg(h).err == SONG_JOB_BUSY, "K: a song edit while its copies build did not answer BUSY");
        }
        hx_set_param(h, "clip_cut", "3 1 3 5");          /* the song's t3 link moves with the clip */
        song_jobs_wait(h);
        for (int i = 0; i < 200 && sq_rb(h).seq == seq0; i++) hx_render(h, 1);
        HX_ASSERT(sq_rb(h).seq != seq0 && sq_rb(h).err == SONG_JOB_MOVED, "K: not refused MOVED");
        HX_ASSERT(song_regions(h, rg) == 2 && rg[0].start == 0 && rg[0].len == 16 && rg[1].slot[3] == 5,
                  "K: something was written (or the cut's link did not move)");
    }

    /* ---- L. an Audio one-shot: from its top (quantized, then Now) ------- */
    for (int now = 0; now < 2; now++) {
        const uint32_t at = now ? 7 : 8;                 /* song step it lands at */
        fresh(&h, &I);
        hx_set_param(h, "t4_convert_to_audio", "");
        hx_set_param(h, "t4_au_set_shot", "0 1");
        HX_ASSERT(I->tracks[4].pad_mode == PAD_MODE_AUDIO && au_shot(I, 4, 0), "L: rig: t4 clip 0 is not an Audio one-shot");
        hx_set_param(h, "launch_quant", "3");            /* 1/4: a looping clip lands in step with the song */
        launch(h, 1, 0);
        hx_set_param(h, "transport", "play");
        to_step(h, 5);
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "1");
        to_step(h, 17);
        HX_ASSERT(sq_rb(h).st == SONG_SQ_REC && sq_rb(h).a == 0, "L: not recording from the song's start at the bar");
        if (now) { hx_set_param(h, "launch_quant", "0"); to_step(h, 16 + at); }
        else to_step(h, 21);                             /* 1/4: lands at step 24 = song step 8 */
        launch(h, 4, 0);
        launch(h, 3, 0);
        to_step(h, 28);
        HX_ASSERT(I->tracks[4].clip_playing && I->tracks[3].clip_playing, "L: the launches did not land");
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "L: the recording was refused");
        HX_ASSERT(song_region_at(h, at, &rg[0]) >= 0 && rg[0].start == at && rg[0].slot[4] == 0 && rg[0].slot[3] == 0,
                  now ? "L (Now): no region where they landed with t3's and t4's clips" : "L: no region from 8 with t3's and t4's clips");
        HX_ASSERT(song_entry_at(h, 4, at, &e) >= 0 && e.off == 0,
                  now ? "L (Now): the one-shot is not written from its top" : "L: the one-shot is not written from its top");
        HX_ASSERT(song_entry_at(h, 3, at, &e) >= 0 && e.off % 16 == at,
                  now ? "L (Now): the looping clip is not where the song position puts it" : "L: the looping clip is not where the song position puts it");
    }

    /* ---- M. a large song: no region-table overflow ---------------------- */
    fresh(&h, &I);
    song_note(h, 6, 0, 0, 50);
    song_note(h, 6, 1, 0, 51);
    song_note(h, 4, 0, 0, 52);
    for (int k = 0; k < 100; k++)
        HX_ASSERT(sv_link_len(h, (uint32_t)k * 4, 1 + (k & 3), 0, 4) == 0, "M: rig: a region refused");
    HX_ASSERT(song_regions(h, rg) == 100, "M: rig: 100 regions");
    hx_set_param(h, "launch_quant", "3");
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "1");
        int g = 0;
        while (I->count_in_ticks && g++ < 100000) hx_render(h, 1);
        HX_ASSERT(sq_rb(h).st == SONG_SQ_REC, "M: not recording after the count-in");
        const uint32_t g0 = I->global_tick, end = g0 + 398;
        uint32_t next = g0 + 1;
        int c = 0;
        g = 0;
        while (I->playing && I->global_tick < end && g++ < 4000000) {
            if (I->global_tick >= next) { launch(h, 6, c); c ^= 1; next += 8; }
            hx_render(h, 1);
        }
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "M: the recording was refused");
    }
    HX_ASSERT(I->song.sr_n <= SONG_SR_MAX && song_regions(h, rg) == 51, "M: not 51 regions (one a launch, and the first)");
    HX_ASSERT(!I->song.loop_set && I->song.loop_a == 0 && I->song.loop_b == 0, "M: the loop fields were written over");

    /* ---- N. a room refusal is retried once the Undo step's row goes ------ */
    fresh(&h, &I);
    for (int k = 0; k < 60; k++) {
        int er = sv_link_len(h, (uint32_t)k * 16, 1, 0, 16);
        if (!er) er = sv_unique(h, (uint32_t)k * 16);
        HX_ASSERT(!er, "N: rig: a unique region refused");
    }
    HX_ASSERT(sv_clr(h, 59 * 16, 60 * 16) == 0, "N: rig: clearing the last refused");
    {
        const int n0 = song_regions(h, rg);
        HX_ASSERT(n0 == 59 && I->song.ud[SONG_UD_UNDO].ok, "N: rig: 59 unique regions and an Undo step keeping a row");
        hx_set_param(h, "launch_quant", "3");
        song_play_from(h, 0);
        to_step(h, 2);
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "0");
        to_step(h, 3);
        launch(h, 2, 0);                                 /* lands at 4 */
        to_step(h, 12);
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, seq0);
        for (int i = 0; i < 200; i++) hx_render(h, 1);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "N: refused for room though dropping the Undo step made room");
        HX_ASSERT(song_regions(h, rg) == n0 + 2, "N: the recording was not written in");
    }

    /* ---- O. a reset keeps the outcome counter; a recording on says MOVED -- */
    fresh(&h, &I);
    launch(h, 1, 0);
    hx_set_param(h, "launch_quant", "5");
    hx_set_param(h, "transport", "play");
    to_step(h, 3);
    {
        unsigned s0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "1");
        to_step(h, 20);
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, s0);
        const unsigned s1 = sq_rb(h).seq;
        HX_ASSERT(s1 == s0 + 1 && sq_rb(h).err == SONG_JOB_OK, "O: rig: one recording");
        hx_set_param(h, "song_clear", "");
        song_jobs_wait(h);
        HX_ASSERT(song_regions(h, rg) == 0, "O: Clear Song did not clear");
        HX_ASSERT(sq_rb(h).seq == s1, "O: Clear Song reset the outcome counter");
        launch(h, 1, 0);
        hx_set_param(h, "transport", "play");
        to_step(h, 3);
        hx_set_param(h, "song_sq", "1");
        HX_ASSERT(sq_rb(h).st == SONG_SQ_WAIT, "O: not waiting for the bar");
        song_reset(I);                                   /* (as a project load does) */
        HX_ASSERT(sq_rb(h).st == SONG_SQ_IDLE && sq_rb(h).seq == s1 + 1 && sq_rb(h).err == SONG_JOB_MOVED,
                  "O: a recording on at a reset did not end with MOVED");
        hx_set_param(h, "transport", "stop");
        for (int i = 0; i < 200; i++) hx_render(h, 1);
        hx_set_param(h, "song_sq", "0");                 /* stopped: its own count-in */
        HX_ASSERT(sq_rb(h).st == SONG_SQ_COUNT && I->count_in_ticks, "O: no count-in");
        song_reset(I);
        HX_ASSERT(!I->count_in_ticks && !I->count_in_song, "O: the recording's count-in outlived the reset");
        for (int i = 0; i < 2000; i++) hx_render(h, 1);
        for (int t = 0; t < NUM_TRACKS; t++) HX_ASSERT(!I->tracks[t].recording, "O: a track armed at a dead count-in's end");
    }

    /* ---- P. a large recorded offset survives a save and load ------------- */
    fresh(&h, &I);
    hx_set_param(h, "t1_c0_loop_set", "64");             /* a 4-bar clip */
    hx_set_param(h, "launch_quant", "5");
    launch(h, 1, 0);
    hx_set_param(h, "transport", "play");
    to_step(h, 3);
    I->global_tick += 16000;                             /* (stands in for 33 minutes played: whole loops of the clip) */
    {
        const uint32_t g = I->global_tick;
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "1");
        to_step(h, g - 3 + 16 + 24);
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "P: refused");
        HX_ASSERT(song_entry_at(h, 1, 0, &e) >= 0 && e.off >= SONG_MAX_STEPS && e.off % 64 == 16,
                  "P: rig: t1's offset is not past bar 999, a bar into its clip");
        const uint32_t off = e.off;
        song_save_blob(I, song_blob);
        hx_destroy(h);                                   /* (the harness has one handle: a new instance replaces it) */
        h = hx_create(NULL); I = h->inst;
        song_load_blob(I, song_blob);
        HX_ASSERT(song_entry_at(h, 1, 0, &e) >= 0 && e.off == off, "P: the offset did not load back as it was saved");
    }

    /* ---- Q. Layer over part of an empty region: the rest of it stays ----- */
    fresh(&h, &I);
    HX_ASSERT(sv_new(h, 0, 48) == SONG_JOB_OK && song_regions(h, rg) == 1, "Q: rig: an empty region");
    hx_set_param(h, "launch_quant", "3");
    song_play_from(h, 0);
    to_step(h, 2);
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "0");
        to_step(h, 5);
        launch(h, 1, 0);                                 /* lands at 8 */
        to_step(h, 24);
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "Q: refused");
    }
    {
        const int n = song_regions(h, rg);
        HX_ASSERT(n == 3, "Q: the empty region's parts outside the recording were dropped");
        HX_ASSERT(rg[0].start == 0 && rg[0].len == 8 && rg[0].slot[1] < 0, "Q: the empty part before");
        HX_ASSERT(rg[1].start == 8 && rg[1].len == 16 && rg[1].slot[1] == 0, "Q: t1's clip");
        HX_ASSERT(rg[2].start == 24 && rg[2].len == 24 && rg[2].slot[1] < 0, "Q: the empty part after");
    }

    /* ...and Overwrite: what it writes over in the region is overwritten (its
     * silence a gap), the rest stays; the gap is not joined to the kept part */
    fresh(&h, &I);
    HX_ASSERT(sv_new(h, 0, 48) == SONG_JOB_OK, "Q: rig: an empty region");
    hx_set_param(h, "launch_quant", "3");
    song_play_from(h, 0);
    to_step(h, 2);
    {
        const unsigned seq0 = sq_rb(h).seq;
        hx_set_param(h, "song_sq", "1");
        to_step(h, 5);
        launch(h, 1, 0);                                 /* lands at 8 */
        to_step(h, 10);
        hx_set_param(h, "t1_stop_at_end", "");           /* stops at 16 */
        to_step(h, 24);
        hx_set_param(h, "song_sq_end", "");
        stop_and_write(h, seq0);
        HX_ASSERT(sq_rb(h).err == SONG_JOB_OK, "Q: Overwrite: refused");
    }
    {
        const int n = song_regions(h, rg);
        int got = 0;
        for (int k = 0; k < n; k++) {
            if (rg[k].start == 8 && rg[k].len == 8 && rg[k].slot[1] == 0) got |= 1;
            else if (rg[k].start == 24 && rg[k].len == 24 && rg[k].slot[1] < 0) got |= 2;
            else if (rg[k].start == 0 && rg[k].len == 2 && rg[k].slot[1] < 0) got |= 4;   /* (before it armed) */
            else got |= 8;
        }
        HX_ASSERT(got == 7, "Q: Overwrite: not t1's clip and the kept part after, the silence a gap");
    }

    hx_destroy(h);
    printf("PASS: song_sq (recording Session into the song)\n");
    return 0;
}
