/* tests/test_song_unique.c — unique regions (song_unique, song_split,
 * song_paste, and song_link into a unique region):
 *   - Make unique: every track of a linked region gets its own copy, written
 *     out to the region's length (Iter, Pingpong, drum lanes on their own
 *     lengths), all in one row index; the region plays exactly the notes it
 *     played linked, and an edit of the Session clip after it no longer
 *     reaches it; an Audio track's copy is the clip itself, looping. The edit
 *     answers once.
 *   - only with the transport stopped: asked for while it plays, or the
 *     transport started while its copies are built, refused (PLAYING),
 *     nothing changed; the song then plays the same note-ons on the same
 *     ticks, and no program change sent again.
 *   - Split: the first half stays linked, the second is unique; a unique
 *     region splits into two unique ones; the notes do not move. At an edge:
 *     nothing; off the beat: on the beat before.
 *   - paste: into an empty stretch, Overwrite (a region it lands partway into
 *     is cut, or split), Extend (ripple), cut (the source goes, its gap left);
 *     a unique region pastes as a new one with copies of its own, a cut one
 *     moves its rows.
 *   - a clip assigned into a unique region: that track gets a copy, the region
 *     stays unique.
 *   - 62 unique regions: the next is refused, nothing changed; a region that
 *     changed while its copies were built: refused, nothing changed.
 *   - unique regions and their rows save and load (sgv 3). */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static void wait_jobs(hx_t *h) {
    /* (an Audio track's copy waits for its sample's load: the loader thread, given time) */
    HX_ASSERT(song_jobs_wait_n(h, 8000, 200) >= 0, "the jobs never finished");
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
/* the song read back as the UI reads it (song_sr, song_rg_<t> + song_rgx_<t>) */
static int n_regions(hx_t *h) {
    static song_rb_region_t l[SONG_RB_MAX];
    return song_regions(h, l);
}
/* the song-wide region starting at `start` (its index in song_regions), or -1 */
static int sr_at(hx_t *h, uint32_t start) {
    static song_rb_region_t l[SONG_RB_MAX];
    const int n = song_regions(h, l);
    for (int k = 0; k < n; k++) if (l[k].start == start) return k;
    return -1;
}
/* ...the region itself; none there: no flags, no tracks */
static song_rb_region_t sr_get(hx_t *h, uint32_t start) {
    static song_rb_region_t l[SONG_RB_MAX];
    song_rb_region_t w;
    const int n = song_regions(h, l);
    memset(&w, 0, sizeof w);
    w.id = -1;
    for (int k = 0; k < n; k++) if (l[k].start == start) return l[k];
    return w;
}
static int has_ent(hx_t *h, int t, uint32_t start) {
    return song_entry_at(h, t, start, NULL) >= 0;
}
/* track t's entry starting at `start`; none there: row -1, slot -2, id -1
 * (so it matches no entry that is there) */
static song_rb_entry_t ent(hx_t *h, int t, uint32_t start) {
    song_rb_entry_t e;
    if (song_entry_at(h, t, start, &e) >= 0) return e;
    memset(&e, 0xFF, sizeof e);
    e.slot = -2;
    return e;
}
static int n_unique(hx_t *h) {
    static song_rb_region_t l[SONG_RB_MAX];
    const int sn = song_regions(h, l);
    int n = 0;
    for (int k = 0; k < sn; k++) n += (l[k].flags & SONG_SR_UNIQUE) != 0;
    return n;
}
static uint64_t held(seq8_instance_t *I) {
    uint64_t m = 0;
    for (int t = 0; t < SONG_TRACKS; t++) m |= I->song.hold[t];   /* internal: rows held for a build have no read-back */
    return m;
}
static void expect_sr(hx_t *h, uint32_t start, uint32_t len, int unique, const char *what) {
    char m[200];
    const int k = sr_at(h, start);
    const song_rb_region_t w = sr_get(h, start);
    snprintf(m, sizeof m, "%s: region at %u %s len %u flags %d (want len %u %s)", what, start, k >= 0 ? "found" : "MISSING",
             k >= 0 ? w.len : 0, k >= 0 ? w.flags : -1, len, unique ? "unique" : "linked");
    HX_ASSERT(k >= 0 && w.len == len && !!(w.flags & SONG_SR_UNIQUE) == !!unique, m);
}

/* ---- playback: note-ons (and program changes) on master ticks ----------- */
typedef struct { uint32_t tick; uint8_t note; } on_t;
static int g_pc, g_seen, g_held[16][128], g_offs;   /* g_offs: note-offs recorded too (note + 128) */
static void drain(on_t *out, int *n, uint32_t tick) {
    for (; g_seen < hx_stub_event_count(); g_seen++) {
        const hx_midi_event *e = hx_stub_event(g_seen);
        if (e->kind == HX_PARAM_SET) continue;
        const uint8_t st = e->bytes[1] & 0xF0, ch = e->bytes[1] & 0x0F, nn = e->bytes[2] & 0x7F;
        if (st == 0xC0) g_pc++;
        if (st == 0x90 && e->bytes[3] > 0) {
            g_held[ch][nn]++;
            if (*n < 2048) { out[*n].tick = tick; out[*n].note = e->bytes[2]; (*n)++; }
        } else if ((st == 0x80 || st == 0x90) && g_held[ch][nn] > 0) {
            g_held[ch][nn]--;
            if (g_offs && *n < 2048) { out[*n].tick = tick; out[*n].note = (uint8_t)(nn + 128); (*n)++; }
        }
    }
}
/* Play from step 0 to step `end`; a key k = v sent when the clock reaches
 * master tick `at` (none: at < 0). Every note-on gets its note-off. */
static void take_at(hx_t *h, uint32_t end, on_t *out, int *n, int64_t at, const char *k, const char *v) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_clear_capture(h);
    g_seen = 0; g_pc = 0; *n = 0;
    memset(g_held, 0, sizeof g_held);
    song_play_from(h, 0);
    int guard = 4000000, sent = 0;
    while (I->playing && song_now(h) < ST(end) && guard-- > 0) {
        if (at >= 0 && !sent && song_now(h) >= (uint32_t)at) { hx_set_param(h, k, v); sent = 1; }
        /* an edit's Audio copy waits on the loader thread: give it time
         * while the edit is under way, or a fast build plays the song out
         * before the copy is in and the edit lands after the stop */
        if (sent && song_jobs_busy(I)) usleep(200);
        hx_render(h, 1);
        drain(out, n, song_now(h) ? song_now(h) - 1 : 0);
    }
    HX_ASSERT(guard > 0, "the clock did not get there");
    HX_ASSERT(at < 0 || sent, "the key was never sent");
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) { hx_render(h, 1); drain(out, n, song_now(h)); }
    int hung = 0;
    for (int c = 0; c < 16; c++) for (int i = 0; i < 128; i++) hung += g_held[c][i];
    HX_ASSERT(!hung, "a note was left hanging");
}
static void take(hx_t *h, uint32_t end, on_t *out, int *n, int at, const char *k, const char *v) {
    take_at(h, end, out, n, at < 0 ? -1 : (int64_t)ST(at) + 7, k, v);
}
/* b must be a, then a again `by` ticks later (in any order within a tick) */
static int on_cmp(const void *x, const void *y);
static void repeats(const on_t *a, int an, on_t *b, int bn, uint32_t by, const char *what) {
    static on_t want[4096];
    char m[200];
    snprintf(m, sizeof m, "%s: %d note-ons, want %d", what, bn, 2 * an);
    HX_ASSERT(bn == 2 * an && an > 0 && bn <= 4096, m);
    for (int i = 0; i < bn; i++) { want[i] = a[i % an]; if (i >= an) want[i].tick += by; }
    qsort(want, (size_t)bn, sizeof want[0], on_cmp);
    qsort(b, (size_t)bn, sizeof b[0], on_cmp);
    for (int i = 0; i < bn; i++) {
        snprintf(m, sizeof m, "%s: note-on %d is %u@%u, want %u@%u", what, i, b[i].note, b[i].tick, want[i].note, want[i].tick);
        HX_ASSERT(b[i].tick == want[i].tick && b[i].note == want[i].note, m);
    }
}
static on_t g_a[2048], g_b[2048];
static int g_an, g_bn;
/* within one tick the order is not heard (a ratchet's hit and a note on
 * the same tick go out in either order): compared by tick, then note */
static int on_cmp(const void *x, const void *y) {
    const on_t *a = x, *b = y;
    return a->tick != b->tick ? (a->tick < b->tick ? -1 : 1) : (int)a->note - (int)b->note;
}
static void same(const char *what) {
    char m[256];
    qsort(g_a, (size_t)g_an, sizeof g_a[0], on_cmp);
    qsort(g_b, (size_t)g_bn, sizeof g_b[0], on_cmp);
    for (int i = 0; i < g_an && i < g_bn; i++)
        if (g_a[i].tick != g_b[i].tick || g_a[i].note != g_b[i].note) {
            snprintf(m, sizeof m, "%s: note-on %d is %u@%u, was %u@%u", what, i, g_b[i].note, g_b[i].tick, g_a[i].note, g_a[i].tick);
            HX_ASSERT(0, m);
        }
    snprintf(m, sizeof m, "%s: %d note-ons, was %d", what, g_bn, g_an);
    HX_ASSERT(g_an == g_bn && g_an > 0, m);
}

/* U's 48 steps as heard (g_a, sorted, notes 40 and 72 — other regions'
 * — left out), laid out by segments: [from, to) of U played at dst. The song
 * played to `end`, its notes but 40 and 72, must be exactly that. */
typedef struct { uint32_t from, to, dst; } seg_t;
static void expect_map(hx_t *h, const seg_t *sg, int ns, uint32_t end, const char *what) {
    static on_t want[4096];
    int nw = 0, nb = 0;
    char m[200];
    for (int k = 0; k < ns; k++)
        for (int i = 0; i < g_an; i++) {
            if (g_a[i].note == 40 || g_a[i].note == 72) continue;
            if (g_a[i].tick < ST(sg[k].from) || g_a[i].tick >= ST(sg[k].to)) continue;
            want[nw] = g_a[i]; want[nw].tick = g_a[i].tick - ST(sg[k].from) + ST(sg[k].dst); nw++;
        }
    take(h, end, g_b, &g_bn, -1, NULL, NULL);
    for (int i = 0; i < g_bn; i++) if (g_b[i].note != 40 && g_b[i].note != 72) g_b[nb++] = g_b[i];
    qsort(want, (size_t)nw, sizeof want[0], on_cmp);
    qsort(g_b, (size_t)nb, sizeof g_b[0], on_cmp);
    for (int i = 0; i < nw && i < nb; i++) {
        snprintf(m, sizeof m, "%s: note-on %d is %u@%u, want %u@%u", what, i, g_b[i].note, g_b[i].tick, want[i].note, want[i].tick);
        HX_ASSERT(g_b[i].tick == want[i].tick && g_b[i].note == want[i].note, m);
    }
    snprintf(m, sizeof m, "%s: %d note-ons, want %d", what, nb, nw);
    HX_ASSERT(nb == nw && nw > 0, m);
}
/* U [0,48): Session row 1 on tracks 1-3, made unique; g_a its notes */
static void make_u(hx_t *h) {
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0); link1(h, 0, 2, 0); link1(h, 0, 3, 0);   /* (not the arp: its pattern starts where its notes do) */
    hx_set_param(h, "song_len", "0 48");
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    take(h, 48, g_a, &g_an, -1, NULL, NULL);
    qsort(g_a, (size_t)g_an, sizeof g_a[0], on_cmp);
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
    song_t *s = &I->song;   /* internal: the handle the labeled reads below use */
    HX_NO_LEAD(h);
    content(h);

    /* ================= Make unique, stopped ================= */
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 48");
    link1(h, 48, 7, 2);
    expect_sr(h, 0, 48, 0, "setup: a linked region, 3 bars");
    HX_ASSERT(sr_get(h, 0).tracks == 0x0E, "setup: tracks 1-3");
    take(h, 48, g_a, &g_an, -1, NULL, NULL);
    {
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_unique", "20");          /* any step inside it */
        HX_ASSERT(song_dg(h).jseq == seq && s->uq.op == SONG_UQ_MAKE, "Make unique answered before its copies were built");   /* internal: which edit is under way */
        HX_ASSERT(!(sr_get(h, 0).flags & SONG_SR_UNIQUE), "the region changed before its copies were built");
        /* while the copies are built the song's revision stays: a screen
         * holding the edit ahead does not read the song back as it was */
        const uint32_t rev = song_dg(h).rev;
        for (int k = 0; k < 8000 && song_dg(h).jobs > 1; k++) hx_render(h, 1);
        HX_ASSERT(s->job[s->job_tail % SONG_JOBS].kind == SONG_JOB_UQS && song_dg(h).rev == rev,   /* internal: the kind of the job at the queue's head */
                  "a copy being built moved the song's revision");
        wait_jobs(h);
        HX_ASSERT(song_dg(h).rev != rev, "the swap did not move the revision");
        char m[96];
        snprintf(m, sizeof m, "Make unique answered %u times (err %d)", song_dg(h).jseq - seq, song_dg(h).err);
        HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_OK, m);
    }
    expect_sr(h, 0, 48, 1, "made unique");
    {
        const int ha = has_ent(h, 1, 0), hb = has_ent(h, 2, 0), hc = has_ent(h, 3, 0);
        const song_rb_entry_t a = ent(h, 1, 0), b = ent(h, 2, 0), c = ent(h, 3, 0);
        HX_ASSERT(ha && hb && hc && a.slot < 0 && b.slot < 0 && c.slot < 0, "an entry still links");
        HX_ASSERT(a.row == b.row && b.row == c.row, "the copies are not in one row index");
        HX_ASSERT(a.len == 48 && a.loop == 1 && a.off == 0 && a.id == sr_get(h, 0).id,
                  "track 1's copy is not the region's span, looping from its top");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + a.row].length == 48 && I->tracks[1].clips[CLIP_HID0 + a.row].loop_start == 0,
                  "track 1's copy is not exactly 48 steps");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + a.row].step_iter[5] == 0, "the copy kept an Iter: not written out");
        HX_ASSERT(I->tracks[2].drum_clips[CLIP_HID0 + b.row], "the drum copy has no drum clip");
        HX_ASSERT(!held(I) && !song_jobs_busy(I), "rows still held after the edit");   /* internal: held rows */
    }
    take(h, 48, g_b, &g_bn, -1, NULL, NULL);
    same("made unique, played");
    /* the Session clip edited: the unique region no longer hears it */
    song_note(h, 1, 0, 2, 66);
    take(h, 48, g_b, &g_bn, -1, NULL, NULL);
    same("a Session edit after Make unique");
    song_note(h, 1, 0, 2, 66);                          /* (toggled back off) */
    /* made longer, it repeats what it held (every track type); made shorter
     * and longer again, the same */
    {
        hx_set_param(h, "song_clr", "-1 48 64");
        hx_set_param(h, "song_len", "0 96");
        take(h, 96, g_b, &g_bn, -1, NULL, NULL);
        repeats(g_a, g_an, g_b, g_bn, ST(48), "a unique region made twice as long");
        hx_set_param(h, "song_len", "0 8");
        hx_set_param(h, "song_len", "0 48");
        take(h, 48, g_b, &g_bn, -1, NULL, NULL);
        same("shortened, then as long again");
        link1(h, 48, 7, 2);
    }
    /* again: nothing to do, answered */
    {
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_unique", "0");
        hx_set_param(h, "song_unique", "200");          /* a gap */
        HX_ASSERT(song_dg(h).jseq == seq + 2 && song_dg(h).err == SONG_JOB_OK && !song_jobs_busy(I) && song_dg(h).jobs == 0,
                  "a unique region or a gap: not answered at once as a no-op");
    }

    /* ================= save / load ================= */
    {
        static char blob[SONG_BLOB_MAX];
        song_rb_entry_t was[4];
        int nc = 0;
        const int srn = n_regions(h);
        for (int t = 1; t <= 3; t++) was[t] = ent(h, t, 0);
        nc = I->tracks[1].clips[CLIP_HID0 + was[1].row].note_count;
        song_save_blob(I, blob);
        hx_destroy(h);                                 /* (one instance at a time: the pools are the process's) */
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        s = &I->song;   /* internal: the handle the labeled reads below use */
        HX_NO_LEAD(h);
        song_load_blob(I, blob);
        HX_ASSERT(n_regions(h) == srn, "regions lost");
        expect_sr(h, 0, 48, 1, "loaded: still unique");
        for (int t = 1; t <= 3; t++) {
            const song_rb_entry_t b = ent(h, t, 0);
            HX_ASSERT(has_ent(h, t, 0) && b.slot < 0 && b.row == was[t].row && b.off == was[t].off && b.loop == was[t].loop
                      && b.id == was[t].id, "a unique entry did not round-trip");
        }
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + ent(h, 1, 0).row].note_count == nc, "the copy's notes did not round-trip");
        take(h, 48, g_b, &g_bn, -1, NULL, NULL);
        same("loaded, played");
    }

    /* ================= Split ================= */
    /* a unique region: two unique ones, the notes where they were */
    {
        const uint32_t seq = song_dg(h).jseq;
        const int row0 = ent(h, 1, 0).row;
        hx_set_param(h, "song_split", "18");            /* off the beat: on the beat before (16) */
        wait_jobs(h);
        HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_OK, "the split did not answer once");
        expect_sr(h, 0, 16, 1, "first half");
        expect_sr(h, 16, 32, 1, "second half");
        hx_set_param(h, "song_undo_drop", "");          /* (an undo step keeps the rows it names) */
        HX_ASSERT(ent(h, 1, 0).row != row0 && ent(h, 1, 0).row == ent(h, 2, 0).row, "the first half is not its own copy, in one row index");
        HX_ASSERT(ent(h, 1, 16).row == ent(h, 2, 16).row && ent(h, 1, 16).row != row0, "the second half is not in one new row index");
        HX_ASSERT(!((song_track_rows(s, 1) >> row0) & 1u) && I->tracks[1].clips[CLIP_HID0 + row0].note_count == 0,   /* internal: a track's rows (song_track_rows: undo-kept and composite rows too) have no read-back */
                  "the whole region's old copy was not let go");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + ent(h, 1, 0).row].length == 16 && I->tracks[1].clips[CLIP_HID0 + ent(h, 1, 16).row].length == 32,
                  "the halves' copies are not their own spans");
        HX_ASSERT(n_unique(h) == 2, "unique regions");
        take(h, 48, g_b, &g_bn, -1, NULL, NULL);
        same("a unique region split");
    }
    /* at an edge: nothing, answered */
    {
        const uint32_t seq = song_dg(h).jseq, rev = song_dg(h).rev;
        hx_set_param(h, "song_split", "16");
        hx_set_param(h, "song_split", "0");
        hx_set_param(h, "song_split", "2");             /* rounds down to the region's start */
        HX_ASSERT(song_dg(h).jseq == seq + 3 && song_dg(h).rev == rev && n_regions(h) == 3, "a split at an edge did something");
    }
    /* the halves made longer repeat only their own: the second ... */
    {
        on_t a2[2048]; int a2n = 0;
        for (int i = 0; i < g_an; i++) if (g_a[i].tick >= ST(16)) { a2[a2n] = g_a[i]; a2[a2n].tick += ST(48 - 16); a2n++; }
        hx_set_param(h, "song_clr", "-1 48 64");
        hx_set_param(h, "song_len", "16 64");           /* [16,80): its 32 steps twice */
        take(h, 80, g_b, &g_bn, -1, NULL, NULL);
        qsort(g_b, (size_t)g_bn, sizeof g_b[0], on_cmp);
        int j = 0;
        for (int i = 0; i < g_bn; i++) if (g_b[i].tick >= ST(48)) {
            HX_ASSERT(j < a2n && g_b[i].tick == a2[j].tick && g_b[i].note == a2[j].note, "the second half, made longer, did not repeat its own notes");
            j++;
        }
        HX_ASSERT(j == a2n && a2n > 0, "the second half, made longer: a different count");
        /* ... and the first, alone: its 16 steps three times */
        hx_set_param(h, "song_clr", "-1 16 80");
        hx_set_param(h, "song_len", "0 48");
        take(h, 48, g_b, &g_bn, -1, NULL, NULL);
        qsort(g_b, (size_t)g_bn, sizeof g_b[0], on_cmp);
        int n16 = 0;
        for (int i = 0; i < g_an; i++) n16 += g_a[i].tick < ST(16);
        HX_ASSERT(g_bn == 3 * n16, "the first half, made longer, did not repeat its own 16 steps");
        for (int i = 0; i < g_bn; i++)
            HX_ASSERT(g_b[i].tick == g_a[i % n16].tick + ST(16) * (uint32_t)(i / n16) && g_b[i].note == g_a[i % n16].note,
                      "the first half, made longer, played other notes");
    }
    /* save / load: the halves' offsets and rows, a row index diverged */
    {
        static char blob[SONG_BLOB_MAX];
        hx_set_param(h, "song_clear", "");
        hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 48");
        link1(h, 48, 7, 2);
        take(h, 48, g_a, &g_an, -1, NULL, NULL);
        hx_set_param(h, "song_split", "20");            /* two linked halves */
        wait_jobs(h);
        hx_set_param(h, "song_unique", "20");           /* the second half unique */
        wait_jobs(h);
        hx_set_param(h, "song_unique", "0");            /* the first half unique too */
        wait_jobs(h);
        link1(h, 0, 1, 1);                               /* track 1 replaced: its own row index now */
        wait_jobs(h);
        HX_ASSERT(ent(h, 1, 0).row != ent(h, 2, 0).row, "setup: a diverged row index");
        take(h, 48, g_a, &g_an, -1, NULL, NULL);
        song_rb_entry_t was[8][2];
        for (int t = 1; t <= 3; t++) { was[t][0] = ent(h, t, 0); was[t][1] = ent(h, t, 20); }
        song_save_blob(I, blob);
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        s = &I->song;   /* internal: the handle the labeled reads below use */
        HX_NO_LEAD(h);
        song_load_blob(I, blob);
        for (int t = 1; t <= 3; t++)
            for (int x = 0; x < 2; x++) {
                const song_rb_entry_t b = ent(h, t, x ? 20 : 0);
                HX_ASSERT(has_ent(h, t, x ? 20 : 0) && b.row == was[t][x].row && b.off == was[t][x].off && b.loop == was[t][x].loop && b.len == was[t][x].len
                          && b.slot < 0, "a split half or a diverged row did not round-trip");
            }
        take(h, 48, g_b, &g_bn, -1, NULL, NULL);
        same("split halves and a diverged row, loaded");
    }
    /* a linked region: both halves linked (Josh, 2026-12-03), the second
     * entered where it was in the clip; no copy, no row */
    hx_set_param(h, "song_clear", "");
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 48");
    link1(h, 48, 7, 2);
    take(h, 48, g_a, &g_an, -1, NULL, NULL);
    hx_set_param(h, "song_split", "12");                 /* inside the clip's second pass */
    wait_jobs(h);
    expect_sr(h, 0, 12, 0, "first half stays linked");
    expect_sr(h, 12, 36, 0, "second half linked");
    HX_ASSERT(ent(h, 1, 0).slot >= 0 && ent(h, 1, 12).slot >= 0 && ent(h, 1, 12).off == ent(h, 1, 0).off + 12
              && ent(h, 1, 12).slot == ent(h, 1, 0).slot, "the second half does not link the same slot, its phase carried on");
    HX_ASSERT(!held(I) && song_track_rows(s, 1) == 0, "a linked split took a row");   /* internal: held rows, a track's rows (no read-back) */
    take(h, 48, g_b, &g_bn, -1, NULL, NULL);
    same("a linked region split");

    /* ================= Make unique only with the transport stopped; Split while the song plays ================= */
    hx_set_param(h, "song_clear", "");
    I->tracks[1].clips[0].program = 5;
    I->tracks[3].clips[0].program = 9;
    /* a SEQ ARP track and an Audio track in the region too */
    song_note(h, 5, 0, 0, 48);
    song_note(h, 5, 0, 1, 55);
    for (int i = 0; i < I->tracks[5].clips[0].note_count; i++) I->tracks[5].clips[0].notes[i].gate = ST(15);
    hx_set_param(h, "t5_c0_pfx_set", "seq_arp_style 1");
    hx_set_param(h, "t6_convert_to_audio", "1");
    snprintf(I->au_store[6][0].name, sizeof I->au_store[6][0].name, "%s", "beat.wav");
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 48");
    link1(h, 48, 7, 2);
    take(h, 48, g_a, &g_an, -1, NULL, NULL);
    const int pc0 = g_pc;
    HX_ASSERT(pc0 >= 2, "control: the linked run sends its programs");
    {   /* made unique stopped: the same notes, the same programs */
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_unique", "0");
        wait_jobs(h);
        HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_OK, "made unique, stopped");
        expect_sr(h, 0, 48, 1, "made unique, stopped");
        HX_ASSERT(sr_get(h, 0).tracks & 0x60, "setup: the arp and Audio tracks are in it");
        take(h, 48, g_b, &g_bn, -1, NULL, NULL);
        same("made unique: as it played linked");
        char m[96];
        snprintf(m, sizeof m, "programs sent: %d, linked %d", g_pc, pc0);
        HX_ASSERT(g_pc == pc0, m);
    }
    /* Josh, 2026-11-30: asked for while the transport runs, refused at once
     * (PLAYING); the transport started while its copies are built (a clock
     * from outside), refused at the swap — nothing changed, nothing held;
     * stopped again, it is made unique */
    for (int v = 0; v < 2; v++) {
        hx_set_param(h, "song_clear", "");
        link1(h, 0, 1, 0); link1(h, 0, 2, 0); link1(h, 0, 3, 0);
        hx_set_param(h, "song_len", "0 48");
        link1(h, 48, 7, 2);
        const uint32_t seq = song_dg(h).jseq;
        if (!v) {
            song_play_from(h, 0);
            song_run_to(h, ST(10));
            HX_ASSERT(I->playing, "setup: playing");
            hx_set_param(h, "song_unique", "0");
            HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_PLAYING && !song_jobs_busy(I) && !held(I)   /* internal: held rows */
                      && song_dg(h).jobs == 0, "Make unique asked while playing: refused at once, nothing built");
        } else {
            hx_set_param(h, "song_unique", "0");
            HX_ASSERT(s->uq.op == SONG_UQ_MAKE, "setup: its copies being built");   /* internal: which edit is under way */
            song_play_from(h, 0);                        /* (as an outside start would) */
        }
        wait_jobs(h);
        char m[120];
        snprintf(m, sizeof m, "Make unique %s: answered %u times, %d (want PLAYING)",
                 v ? "started while it was built" : "asked while playing", song_dg(h).jseq - seq, song_dg(h).err);
        HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_PLAYING, m);
        expect_sr(h, 0, 48, 0, "...still linked");
        HX_ASSERT(!held(I) && !song_jobs_busy(I) && !s->promised && I->tracks[1].active_clip == 0, "...nothing held, track 1 on its Session clip");   /* internal: held rows, the promised flag */
        hx_set_param(h, "transport", "stop");
        for (int i = 0; i < 64; i++) hx_render(h, 1);
        hx_set_param(h, "song_unique", "0");
        wait_jobs(h);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "stopped, it is made unique");
        expect_sr(h, 0, 48, 1, "stopped, made unique");
    }
    /* split while playing over the second half: the same notes */
    take(h, 48, g_a, &g_an, -1, NULL, NULL);
    take(h, 48, g_b, &g_bn, 9, "song_split", "8");
    same("a split behind the playhead, playing");
    expect_sr(h, 8, 40, 1, "split while playing");
    I->tracks[1].clips[0].program = -1;
    I->tracks[3].clips[0].program = -1;

    /* ================= a region changed while its copies were built ================= */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);
    {
        hx_set_param(h, "song_unique", "0");
        hx_set_param(h, "song_len", "0 32");             /* before any copy is built */
        wait_jobs(h);
        HX_ASSERT(song_dg(h).err == SONG_JOB_MOVED, "a region that changed was made unique anyway");
        expect_sr(h, 0, 32, 0, "still linked");
        HX_ASSERT(!held(I) && !(song_track_rows(s, 1)), "rows left held or used");   /* internal: held rows, a track's rows (no read-back) */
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
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_ins", "-1 16 8");
        wait_jobs(h);
        HX_ASSERT(song_dg(h).jseq == seq + 1, "the insert's split copies answered again (a second answer reaches the next edit)");
        expect_sr(h, 0, 16, 1, "the insert's first half");
        expect_sr(h, 24, 16, 1, "the insert's second half: unique");
        HX_ASSERT(ent(h, 1, 24).row == ent(h, 2, 24).row && ent(h, 2, 24).row == ent(h, 3, 24).row,
                  "the second half's copies are not in one row index");
    }

    /* ================= Insert, remove, clear, paste into a unique region: its parts their own ================= */
    {
        const uint32_t seq0 = song_dg(h).jseq;
        make_u(h);
        const uint32_t seq = song_dg(h).jseq;
        (void)seq0;
        hx_set_param(h, "song_ins", "-1 16 8");
        HX_ASSERT(song_dg(h).jseq == seq && s->uq.op == SONG_UQ_EDIT, "an insert into a unique region did not wait for its parts");   /* internal: which edit is under way */
        wait_jobs(h);
        HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_OK, "the insert did not answer once");
        expect_sr(h, 0, 16, 1, "the insert's first part");
        expect_sr(h, 24, 32, 1, "the insert's second part");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + ent(h, 1, 0).row].length == 16
                  && I->tracks[1].clips[CLIP_HID0 + ent(h, 1, 24).row].length == 32, "the parts' copies are not their own spans");
        HX_ASSERT(ent(h, 1, 24).row == ent(h, 3, 24).row && ent(h, 1, 0).row == ent(h, 3, 0).row, "a part's copies are not in one row index");
        HX_ASSERT(!held(I), "rows left held");   /* internal: held rows */
        { const seg_t sg[] = { { 0, 16, 0 }, { 16, 48, 24 } }; expect_map(h, sg, 2, 56, "an insert inside a unique region"); }
        hx_set_param(h, "song_len", "24 64");            /* the second part, longer: its own 32 twice */
        { const seg_t sg[] = { { 0, 16, 0 }, { 16, 48, 24 }, { 16, 48, 56 } }; expect_map(h, sg, 3, 88, "the insert's second part made longer"); }
        hx_set_param(h, "song_len", "0 32");             /* the first part, longer: its own 16 twice (up to the second) */
        hx_set_param(h, "song_len", "0 24");
        { const seg_t sg[] = { { 0, 16, 0 }, { 0, 8, 16 } }; expect_map(h, sg, 2, 24, "the insert's first part made longer"); }
    }
    {   /* playing in its first part when an insert cuts it: on its own copy at once */
        int checked = 0;
        for (int tryk = 0; tryk < 12 && !checked; tryk++) {
            make_u(h);
            song_play_from(h, 0);
            song_run_to(h, ST(3) + (uint32_t)tryk * 5);
            hx_set_param(h, "song_ins", "-1 16 8");
            for (int k = 0; k < 8000 && song_jobs_busy(I); k++) {
                const uint32_t before = song_now(h), step = before / TICKS_PER_STEP;
                hx_render(h, 1);
                /* (no step began in the block: the song's own step would place it anyway) */
                if (!song_jobs_busy(I) && before % TICKS_PER_STEP && song_now(h) / TICKS_PER_STEP == step) {
                    HX_ASSERT(I->tracks[1].active_clip == CLIP_HID0 + ent(h, 1, 0).row && s->cur_row[1] == ent(h, 1, 0).row   /* internal: the row the song plays a track on, and its replace flags */
                              && !(s->replace & 2u), "playing in the cut region's first part: not on its copy at once");   /* internal: the replace flags */
                    checked = 1;
                }
                if (song_jobs_busy(I) && k > 200) usleep(200);
            }
            hx_set_param(h, "transport", "stop");
            for (int i = 0; i < 64; i++) hx_render(h, 1);
        }
        HX_ASSERT(checked, "setup: never saw the swap inside a step");
    }
    {   /* a remove across it: the parts meet */
        make_u(h);
        hx_set_param(h, "song_rm", "-1 16 8");
        wait_jobs(h);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "the remove");
        expect_sr(h, 0, 16, 1, "the remove's first part");
        expect_sr(h, 16, 24, 1, "the remove's second part");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + ent(h, 1, 16).row].length == 24, "the remove's second part is not its own span");
        { const seg_t sg[] = { { 0, 16, 0 }, { 24, 48, 16 } }; expect_map(h, sg, 2, 40, "a remove inside a unique region"); }
        hx_set_param(h, "song_len", "16 48");
        { const seg_t sg[] = { { 0, 16, 0 }, { 24, 48, 16 }, { 24, 48, 40 } }; expect_map(h, sg, 3, 64, "the remove's second part made longer"); }
    }
    {   /* a clear over its head: what is left is its own */
        make_u(h);
        hx_set_param(h, "song_clr", "-1 0 16");
        wait_jobs(h);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && sr_at(h, 0) < 0, "the clear");
        expect_sr(h, 16, 32, 1, "what the clear left");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + ent(h, 1, 16).row].length == 32 && ent(h, 1, 16).off == 0, "what the clear left is not its own span");
        hx_set_param(h, "song_len", "16 64");
        { const seg_t sg[] = { { 16, 48, 16 }, { 16, 48, 48 } }; expect_map(h, sg, 2, 80, "what the clear left, made longer"); }
    }
    {   /* pastes: an Overwrite across it, an Extend inside it (a linked region of track 4) */
        make_u(h);
        link1(h, 96, 4, 1);                              /* A [96,112): note 72 */
        hx_set_param(h, "song_paste", "96 16 0 0");      /* over [16,32) */
        wait_jobs(h);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "the overwrite");
        expect_sr(h, 0, 16, 1, "the overwrite's first part");
        expect_sr(h, 16, 16, 0, "the paste");
        expect_sr(h, 32, 16, 1, "the overwrite's second part");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + ent(h, 1, 32).row].length == 16, "the overwrite's second part is not its own span");
        { const seg_t sg[] = { { 0, 16, 0 }, { 32, 48, 32 } }; expect_map(h, sg, 2, 48, "an Overwrite across a unique region"); }
        make_u(h);
        link1(h, 96, 4, 1);
        hx_set_param(h, "song_paste", "96 16 1 1");      /* Extend at 16, the source cut */
        wait_jobs(h);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "the extend");
        expect_sr(h, 0, 16, 1, "the extend's first part");
        expect_sr(h, 16, 16, 0, "the cut paste");
        expect_sr(h, 32, 32, 1, "the extend's second part");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + ent(h, 1, 32).row].length == 32 && !held(I), "the extend's second part is not its own span");   /* internal: held rows */
        { const seg_t sg[] = { { 0, 16, 0 }, { 16, 48, 32 } }; expect_map(h, sg, 2, 64, "an Extend inside a unique region"); }
    }

    /* ================= paste ================= */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);                                   /* A [0,8) */
    link1(h, 32, 1, 1);                                  /* B [32,48) */
    expect_sr(h, 0, 8, 0, "setup A");
    expect_sr(h, 32, 16, 0, "setup B");
    {   /* into an empty stretch */
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_paste", "0 64 0 0");
        HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_OK, "a linked paste did not answer at once");
        expect_sr(h, 64, 8, 0, "pasted");
        HX_ASSERT(has_ent(h, 1, 64) && ent(h, 1, 64).slot == 0 && ent(h, 1, 64).id != ent(h, 1, 0).id, "the paste does not link the same slot");
        expect_sr(h, 0, 8, 0, "the source stayed");
    }
    /* Overwrite partway into B: B cut */
    hx_set_param(h, "song_paste", "0 44 0 0");
    expect_sr(h, 32, 12, 0, "B cut to where the paste lands");
    expect_sr(h, 44, 8, 0, "pasted over B's end");
    expect_sr(h, 64, 8, 0, "the region after untouched");
    /* Overwrite inside B: split around it, its second part carrying its phase */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);                                   /* A [0,8) */
    link1(h, 32, 1, 1);                                  /* B [32,48) */
    hx_set_param(h, "song_paste", "0 37 0 0");           /* off the beat: on the beat before */
    expect_sr(h, 32, 4, 0, "B's first part");
    expect_sr(h, 36, 8, 0, "pasted inside B");
    expect_sr(h, 44, 4, 0, "B's second part, a region of its own");
    HX_ASSERT(ent(h, 1, 44).slot == 1 && ent(h, 1, 44).off == 12, "B's second part lost its phase");
    /* onto its own source: overwritten by itself, nothing else moves */
    hx_set_param(h, "song_paste", "36 36 0 0");
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "a paste onto itself refused");
    expect_sr(h, 36, 8, 0, "pasted onto itself");
    expect_sr(h, 32, 4, 0, "B's first part untouched");
    expect_sr(h, 44, 4, 0, "B's second part untouched");
    /* into its own source (overwrite from its middle): the source cut where the paste lands */
    hx_set_param(h, "song_paste", "36 40 0 0");
    expect_sr(h, 36, 4, 0, "the source cut short");
    expect_sr(h, 40, 8, 0, "pasted into its own source");
    HX_ASSERT(ent(h, 1, 40).slot == 0 && ent(h, 1, 40).off == 0, "the paste is not the whole source");
    /* a cut onto itself: nothing moves */
    {
        const int n = n_regions(h);
        hx_set_param(h, "song_paste", "40 40 0 1");
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && n_regions(h) == n, "a cut onto itself changed the song");
        expect_sr(h, 40, 8, 0, "a cut onto itself stays");
    }
    /* Extend: everything from the paste point moves right; a region it lands in splits */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);                                   /* A [0,8) */
    link1(h, 32, 1, 1);                                  /* B [32,48) */
    link1(h, 64, 4, 1);                                  /* C [64,80) */
    hx_set_param(h, "song_paste", "0 36 1 0");
    expect_sr(h, 32, 4, 0, "B before the paste");
    expect_sr(h, 36, 8, 0, "pasted");
    expect_sr(h, 44, 12, 0, "B's rest after it");
    expect_sr(h, 72, 16, 0, "C moved by the paste's length");
    HX_ASSERT(ent(h, 1, 44).off == 4, "B's rest lost its phase");
    /* cut: the source goes, its gap left */
    hx_set_param(h, "song_paste", "72 100 0 1");
    HX_ASSERT(sr_at(h, 72) < 0 && !has_ent(h, 4, 72), "the cut source stayed");
    expect_sr(h, 100, 16, 0, "the cut region landed");
    HX_ASSERT(has_ent(h, 4, 100) && ent(h, 4, 100).slot == 1, "it does not link what it linked");
    /* past the end: refused, nothing changed */
    {
        const uint32_t rev = song_dg(h).rev;
        key(h, "song_paste", "0 %d 0 0", (int)SONG_MAX_STEPS - 4, 0, 0, 0);
        HX_ASSERT(song_dg(h).err == SONG_JOB_BARS && song_dg(h).rev == rev, "a paste past the end");
        hx_set_param(h, "song_paste", "5 120 0 0");      /* not a region's start */
        HX_ASSERT(song_dg(h).err == SONG_JOB_MOVED && song_dg(h).rev == rev, "a paste of no region");
    }
    /* a unique region pastes as a new one, copies of its own */
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    expect_sr(h, 0, 8, 1, "A unique");
    {
        const int rowA = ent(h, 1, 0).row, u0 = n_unique(h);
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_paste", "0 128 0 0");
        wait_jobs(h);
        HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_OK, "a unique paste did not answer once");
        expect_sr(h, 128, 8, 1, "a unique paste");
        HX_ASSERT(ent(h, 1, 128).row != rowA && n_unique(h) == u0 + 1, "the paste shares the source's copy");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + ent(h, 1, 128).row].note_count == I->tracks[1].clips[CLIP_HID0 + rowA].note_count,
                  "the paste's copy is not the source's");
        /* ...and cut: its rows move with it */
        const int rowP = ent(h, 1, 128).row;
        hx_set_param(h, "song_paste", "128 144 0 1");
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && sr_at(h, 128) < 0, "the cut unique region stayed");
        expect_sr(h, 144, 8, 1, "the cut unique region landed");
        HX_ASSERT(ent(h, 1, 144).row == rowP && !held(I), "a cut unique region did not move its row");   /* internal: held rows */
    }

    /* ================= a clip assigned into a unique region ================= */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);
    hx_set_param(h, "song_len", "0 32");
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    {
        const int row = ent(h, 1, 0).row;
        const uint32_t seq = song_dg(h).jseq;
        link1(h, 0, 4, 1);                               /* track 4, slot 1: a copy */
        wait_jobs(h);
        HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_OK, "the assign did not answer once");
        expect_sr(h, 0, 32, 1, "the region stays unique");
        HX_ASSERT(has_ent(h, 4, 0) && ent(h, 4, 0).slot < 0 && ent(h, 4, 0).row == row && ent(h, 4, 0).len == 32,
                  "track 4 did not get a copy in the region's row");
        HX_ASSERT(sr_get(h, 0).tracks == 0x12, "tracks");
        /* it loops to fill: slot 1 (16 steps) twice */
        take(h, 32, g_b, &g_bn, -1, NULL, NULL);
        int n72 = 0;
        for (int i = 0; i < g_bn; i++) n72 += g_b[i].note == 72;
        HX_ASSERT(n72 == 2, "the copy did not loop to fill the region");
        /* track 1 replaced: a copy of slot 1, in another row while the old one goes */
        link1(h, 0, 1, 1);
        wait_jobs(h);
        hx_set_param(h, "song_undo_drop", "");          /* (an undo step keeps the rows it names) */
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && ent(h, 1, 0).row != row && !((song_track_rows(s, 1) >> row) & 1u),   /* internal: a track's rows (song_track_rows: undo-kept and composite rows too) have no read-back */
                  "track 1's copy was not replaced, or its old row kept");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + row].note_count == 0 && !((s->hold[1] >> row) & 1u),   /* internal: rows held for a build have no read-back */
                  "the replaced copy's row was not let go");
        take(h, 32, g_b, &g_bn, -1, NULL, NULL);
        int n70 = 0, n60 = 0;
        for (int i = 0; i < g_bn; i++) { n70 += g_b[i].note == 70; n60 += g_b[i].note == 60; }
        HX_ASSERT(n70 == 2 && n60 == 0, "track 1 does not play its new copy");
        /* a scene into it: every track with a clip there */
        hx_set_param(h, "song_link_row", "0 1"); hx_set_param(h, "song_link_done", "");
        wait_jobs(h);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && (sr_get(h, 0).flags & SONG_SR_UNIQUE), "a scene into a unique region");
    }

    /* ================= an Audio track: a looping copy of the clip ================= */
    hx_set_param(h, "song_clear", "");
    hx_set_param(h, "t6_convert_to_audio", "1");
    HX_ASSERT(I->tracks[6].pad_mode == PAD_MODE_AUDIO, "setup: an Audio track");
    snprintf(I->au_store[6][0].name, sizeof I->au_store[6][0].name, "%s", "beat.wav");
    link1(h, 0, 6, 0);
    hx_set_param(h, "song_len", "0 64");
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "an Audio track's Make unique");
    {
        const song_rb_entry_t r = ent(h, 6, 0);
        HX_ASSERT(has_ent(h, 6, 0) && r.slot < 0 && r.loop == 1 && r.off == 0, "the Audio copy does not loop");
        HX_ASSERT(!strcmp(I->au_store[6][CLIP_HID0 + r.row].name, "beat.wav"), "the Audio copy has not the clip's sample");
    }

    /* ================= SONG_UQ_MAX (62) unique regions, then SONG FULL ================= */
    hx_set_param(h, "song_clear", "");
    for (int k = 0; k < SONG_UQ_MAX; k++) {
        link1(h, k * 16, k & 1 ? 4 : 1, k & 1 ? 1 : 0);   /* (two tracks: a track's store holds 64 regions) */
        key(h, "song_unique", "%d", k * 16, 0, 0, 0);
        wait_jobs(h);
        if (song_dg(h).err) { char m[64]; snprintf(m, sizeof m, "unique region %d refused (%d)", k, song_dg(h).err); HX_ASSERT(0, m); }
    }
    HX_ASSERT(n_unique(h) == SONG_UQ_MAX, "setup: SONG_UQ_MAX unique regions");
    link1(h, 64 * 16, 3, 0);
    {
        const uint32_t rev = song_dg(h).rev;
        key(h, "song_unique", "%d", 64 * 16, 0, 0, 0);
        { char m[128]; snprintf(m, sizeof m, "the 65th was not refused whole: err %d rev %d op %d held %llx", song_dg(h).err,
                                song_dg(h).rev != rev, song_jobs_busy(I), (unsigned long long)held(I));   /* internal: held rows */
          HX_ASSERT(song_dg(h).err == SONG_JOB_UFULL && song_dg(h).rev == rev && !song_jobs_busy(I) && !held(I), m); }   /* internal: held rows */
        expect_sr(h, 64 * 16, 6, 0, "it stays linked");
        hx_set_param(h, "song_split", "4");
        HX_ASSERT(song_dg(h).err == SONG_JOB_UFULL && song_dg(h).rev == rev, "a split past 64");
        hx_set_param(h, "song_paste", "0 1100 0 0");
        HX_ASSERT(song_dg(h).err == SONG_JOB_UFULL && song_dg(h).rev == rev, "a unique paste past 64");
        hx_set_param(h, "song_ins", "-1 4 4");
        HX_ASSERT(song_dg(h).err == SONG_JOB_UFULL && song_dg(h).rev == rev, "an insert splitting a unique region past 64");
        hx_set_param(h, "song_paste", "1024 1100 0 0");   /* a linked one still pastes */
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "a linked paste refused at 64 unique");
    }

    /* ================= a coarse clip on a span its step does not divide ================= */
    hx_set_param(h, "song_clear", "");
    song_note(h, 4, 2, 0, 50);
    song_note(h, 4, 2, 1, 52);
    I->tracks[4].clips[2].ticks_per_step = 96;           /* quarter-note steps */
    song_note(h, 4, 2, 2, 51);
    song_note(h, 4, 2, 3, 49);                           /* no ratchet: its Len written in */
    I->tracks[4].clips[2].length = 4;
    for (int i = 0; i < I->tracks[4].clips[2].note_count; i++)    /* (a gate of its own Len overrides) */
        if (I->tracks[4].clips[2].notes[i].pitch == 49) I->tracks[4].clips[2].notes[i].gate = 30;
    I->tracks[4].clips[2].pfx_params.quantize = 50;
    /* ratchets of 2, 4 and 3 on those steps, and Len 3/4 of a step: carried
     * through the finer step the copy is written at, hit for hit, note-off
     * for note-off */
    I->tracks[4].clips[2].step_ratchet[0] = 2;
    I->tracks[4].clips[2].step_ratchet[1] = 4;
    I->tracks[4].clips[2].step_ratchet[2] = 3;
    I->tracks[4].clips[2].pfx_params.note_length_mode = 3;
    g_offs = 1;
    link1(h, 0, 4, 2);
    hx_set_param(h, "song_len", "0 14");                /* 14 steps: not a whole number of its steps */
    link1(h, 32, 7, 2);
    take(h, 32, g_a, &g_an, -1, NULL, NULL);
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "the coarse Make unique");
    {
        const clip_t *c = &I->tracks[4].clips[CLIP_HID0 + ent(h, 4, 0).row];
        HX_ASSERT((uint32_t)c->length * c->ticks_per_step == ST(14) && c->pfx_params.quantize == 0,
                  "the coarse copy is not exactly its span (a finer step, quantize in the positions)");
    }
    take(h, 32, g_b, &g_bn, -1, NULL, NULL);
    same("a coarse clip made unique");
    {
        int r = 0;
        for (int i = 0; i < g_an; i++) r += g_a[i].note == 51;
        HX_ASSERT(r == 3, "setup: the ratchet of 3 plays three hits");
        r = 0;
        for (int i = 0; i < g_an; i++) r += g_a[i].note == 49 + 128;
        HX_ASSERT(r == 1, "setup: the plain note's note-off is in the take");
    }
    g_offs = 0;
    take(h, 32, g_a, &g_an, -1, NULL, NULL);            /* (the note-ons alone, for the repeat) */
    hx_set_param(h, "song_clr", "-1 32 48");
    hx_set_param(h, "song_len", "0 28");
    take(h, 28, g_b, &g_bn, -1, NULL, NULL);
    {
        int n10 = 0;
        for (int i = 0; i < g_an; i++) n10 += g_a[i].tick < ST(14);
        on_t a10[64];
        for (int i = 0; i < n10; i++) a10[i] = g_a[i];
        repeats(a10, n10, g_b, g_bn, ST(14), "the coarse copy made twice as long");
    }
    /* a GATE play effect: the ratchet of 4, carried as ratchets of 2 on the
     * finer steps, keeps its hits' own length (a ratchet's ignores GATE) */
    {
        hx_set_param(h, "song_clear", "");
        I->tracks[4].clips[2].pfx_params.gate_time = 50;
        g_offs = 1;
        link1(h, 0, 4, 2);
        hx_set_param(h, "song_len", "0 14");
        link1(h, 32, 7, 2);
        take(h, 32, g_a, &g_an, -1, NULL, NULL);
        hx_set_param(h, "song_unique", "0");
        wait_jobs(h);
        take(h, 32, g_b, &g_bn, -1, NULL, NULL);
        int na = 0, nb = 0;
        for (int i = 0; i < g_an; i++) if ((g_a[i].note & 127) == 52) g_a[na++] = g_a[i];
        for (int i = 0; i < g_bn; i++) if ((g_b[i].note & 127) == 52) g_b[nb++] = g_b[i];
        g_an = na; g_bn = nb;
        same("a ratchet of 4 at a finer step, under GATE 50");
        {
            int short_off = 0;      /* control: GATE reaches the clip (a plain note's off comes early) */
            for (int i = 0; i < g_an; i++) short_off += g_a[i].note == 52 + 128;
            HX_ASSERT(short_off == 4, "setup: the ratchet's hits");
        }
        I->tracks[4].clips[2].pfx_params.gate_time = 100;
        g_offs = 0;
    }


    /* ================= a split off a coarse step (half-note clip and lane, cut on a beat) ================= */
    hx_set_param(h, "song_clear", "");
    I->tracks[4].clips[3].ticks_per_step = 192;
    song_note(h, 4, 3, 0, 53);
    song_note(h, 4, 3, 1, 54);
    I->tracks[4].clips[3].length = 2;
    hx_set_param(h, "t2_l6_note_add", "0 100 6");
    hx_set_param(h, "t2_l6_note_add", "192 100 6");
    {
        clip_t *lc = &dl_rt(I->tracks[2].drum_clips[0], 6)->clip;
        lc->ticks_per_step = 192; lc->length = 2;
        lc->step_ratchet[0] = 4;                         /* hits 48 apart: carried through the finer copy */
        lc->step_ratchet[1] = 3;
    }
    I->tracks[4].clips[3].step_ratchet[1] = 2;
    link1(h, 0, 4, 3);
    link1(h, 0, 2, 0);
    hx_set_param(h, "song_len", "0 32");
    link1(h, 32, 7, 2);
    take(h, 32, g_a, &g_an, -1, NULL, NULL);
    hx_set_param(h, "song_split", "4");                  /* a beat: half a step of the clip (two linked halves) */
    wait_jobs(h);
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "the coarse split");
    hx_set_param(h, "song_unique", "4");                 /* the second half a copy, entered there */
    wait_jobs(h);
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "the coarse second half made unique");
    expect_sr(h, 4, 28, 1, "the coarse second half");
    HX_ASSERT(ent(h, 4, 4).off == 0 && ent(h, 2, 4).off == 0, "a coarse half does not start at its copy's top");
    take(h, 32, g_b, &g_bn, -1, NULL, NULL);
    same("a split off a coarse step");

    /* ================= no row for a copy: said so, not SONG FULL ================= */
    hx_set_param(h, "song_clear", "");
    for (int k = 0; k < SONG_UQ_MAX; k++) {
        link1(h, k * 16, 1, 0);
        key(h, "song_unique", "%d", k * 16, 0, 0, 0);
        wait_jobs(h);
        HX_ASSERT(!song_dg(h).err, "setup: SONG_UQ_MAX unique regions on one track");
    }
    {
        const uint32_t rev = song_dg(h).rev;
        link1(h, 0, 1, 1);                               /* a replace, every row of track 1 in use */
        /* (a replace takes another row index: past SONG_UQ_MAX it would take one
         * of the two a Combine needs) */
        HX_ASSERT(song_dg(h).err == SONG_JOB_UFULL && song_dg(h).rev == rev && !held(I), "a replace with no row to spare: not UFULL, or not refused whole");   /* internal: held rows */
    }

    hx_destroy(h);
    printf("PASS: unique regions: Make unique, Split, paste, assign, capacity, conversion, save / load\n");
    return 0;
}
