/* tests/test_song_unique.c — unique regions (song_unique, song_split,
 * song_paste, and song_link into a unique region):
 *   - Make unique: every track of a linked region gets its own copy, written
 *     out to the region's length (Iter, Pingpong, drum lanes on their own
 *     lengths), all in one row index; the region plays exactly the notes it
 *     played linked, and an edit of the Session clip after it no longer
 *     reaches it; an Audio track's copy is the clip itself, looping. The edit
 *     answers once.
 *   - while the song plays over it: the same note-ons on the same ticks, and no
 *     program change sent again.
 *   - Split: the first half stays linked, the second is unique; a unique
 *     region splits into two unique ones; the notes do not move. At an edge:
 *     nothing; off the beat: on the beat before.
 *   - paste: into an empty stretch, Overwrite (a region it lands partway into
 *     is cut, or split), Extend (ripple), cut (the source goes, its gap left);
 *     a unique region pastes as a new one with copies of its own, a cut one
 *     moves its rows.
 *   - a clip assigned into a unique region: that track gets a copy, the region
 *     stays unique.
 *   - 64 unique regions: the next is refused, nothing changed; a region that
 *     changed while its copies were built: refused, nothing changed.
 *   - a track holding unique copies keeps its type.
 *   - unique regions and their rows save and load (sgv 3). */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static void wait_jobs(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    HX_ASSERT(!inst->song.ur.busy && inst->song.job_head == inst->song.job_tail, "the jobs never finished");
}
static void key(hx_t *h, const char *k, const char *fmt, int a, int b, int c, int d) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c, d);
    hx_set_param(h, k, v);
}
static void link1(hx_t *h, int start, int t, int c) {
    key(h, "song_link", "%d %d %d", start, t, c, 0);
    hx_set_param(h, "song_link_done", "");
}
static int sr_at(seq8_instance_t *I, uint32_t start) {
    for (int k = 0; k < I->song.sr_n; k++) if (I->song.sr[k].start == start) return k;
    return -1;
}
static int rg_at(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++) if (I->song.rg[t][i].start == start) return i;
    return -1;
}
static const song_rg_t *ent(seq8_instance_t *I, int t, uint32_t start) {
    const int i = rg_at(I, t, start);
    return i < 0 ? NULL : &I->song.rg[t][i];
}
static int n_unique(seq8_instance_t *I) {
    int n = 0;
    for (int k = 0; k < I->song.sr_n; k++) n += (I->song.sr[k].flags & SONG_SR_UNIQUE) != 0;
    return n;
}
static uint64_t held(seq8_instance_t *I) {
    uint64_t m = 0;
    for (int t = 0; t < SONG_TRACKS; t++) m |= I->song.hold[t];
    return m;
}
static void expect_sr(seq8_instance_t *I, uint32_t start, uint32_t len, int unique, const char *what) {
    char m[200];
    const int k = sr_at(I, start);
    snprintf(m, sizeof m, "%s: region at %u %s len %u flags %d (want len %u %s)", what, start, k >= 0 ? "found" : "MISSING",
             k >= 0 ? I->song.sr[k].len : 0, k >= 0 ? I->song.sr[k].flags : -1, len, unique ? "unique" : "linked");
    HX_ASSERT(k >= 0 && I->song.sr[k].len == len && !!(I->song.sr[k].flags & SONG_SR_UNIQUE) == !!unique, m);
}

/* ---- playback: note-ons (and program changes) on master ticks ----------- */
typedef struct { uint32_t tick; uint8_t note; } on_t;
static int g_pc, g_seen;
static void drain(on_t *out, int *n, uint32_t tick) {
    for (; g_seen < hx_stub_event_count(); g_seen++) {
        const hx_midi_event *e = hx_stub_event(g_seen);
        if (e->kind == HX_PARAM_SET) continue;
        const uint8_t st = e->bytes[1] & 0xF0;
        if (st == 0xC0) g_pc++;
        if (st == 0x90 && e->bytes[3] > 0 && *n < 2048) { out[*n].tick = tick; out[*n].note = e->bytes[2]; (*n)++; }
    }
}
/* Play from step 0 to step `end`; `at`/`k`/`v`: a key sent when the clock
 * reaches step `at` (none: at < 0). */
static void take(hx_t *h, uint32_t end, on_t *out, int *n, int at, const char *k, const char *v) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_clear_capture(h);
    g_seen = 0; g_pc = 0; *n = 0;
    song_play_from(h, 0);
    int guard = 4000000, sent = 0;
    while (I->playing && song_now(h) < ST(end) && guard-- > 0) {
        if (at >= 0 && !sent && song_now(h) >= ST(at) + 7) { hx_set_param(h, k, v); sent = 1; }
        hx_render(h, 1);
        drain(out, n, song_now(h) ? song_now(h) - 1 : 0);
    }
    HX_ASSERT(guard > 0, "the clock did not get there");
    HX_ASSERT(at < 0 || sent, "the key was never sent");
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) hx_render(h, 1);
}
static on_t g_a[2048], g_b[2048];
static int g_an, g_bn;
static void same(const char *what) {
    char m[256];
    for (int i = 0; i < g_an && i < g_bn; i++)
        if (g_a[i].tick != g_b[i].tick || g_a[i].note != g_b[i].note) {
            snprintf(m, sizeof m, "%s: note-on %d is %u@%u, was %u@%u", what, i, g_b[i].note, g_b[i].tick, g_a[i].note, g_a[i].tick);
            HX_ASSERT(0, m);
        }
    snprintf(m, sizeof m, "%s: %d note-ons, was %d", what, g_bn, g_an);
    HX_ASSERT(g_an == g_bn && g_an > 0, m);
}

/* Track 1: notes at steps 0 and 5 (Iter 1:2 on 5), 8 steps long. Track 2: a
 * drum track, lane 1 on 16 steps, lane 3 on 3. Track 3: Pingpong, 6 steps. */
static void content(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 0, 5, 62);
    I->tracks[1].clips[0].length = 8;
    I->tracks[1].clips[0].step_iter[5] = (uint8_t)(2 << 4 | 1);
    hx_set_param(h, "t2_l1_note_add", "0 100 6");
    hx_set_param(h, "t2_l3_note_add", "24 100 6");
    dl_rt(I->tracks[2].drum_clips[0], 3)->clip.length = 3;
    song_note(h, 3, 0, 1, 64);
    song_note(h, 3, 0, 4, 65);
    I->tracks[3].clips[0].length = 6;
    I->tracks[3].clips[0].playback_dir = 2;
    I->tracks[3].clips[0].pp_dir_state = initial_pp_dir(2);
    song_note(h, 1, 1, 0, 70);                        /* slot 1: for the assigns */
    song_note(h, 1, 1, 3, 71);
    song_note(h, 4, 1, 2, 72);
    song_note(h, 7, 2, 0, 40);                        /* slot 2: a region after the song's, so it runs on */
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_t *s = &I->song;
    HX_NO_LEAD(h);
    content(h);

    /* ================= Make unique, stopped ================= */
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 48");
    link1(h, 48, 7, 2);
    expect_sr(I, 0, 48, 0, "setup: a linked region, 3 bars");
    HX_ASSERT(s->sr[sr_at(I, 0)].tracks == 0x0E, "setup: tracks 1-3");
    take(h, 48, g_a, &g_an, -1, NULL, NULL);
    {
        const uint32_t seq = s->job_seq;
        hx_set_param(h, "song_unique", "20");          /* any step inside it */
        HX_ASSERT(s->job_seq == seq && s->uq.op == SONG_UQ_MAKE, "Make unique answered before its copies were built");
        HX_ASSERT(!(s->sr[sr_at(I, 0)].flags & SONG_SR_UNIQUE), "the region changed before its copies were built");
        wait_jobs(h);
        char m[96];
        snprintf(m, sizeof m, "Make unique answered %u times (err %d)", s->job_seq - seq, s->job_err);
        HX_ASSERT(s->job_seq == seq + 1 && s->job_err == SONG_JOB_OK, m);
    }
    expect_sr(I, 0, 48, 1, "made unique");
    {
        const song_rg_t *a = ent(I, 1, 0), *b = ent(I, 2, 0), *c = ent(I, 3, 0);
        HX_ASSERT(a && b && c && !SONG_RG_LINKED(a) && !SONG_RG_LINKED(b) && !SONG_RG_LINKED(c), "an entry still links");
        HX_ASSERT(a->row == b->row && b->row == c->row, "the copies are not in one row index");
        HX_ASSERT(a->len == 48 && a->loop == 0 && a->id == s->sr[sr_at(I, 0)].id, "track 1's copy is not the region's length, written out");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + a->row].length == 48, "track 1's copy is not 48 steps");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + a->row].step_iter[5] == 0, "the copy kept an Iter: not written out");
        HX_ASSERT(I->tracks[2].drum_clips[CLIP_HID0 + b->row], "the drum copy has no drum clip");
        HX_ASSERT(!held(I) && !s->uq.op, "rows still held after the edit");
    }
    take(h, 48, g_b, &g_bn, -1, NULL, NULL);
    same("made unique, played");
    /* the Session clip edited: the unique region no longer hears it */
    song_note(h, 1, 0, 2, 66);
    take(h, 48, g_b, &g_bn, -1, NULL, NULL);
    same("a Session edit after Make unique");
    song_note(h, 1, 0, 2, 66);                          /* (toggled back off) */
    /* again: nothing to do, answered */
    {
        const uint32_t seq = s->job_seq;
        hx_set_param(h, "song_unique", "0");
        hx_set_param(h, "song_unique", "200");          /* a gap */
        HX_ASSERT(s->job_seq == seq + 2 && s->job_err == SONG_JOB_OK && !s->uq.op && s->job_head == s->job_tail,
                  "a unique region or a gap: not answered at once as a no-op");
    }

    /* ================= save / load ================= */
    {
        static char blob[SONG_BLOB_MAX];
        song_rg_t was[4];
        int nc = 0;
        const int srn = s->sr_n;
        for (int t = 1; t <= 3; t++) was[t] = *ent(I, t, 0);
        nc = I->tracks[1].clips[CLIP_HID0 + was[1].row].note_count;
        song_save_blob(I, blob);
        hx_destroy(h);                                 /* (one instance at a time: the pools are the process's) */
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        s = &I->song;
        HX_NO_LEAD(h);
        song_load_blob(I, blob);
        HX_ASSERT(s->sr_n == srn, "regions lost");
        expect_sr(I, 0, 48, 1, "loaded: still unique");
        for (int t = 1; t <= 3; t++) {
            const song_rg_t *b = ent(I, t, 0);
            HX_ASSERT(b && !SONG_RG_LINKED(b) && b->row == was[t].row && b->off == was[t].off && b->loop == was[t].loop
                      && b->id == was[t].id, "a unique entry did not round-trip");
        }
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + ent(I, 1, 0)->row].note_count == nc, "the copy's notes did not round-trip");
        take(h, 48, g_b, &g_bn, -1, NULL, NULL);
        same("loaded, played");
    }

    /* ================= Split ================= */
    /* a unique region: two unique ones, the notes where they were */
    {
        const uint32_t seq = s->job_seq;
        const int row0 = ent(I, 1, 0)->row;
        hx_set_param(h, "song_split", "18");            /* off the beat: on the beat before (16) */
        wait_jobs(h);
        HX_ASSERT(s->job_seq == seq + 1 && s->job_err == SONG_JOB_OK, "the split did not answer once");
        expect_sr(I, 0, 16, 1, "first half");
        expect_sr(I, 16, 32, 1, "second half");
        HX_ASSERT(ent(I, 1, 0)->row == row0, "the first half lost its copy");
        HX_ASSERT(ent(I, 1, 16)->row == ent(I, 2, 16)->row && ent(I, 1, 16)->row != row0, "the second half is not in one new row index");
        HX_ASSERT(n_unique(I) == 2, "unique regions");
        take(h, 48, g_b, &g_bn, -1, NULL, NULL);
        same("a unique region split");
    }
    /* at an edge: nothing, answered */
    {
        const uint32_t seq = s->job_seq, rev = s->rev;
        hx_set_param(h, "song_split", "16");
        hx_set_param(h, "song_split", "0");
        hx_set_param(h, "song_split", "2");             /* rounds down to the region's start */
        HX_ASSERT(s->job_seq == seq + 3 && s->rev == rev && s->sr_n == 3, "a split at an edge did something");
    }
    /* a linked region: first half linked, second unique */
    hx_set_param(h, "song_clear", "");
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 48");
    link1(h, 48, 7, 2);
    take(h, 48, g_a, &g_an, -1, NULL, NULL);
    hx_set_param(h, "song_split", "20");
    wait_jobs(h);
    expect_sr(I, 0, 20, 0, "first half stays linked");
    expect_sr(I, 20, 28, 1, "second half unique");
    HX_ASSERT(SONG_RG_LINKED(ent(I, 1, 0)) && !SONG_RG_LINKED(ent(I, 1, 20)) && ent(I, 1, 20)->off == 20,
              "the second half is not the region's copy played from the split");
    take(h, 48, g_b, &g_bn, -1, NULL, NULL);
    same("a linked region split");

    /* ================= Make unique and Split while the song plays ================= */
    hx_set_param(h, "song_clear", "");
    I->tracks[1].clips[0].program = 5;
    I->tracks[3].clips[0].program = 9;
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 48");
    link1(h, 48, 7, 2);
    take(h, 48, g_a, &g_an, -1, NULL, NULL);
    const int pc0 = g_pc;
    HX_ASSERT(pc0 >= 2, "control: the linked run sends its programs");
    take(h, 48, g_b, &g_bn, 21, "song_unique", "0");
    same("Make unique mid-region, playing");
    {
        char m[96];
        snprintf(m, sizeof m, "programs sent: %d, linked %d", g_pc, pc0);
        HX_ASSERT(g_pc == pc0, m);
    }
    expect_sr(I, 0, 48, 1, "made unique while playing");
    /* ...and the tracks are on their copies from the swap on, not at the region's end */
    {
        hx_set_param(h, "song_clear", "");
        hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 48");
        link1(h, 48, 7, 2);
        song_play_from(h, 0);
        song_run_to(h, ST(10));
        HX_ASSERT(I->tracks[1].active_clip == 0, "control: track 1 plays its Session clip");
        hx_set_param(h, "song_unique", "0");
        wait_jobs(h);
        HX_ASSERT(I->playing && song_now(h) < ST(16), "setup: still inside the region");
        HX_ASSERT(I->tracks[1].active_clip == CLIP_HID0 + ent(I, 1, 0)->row && I->tracks[1].clip_playing,
                  "track 1 is not on its copy right after Make unique");
        hx_set_param(h, "transport", "stop");
        for (int i = 0; i < 64; i++) hx_render(h, 1);
    }
    /* split while playing over the second half: the same notes */
    take(h, 48, g_a, &g_an, -1, NULL, NULL);
    take(h, 48, g_b, &g_bn, 9, "song_split", "8");
    same("a split behind the playhead, playing");
    expect_sr(I, 8, 40, 1, "split while playing");
    I->tracks[1].clips[0].program = -1;
    I->tracks[3].clips[0].program = -1;

    /* ================= a region changed while its copies were built ================= */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);
    {
        hx_set_param(h, "song_unique", "0");
        hx_set_param(h, "song_len", "0 32");             /* before any copy is built */
        wait_jobs(h);
        HX_ASSERT(s->job_err == SONG_JOB_MOVED, "a region that changed was made unique anyway");
        expect_sr(I, 0, 32, 0, "still linked");
        HX_ASSERT(!held(I) && !(song_track_rows(s, 1)), "rows left held or used");
    }

    /* ================= an insert inside a unique region ================= */
    hx_set_param(h, "song_clear", "");
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 32");
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    link1(h, 64, 1, 0);                                  /* track 1 alone: its next free row is not the others' */
    hx_set_param(h, "song_unique", "64");
    wait_jobs(h);
    {
        const uint32_t seq = s->job_seq;
        hx_set_param(h, "song_ins", "-1 16 8");
        wait_jobs(h);
        HX_ASSERT(s->job_seq == seq + 1, "the insert's split copies answered again (a second answer reaches the next edit)");
        expect_sr(I, 0, 16, 1, "the insert's first half");
        expect_sr(I, 24, 16, 1, "the insert's second half: unique");
        HX_ASSERT(ent(I, 1, 24)->row == ent(I, 2, 24)->row && ent(I, 2, 24)->row == ent(I, 3, 24)->row,
                  "the second half's copies are not in one row index");
    }

    /* ================= paste ================= */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);                                   /* A [0,8) */
    link1(h, 32, 1, 1);                                  /* B [32,48) */
    expect_sr(I, 0, 8, 0, "setup A");
    expect_sr(I, 32, 16, 0, "setup B");
    {   /* into an empty stretch */
        const uint32_t seq = s->job_seq;
        hx_set_param(h, "song_paste", "0 64 0 0");
        HX_ASSERT(s->job_seq == seq + 1 && s->job_err == SONG_JOB_OK, "a linked paste did not answer at once");
        expect_sr(I, 64, 8, 0, "pasted");
        HX_ASSERT(ent(I, 1, 64) && ent(I, 1, 64)->lnk == 1 && ent(I, 1, 64)->id != ent(I, 1, 0)->id, "the paste does not link the same slot");
        expect_sr(I, 0, 8, 0, "the source stayed");
    }
    /* Overwrite partway into B: B cut */
    hx_set_param(h, "song_paste", "0 44 0 0");
    expect_sr(I, 32, 12, 0, "B cut to where the paste lands");
    expect_sr(I, 44, 8, 0, "pasted over B's end");
    expect_sr(I, 64, 8, 0, "the region after untouched");
    /* Overwrite inside B: split around it, its second half carrying its phase */
    hx_set_param(h, "song_paste", "0 34 0 0");
    expect_sr(I, 32, 2, 0, "B's first part");
    expect_sr(I, 34, 8, 0, "pasted inside B");
    expect_sr(I, 42, 2, 0, "B's second part, a region of its own");
    HX_ASSERT(ent(I, 1, 42)->lnk == 2 && ent(I, 1, 42)->off == 10, "B's second part lost its phase");
    /* Extend: everything from the paste point moves right; a region it lands in splits */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);                                   /* A [0,8) */
    link1(h, 32, 1, 1);                                  /* B [32,48) */
    link1(h, 64, 4, 1);                                  /* C [64,80) */
    hx_set_param(h, "song_paste", "0 36 1 0");
    expect_sr(I, 32, 4, 0, "B before the paste");
    expect_sr(I, 36, 8, 0, "pasted");
    expect_sr(I, 44, 12, 0, "B's rest after it");
    expect_sr(I, 72, 16, 0, "C moved by the paste's length");
    HX_ASSERT(ent(I, 1, 44)->off == 4, "B's rest lost its phase");
    /* cut: the source goes, its gap left */
    hx_set_param(h, "song_paste", "72 100 0 1");
    HX_ASSERT(sr_at(I, 72) < 0 && ent(I, 4, 72) == NULL, "the cut source stayed");
    expect_sr(I, 100, 16, 0, "the cut region landed");
    HX_ASSERT(ent(I, 4, 100) && ent(I, 4, 100)->lnk == 2, "it does not link what it linked");
    /* past the end: refused, nothing changed */
    {
        const uint32_t rev = s->rev;
        key(h, "song_paste", "0 %d 0 0", (int)SONG_MAX_STEPS - 4, 0, 0, 0);
        HX_ASSERT(s->job_err == SONG_JOB_FULL && s->rev == rev, "a paste past the end");
        hx_set_param(h, "song_paste", "5 120 0 0");      /* not a region's start */
        HX_ASSERT(s->job_err == SONG_JOB_MOVED && s->rev == rev, "a paste of no region");
    }
    /* a unique region pastes as a new one, copies of its own */
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    expect_sr(I, 0, 8, 1, "A unique");
    {
        const int rowA = ent(I, 1, 0)->row, u0 = n_unique(I);
        const uint32_t seq = s->job_seq;
        hx_set_param(h, "song_paste", "0 128 0 0");
        wait_jobs(h);
        HX_ASSERT(s->job_seq == seq + 1 && s->job_err == SONG_JOB_OK, "a unique paste did not answer once");
        expect_sr(I, 128, 8, 1, "a unique paste");
        HX_ASSERT(ent(I, 1, 128)->row != rowA && n_unique(I) == u0 + 1, "the paste shares the source's copy");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + ent(I, 1, 128)->row].note_count == I->tracks[1].clips[CLIP_HID0 + rowA].note_count,
                  "the paste's copy is not the source's");
        /* ...and cut: its rows move with it */
        const int rowP = ent(I, 1, 128)->row;
        hx_set_param(h, "song_paste", "128 144 0 1");
        HX_ASSERT(s->job_err == SONG_JOB_OK && sr_at(I, 128) < 0, "the cut unique region stayed");
        expect_sr(I, 144, 8, 1, "the cut unique region landed");
        HX_ASSERT(ent(I, 1, 144)->row == rowP && !held(I), "a cut unique region did not move its row");
    }

    /* ================= a clip assigned into a unique region ================= */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);
    hx_set_param(h, "song_len", "0 32");
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    {
        const int row = ent(I, 1, 0)->row;
        const uint32_t seq = s->job_seq;
        link1(h, 0, 4, 1);                               /* track 4, slot 1: a copy */
        wait_jobs(h);
        HX_ASSERT(s->job_seq == seq + 1 && s->job_err == SONG_JOB_OK, "the assign did not answer once");
        expect_sr(I, 0, 32, 1, "the region stays unique");
        HX_ASSERT(ent(I, 4, 0) && !SONG_RG_LINKED(ent(I, 4, 0)) && ent(I, 4, 0)->row == row && ent(I, 4, 0)->len == 32,
                  "track 4 did not get a copy in the region's row");
        HX_ASSERT(s->sr[sr_at(I, 0)].tracks == 0x12, "tracks");
        /* it loops to fill: slot 1 (16 steps) twice */
        take(h, 32, g_b, &g_bn, -1, NULL, NULL);
        int n72 = 0;
        for (int i = 0; i < g_bn; i++) n72 += g_b[i].note == 72;
        HX_ASSERT(n72 == 2, "the copy did not loop to fill the region");
        /* track 1 replaced: a copy of slot 1, in another row while the old one goes */
        link1(h, 0, 1, 1);
        wait_jobs(h);
        HX_ASSERT(s->job_err == SONG_JOB_OK && ent(I, 1, 0)->row != row && !((song_track_rows(s, 1) >> row) & 1u),
                  "track 1's copy was not replaced, or its old row kept");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + row].note_count == 0 && !((s->hold[1] >> row) & 1u),
                  "the replaced copy's row was not let go");
        take(h, 32, g_b, &g_bn, -1, NULL, NULL);
        int n70 = 0, n60 = 0;
        for (int i = 0; i < g_bn; i++) { n70 += g_b[i].note == 70; n60 += g_b[i].note == 60; }
        HX_ASSERT(n70 == 2 && n60 == 0, "track 1 does not play its new copy");
        /* a scene into it: every track with a clip there */
        hx_set_param(h, "song_link_row", "0 1"); hx_set_param(h, "song_link_done", "");
        wait_jobs(h);
        HX_ASSERT(s->job_err == SONG_JOB_OK && (s->sr[sr_at(I, 0)].flags & SONG_SR_UNIQUE), "a scene into a unique region");
    }

    /* ================= a track with unique copies keeps its type ================= */
    hx_set_param(h, "t1_convert_to_drum", "1");
    HX_ASSERT(I->tracks[1].pad_mode != PAD_MODE_DRUM, "a track with unique copies was converted");
    hx_set_param(h, "t1_pad_mode", "1");
    HX_ASSERT(I->tracks[1].pad_mode != PAD_MODE_DRUM, "pad_mode converted a track with unique copies");
    hx_set_param(h, "t5_convert_to_drum", "1");
    HX_ASSERT(I->tracks[5].pad_mode == PAD_MODE_DRUM, "control: a track with none converts");
    hx_set_param(h, "t5_convert_to_melodic", "1");

    /* ================= an Audio track: a looping copy of the clip ================= */
    hx_set_param(h, "song_clear", "");
    hx_set_param(h, "t6_convert_to_audio", "1");
    HX_ASSERT(I->tracks[6].pad_mode == PAD_MODE_AUDIO, "setup: an Audio track");
    snprintf(I->au_store[6][0].name, sizeof I->au_store[6][0].name, "%s", "beat.wav");
    link1(h, 0, 6, 0);
    hx_set_param(h, "song_len", "0 64");
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    HX_ASSERT(s->job_err == SONG_JOB_OK, "an Audio track's Make unique");
    {
        const song_rg_t *r = ent(I, 6, 0);
        HX_ASSERT(r && !SONG_RG_LINKED(r) && r->loop == 1 && r->off == 0, "the Audio copy does not loop");
        HX_ASSERT(!strcmp(I->au_store[6][CLIP_HID0 + r->row].name, "beat.wav"), "the Audio copy has not the clip's sample");
    }

    /* ================= 64 unique regions, then SONG FULL ================= */
    hx_set_param(h, "song_clear", "");
    for (int k = 0; k < SONG_UQ_MAX; k++) {
        link1(h, k * 16, k & 1 ? 4 : 1, k & 1 ? 1 : 0);   /* (two tracks: a track's store holds 64 regions) */
        key(h, "song_unique", "%d", k * 16, 0, 0, 0);
        wait_jobs(h);
        if (s->job_err) { char m[64]; snprintf(m, sizeof m, "unique region %d refused (%d)", k, s->job_err); HX_ASSERT(0, m); }
    }
    HX_ASSERT(n_unique(I) == SONG_UQ_MAX, "setup: 64 unique regions");
    link1(h, 64 * 16, 3, 0);
    {
        const uint32_t rev = s->rev;
        key(h, "song_unique", "%d", 64 * 16, 0, 0, 0);
        { char m[128]; snprintf(m, sizeof m, "the 65th was not refused whole: err %d rev %d op %d held %llx", s->job_err,
                                s->rev != rev, s->uq.op, (unsigned long long)held(I));
          HX_ASSERT(s->job_err == SONG_JOB_UFULL && s->rev == rev && !s->uq.op && !held(I), m); }
        expect_sr(I, 64 * 16, 6, 0, "it stays linked");
        hx_set_param(h, "song_split", "4");
        HX_ASSERT(s->job_err == SONG_JOB_UFULL && s->rev == rev, "a split past 64");
        hx_set_param(h, "song_paste", "0 1100 0 0");
        HX_ASSERT(s->job_err == SONG_JOB_UFULL && s->rev == rev, "a unique paste past 64");
        hx_set_param(h, "song_ins", "-1 4 4");
        HX_ASSERT(s->job_err == SONG_JOB_UFULL && s->rev == rev, "an insert splitting a unique region past 64");
        hx_set_param(h, "song_paste", "1024 1100 0 0");   /* a linked one still pastes */
        HX_ASSERT(s->job_err == SONG_JOB_OK, "a linked paste refused at 64 unique");
    }

    hx_destroy(h);
    printf("PASS: unique regions: Make unique, Split, paste, assign, capacity, conversion, save / load\n");
    return 0;
}
