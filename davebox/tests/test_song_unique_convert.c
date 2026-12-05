/* tests/test_song_unique_convert.c — changing the type of a track that holds
 * copies in unique song regions: the conversion goes through those copies as
 * through its other clips (melodic <-> drum keeps the notes; to or from Audio
 * empties them), the regions stay unique, the other tracks and linked regions
 * are untouched; no row is leaked or let go twice, no lane block is freed
 * twice, nothing hangs when it happens while the song plays; it saves and
 * loads; and a copy still being built for the track ends the edit (MOVED). */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static void wait_jobs(hx_t *h) {
    /* (an Audio track's copy waits for its sample's load: the loader thread, given time) */
    HX_ASSERT(song_jobs_wait_n(h, 8000, 0) >= 0, "the jobs never finished");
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
/* the song-wide region starting at `start` (its index in song_regions), or -1 */
static int sr_at(hx_t *h, uint32_t start, song_rb_region_t *w) {
    static song_rb_region_t l[SONG_RB_MAX];
    const int n = song_regions(h, l);
    for (int k = 0; k < n; k++) if (l[k].start == start) { if (w) *w = l[k]; return k; }
    return -1;
}
/* the region starting at `start` is unique (0 when there is none) */
static int sr_unique(hx_t *h, uint32_t start) {
    song_rb_region_t w;
    return sr_at(h, start, &w) >= 0 && (w.flags & SONG_SR_UNIQUE);
}
static int rg_at(hx_t *h, int t, uint32_t start) {
    return song_entry_at(h, t, start, NULL);
}
/* track t's entry starting at `start`: the hidden row its copy plays, -1 none */
static int ent_row(hx_t *h, int t, uint32_t start) {
    song_rb_entry_t e;
    return song_entry_at(h, t, start, &e) >= 0 ? e.row : -1;
}
/* ...the Session slot it links (-1: a copy), -2: no entry there */
static int ent_slot(hx_t *h, int t, uint32_t start) {
    song_rb_entry_t e;
    return song_entry_at(h, t, start, &e) >= 0 ? e.slot : -2;
}
static int n_unique(hx_t *h) {
    static song_rb_region_t l[SONG_RB_MAX];
    const int sn = song_regions(h, l);
    int n = 0;
    for (int k = 0; k < sn; k++) n += (l[k].flags & SONG_SR_UNIQUE) != 0;
    return n;
}
static void expect_sr(hx_t *h, uint32_t start, uint32_t len, int unique, const char *what) {
    char m[200];
    song_rb_region_t w;
    const int k = sr_at(h, start, &w);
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


static int notes_in(const clip_t *c) { int n = 0; for (int i = 0; i < c->note_count; i++) n += c->notes[i].active != 0; return n; }
static int drum_notes(seq8_instance_t *I, int t, int c) {
    int n = 0;
    const drum_clip_t *dc = I->tracks[t].drum_clips[c];
    if (!dc) return 0;
    for (int l = 0; l < DRUM_LANES; l++) if (dl_owned(dc, l)) n += notes_in(&dl_r(dc, l)->clip);
    return n;
}
/* every lane block on the free stack once: none let go twice */
static void free_stack_ok(seq8_instance_t *I, const char *what) {
    static const lane_blk_t *seen[4096];
    int n = 0;
    for (const lane_blk_t *b = I->lane_free; b; b = b->free_next) {
        for (int i = 0; i < n; i++) HX_ASSERT(seen[i] != b, what);
        HX_ASSERT(n < 4096, "free stack runs on");
        seen[n++] = b;
    }
}
static int on_of(const on_t *e, int n, int t_note_lo, int t_note_hi) {
    int k = 0;
    for (int i = 0; i < n; i++) k += e[i].note >= t_note_lo && e[i].note <= t_note_hi;
    return k;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_t *s = &I->song;   /* internal: the handle the labeled reads below use */
    HX_NO_LEAD(h);
    for (int st = 0; st < 16; st += 4) song_note(h, 1, 0, st, 60 + st);   /* track 1: 60 64 68 72 */
    song_note(h, 3, 0, 2, 90);                                            /* track 3: another track's copy */
    song_note(h, 3, 1, 0, 91);                                            /* track 3, slot 1: a linked region */
    song_note(h, 7, 2, 0, 40);

    /* U [0,32) unique on tracks 1 and 3; L [32,48) linked, track 3 slot 1 */
    link1(h, 0, 1, 0); link1(h, 0, 3, 0);
    hx_set_param(h, "song_len", "0 32");
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    link1(h, 32, 3, 1);
    link1(h, 48, 7, 2);
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK && sr_unique(h, 0), "setup: U unique");
    const int row1 = ent_row(h, 1, 0), row3 = ent_row(h, 3, 0);
    const int c1 = CLIP_HID0 + row1, c3 = CLIP_HID0 + row3;
    const int n1 = notes_in(&I->tracks[1].clips[c1]), n3 = notes_in(&I->tracks[3].clips[c3]);
    const uint64_t rows1 = song_track_rows(s, 1), rows3 = song_track_rows(s, 3);   /* internal: the rows a track holds (undo-kept and composite rows too) have no read-back */
    HX_ASSERT(n1 == 8 && n3 >= 1, "setup: the copies' notes");
    take(h, 48, g_a, &g_an, -1, NULL, NULL);
    const int on3 = on_of(g_a, g_an, 90, 91);

    /* ---- melodic -> drum: the copy's notes become lane hits ---- */
    hx_set_param(h, "t1_convert_to_drum", "1");
    conv_wait(h, 1);
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM, "melodic -> drum refused");
    HX_ASSERT(sr_unique(h, 0) && ent_row(h, 1, 0) == row1 && song_track_rows(s, 1) == rows1,   /* internal: a track's rows (song_track_rows) have no read-back */
              "the region or the track's row changed");
    HX_ASSERT(drum_notes(I, 1, c1) == n1, "the copy's notes did not become its lanes' hits");
    HX_ASSERT(notes_in(&I->tracks[3].clips[c3]) == n3 && song_track_rows(s, 3) == rows3, "another track's copy changed");   /* internal: a track's rows (song_track_rows) have no read-back */
    HX_ASSERT(ent_slot(h, 3, 32) == 1, "the linked region changed");
    take(h, 48, g_b, &g_bn, -1, NULL, NULL);
    HX_ASSERT(on_of(g_b, g_bn, 90, 91) == on3, "track 3 does not play as it did");
    HX_ASSERT(g_bn - on_of(g_b, g_bn, 90, 91) - on_of(g_b, g_bn, 40, 40) == n1, "the drum copy does not play its hits");
    free_stack_ok(I, "melodic -> drum: a lane block let go twice");

    /* ---- drum -> melodic: back to notes ---- */
    hx_set_param(h, "t1_convert_to_melodic", "1");
    conv_wait(h, 1);
    HX_ASSERT(I->tracks[1].pad_mode != PAD_MODE_DRUM && notes_in(&I->tracks[1].clips[c1]) == n1, "drum -> melodic: the copy's notes");
    HX_ASSERT(song_track_rows(s, 1) == rows1 && sr_unique(h, 0), "drum -> melodic: rows or region");   /* internal: a track's rows (song_track_rows) have no read-back */
    free_stack_ok(I, "drum -> melodic: a lane block let go twice");

    /* ---- melodic -> Audio: the copy emptied, the track silent there ---- */
    hx_set_param(h, "t1_convert_to_audio", "1");
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_AUDIO, "melodic -> audio refused");
    HX_ASSERT(notes_in(&I->tracks[1].clips[c1]) == 0 && song_track_rows(s, 1) == rows1 && ent_row(h, 1, 0) == row1,   /* internal: a track's rows (song_track_rows) have no read-back */
              "melodic -> audio: the copy was not emptied in place");
    HX_ASSERT(notes_in(&I->tracks[3].clips[c3]) == n3, "another track's copy changed");
    take(h, 48, g_b, &g_bn, -1, NULL, NULL);
    HX_ASSERT(on_of(g_b, g_bn, 60, 72) == 0 && on_of(g_b, g_bn, 90, 91) == on3, "the Audio track still plays notes, or track 3 changed");

    /* ---- Audio -> melodic: an Audio copy's sample let go as the track's own ---- */
    snprintf(I->au_store[1][0].name, sizeof I->au_store[1][0].name, "%s", "beat.wav");
    snprintf(I->au_store[1][c1].name, sizeof I->au_store[1][c1].name, "%s", "beat.wav");
    hx_set_param(h, "t1_convert_to_melodic", "1");
    HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_MELODIC_SCALE, "audio -> melodic refused");
    HX_ASSERT(!I->au_store[1][c1].name[0] && !I->au_store[1][c1].smp && !I->au_store[1][0].name[0],
              "the Audio copy's sample was not let go with the track's");
    HX_ASSERT(song_track_rows(s, 1) == rows1 && sr_unique(h, 0), "audio -> melodic: rows or region");   /* internal: a track's rows (song_track_rows) have no read-back */

    /* ---- save / load after the conversions ---- */
    {
        static char blob[SONG_BLOB_MAX];
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");       /* a Session note, and the copy back to notes */
        song_note(h, 1, c1, 0, 61);
        hx_set_param(h, "t1_convert_to_drum", "1");
        const int dn = drum_notes(I, 1, c1);
        HX_ASSERT(dn == 1, "setup: the converted copy's hit");
        song_save_blob(I, blob);
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        s = &I->song;   /* internal: the handle the labeled reads below use */
        HX_NO_LEAD(h);
        song_load_blob(I, blob);
        HX_ASSERT(I->tracks[1].pad_mode == PAD_MODE_DRUM && sr_unique(h, 0)
                  && ent_row(h, 1, 0) == row1 && drum_notes(I, 1, c1) == dn,
                  "a converted copy did not round-trip");
        HX_ASSERT(notes_in(&I->tracks[3].clips[c3]) == n3, "another track's copy did not round-trip");
    }

    /* ---- converted while the song plays over the copy: refused, said, nothing hangs ---- */
    {
        const char *to[4] = { 0, "t1_convert_to_audio", "t1_convert_to_conduct", "t1_pad_mode" };
        for (int q = 0; q < 4; q++) {
            const uint8_t pm = I->tracks[1].pad_mode;
            if (!q) to[0] = pm == PAD_MODE_DRUM ? "t1_convert_to_melodic" : "t1_convert_to_drum";
            take(h, 48, g_b, &g_bn, 10, to[q], q == 3 ? (pm == PAD_MODE_DRUM ? "0" : "1") : "1");   /* (take checks every note-on got its note-off) */
            char b[8]; hx_get_param(h, "t1_convert_ready", b, sizeof b);
            { char m[96]; snprintf(m, sizeof m, "converted while playing (%s): not refused, pad_mode %d -> %d, ready %s", to[q], pm, I->tracks[1].pad_mode, b);
              HX_ASSERT(I->tracks[1].pad_mode == pm && atoi(b) == -2, m); }
            free_stack_ok(I, "converted while playing: a lane block let go twice");
            HX_ASSERT(song_track_rows(s, 1) == rows1, "converted while playing: a row lost or added");   /* internal: a track's rows (song_track_rows) have no read-back */
        }
    }

    /* ---- a copy still being built for the track: the edit ends, MOVED ----
     * track 3 is converted (its copy built first, then track 7's): queued,
     * its copy under way, its copy built but not yet swapped in (convert_to,
     * pad_mode, a drum-lane write); and another track converted: no matter */
    for (int when = 0; when < 7; when++) {
        hx_set_param(h, "song_clear", "");
        if (!when) song_note(h, 7, 0, 0, 41);
        if (!notes_in(&I->tracks[3].clips[0])) song_note(h, 3, 0, 2, 90);   /* (a pad_mode flip kept no lanes) */
        link1(h, 0, 3, 0);
        link1(h, 0, 7, 0);
        hx_set_param(h, "song_len", "0 64");
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_unique", "0");
        /* (the build's stages — which tracks the edit wants, whose copy is
         * under way, built but not yet swapped in — are what this case holds
         * the edit at: only the job machinery says them) */
        { char m[64]; snprintf(m, sizeof m, "setup: tracks 3 and 7 (case %d: op %d want %x err %d)", when, s->uq.op, s->uq.want, song_dg(h).err); HX_ASSERT(s->uq.op && s->uq.want == 0x88, m); }   /* internal: the edit's wanted tracks */
        for (int k = 0; when == 1 && k < 200 && !(s->ur.busy && s->ur.t == 3); k++) hx_render(h, 1);   /* internal: a copy under way */
        HX_ASSERT(when != 1 || (s->ur.busy && s->ur.t == 3), "setup: track 3's copy under way");   /* internal: a copy under way */
        for (int k = 0; when >= 2 && k < 400 && s->uq.done[3] < s->uq.need[3]; k++) hx_render(h, 1);   /* internal: a copy built, not swapped in */
        HX_ASSERT(when < 2 || (s->uq.op && s->uq.done[3] == s->uq.need[3]), "setup: track 3's copy built, not swapped in");   /* internal: a copy built, not swapped in */
        if (when < 3) hx_set_param(h, "t3_convert_to_drum", "1");
        else if (when == 3) hx_set_param(h, "t3_pad_mode", "1");
        else if (when == 4) hx_set_param(h, "t3_l0_note_add", "0 100 6");
        else if (when == 5) hx_set_param(h, "t5_convert_to_drum", "1");
        else hx_set_param(h, "t3_convert_to_melodic", "1");   /* already melodic: no change, the edit goes on */
        const int conv = when < 5 ? 3 : 5;
        conv_wait(h, conv);
        HX_ASSERT(when == 6 || I->tracks[conv].pad_mode == PAD_MODE_DRUM, "the conversion waited for the build");
        wait_jobs(h);
        {
            char m[96];
            const int want = when < 5 ? SONG_JOB_MOVED : SONG_JOB_OK;   /* (another track, or no change: OK) */
            const song_dg_t d = song_dg(h);
            snprintf(m, sizeof m, "case %d: %u answers, err %d (want %d)", when, d.jseq - seq, d.err, want);
            HX_ASSERT(d.jseq == seq + 1 && d.err == want, m);
        }
        uint64_t held = 0;
        for (int t = 0; t < SONG_TRACKS; t++) held |= s->hold[t];   /* internal: rows held for a build have no read-back */
        HX_ASSERT(!held, "a row left held");
        free_stack_ok(I, "a build under a conversion: a lane block let go twice");
        if (when < 5) {
            HX_ASSERT(sr_at(h, 0, NULL) >= 0 && !sr_unique(h, 0) && ent_slot(h, 3, 0) >= 0
                      && !song_track_rows(s, 7) && !song_track_rows(s, 3), "the region changed, or a row stayed in use");   /* internal: a track's rows (song_track_rows) have no read-back */
            hx_set_param(h, "song_unique", "0");             /* and again, now as a drum track */
            wait_jobs(h);
            HX_ASSERT(song_dg(h).err == SONG_JOB_OK && ent_row(h, 3, 0) >= 0 && I->tracks[3].drum_clips[CLIP_HID0 + ent_row(h, 3, 0)],
                      "Make unique after the conversion");
        } else
            HX_ASSERT(sr_unique(h, 0), "another track's conversion stopped the edit");
        if (when < 6) { hx_set_param(h, when < 5 ? "t3_convert_to_melodic" : "t5_convert_to_melodic", "1"); conv_wait(h, when < 5 ? 3 : 5); }
    }

    /* ---- a conversion not taken (waiting for its drum clips) leaves the edit
     * alone; it ends the edit once it is taken ---- */
    {
        static drum_clip_t *kept[DC_RING];
        int nk = 0;
        hx_set_param(h, "song_clear", "");
        if (!notes_in(&I->tracks[6].clips[0])) song_note(h, 6, 0, 2, 90);
        HX_ASSERT(I->tracks[6].pad_mode == PAD_MODE_MELODIC_SCALE, "setup: track 6 melodic");
        link1(h, 0, 6, 0);
        link1(h, 0, 7, 0);
        hx_set_param(h, "song_len", "0 64");
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_unique", "0");
        HX_ASSERT(s->uq.op && ((s->uq.want >> 6) & 1u), "setup: an edit for track 6");   /* internal: the edit's wanted tracks */
        I->lane_pump_inline = 0;
        for (drum_clip_t *dc; (dc = dc_ring_take(I)); ) kept[nk++] = dc;
        hx_set_param(h, "t6_convert_to_drum", "1");
        HX_ASSERT(I->cv[6].defer && I->tracks[6].pad_mode != PAD_MODE_DRUM, "setup: the conversion waits");
        HX_ASSERT(!s->uq.err, "a conversion that has not happened ended the edit");   /* internal: the edit's error before it answers (job_err is the last answer's) */
        for (int i = 0; i < nk; i++) free(kept[i]);
        I->lane_pump_inline = 1;
        wait_jobs(h);
        HX_ASSERT(I->tracks[6].pad_mode == PAD_MODE_DRUM && song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_MOVED,
                  "taken, the conversion did not end the edit");
        hx_set_param(h, "t6_convert_to_melodic", "1");
    }

    /* ---- a drum track's copy of a row it has no drum clip in (a row made for
     * another track after it became a drum track): the copy has its drum
     * clip, empty ---- */
    {
        seq8_track_t *tr = &I->tracks[0];
        HX_ASSERT(tr->pad_mode == PAD_MODE_DRUM, "setup: track 0 drum");
        const int src = CLIP_HID0 + 40, h2 = 41;
        hid_row_ensure(I, 40);
        HX_ASSERT(!tr->drum_clips[src] && !tr->drum_clips[CLIP_HID0 + h2], "setup: no drum clips there");
        int r = 0;
        for (int k = 0; k < 20 && (r = song_copy_slot(I, 0, src, h2)) == 0; k++) hx_render(h, 1);
        HX_ASSERT(r == 1 && tr->drum_clips[CLIP_HID0 + h2], "a drum track's copy left without a drum clip");
        HX_ASSERT(!tr->drum_clips[CLIP_HID0 + h2]->real_mask, "the copy of nothing holds lanes");
    }

    hx_destroy(h);
    printf("PASS: unique copies through a track's type change\n");
    return 0;
}
