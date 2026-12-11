/* tests/test_song_combine.c — Combine (song_combine "a b"): the regions over
 * steps a and b, and everything between them, made ONE unique region from the
 * first one's start to the last one's end, its effects LIVE (Josh,
 * 2026-12-01: a combined region is a unique region like any other):
 *   1. two linked regions with a gap: one region, UNIQUE, every track a copy
 *      in one row index, looping its span; each copy holds its first region's
 *      play effects, and the settings the second region plays differently as
 *      SETTING lanes stepping at its start; the song plays note for note as
 *      it did — notes, harmonies, echoes, an arpeggio, the gap silent —
 *      note-ons and note-offs on the same ticks. The Session clips are never written.
 *      Answered once, when it is in.
 *   2. a unique region, a linked one and a region between; the second held
 *      BEFORE the anchor: the span is min start .. max end; the anchor's
 *      color is the result's (an anchor without one: the unique default).
 *   3. a drum track: lanes on their own lengths, an echo on a lane (a lane's
 *      effects differing between the regions: that track's copy BAKED — a
 *      lane's effects have no automation — the mark saved and loaded).
 *   4. only with the transport stopped: asked for while it plays, or the
 *      transport started while its copies are built, refused (PLAYING).
 *   5. made longer, the combined region repeats only its span.
 *   6. refusals, nothing changed and no row left held: a Program that
 *      differs (PROGRAM), the Conductor's responses (COND),
 *      33 drum notes (LANES), one region, a gap, the range changed while the copies
 *      were built (MOVED) — or, after a track's copy was built, a Session clip
 *      it plays, the region before the span or that region's clip (MOVED),
 *      past 62 unique regions (UFULL) — and at 62, SONG
 *      FULL, a Combine of unique regions always runs (two rows are kept free).
 *   7. save and load: the flags, the row, the color, and it plays the same.
 *   8. the old regions' rows are let go; a Session clip edited after: the
 *      combined region does not hear it.
 *   9. regions of one clip (its effects the same throughout): kept live,
 *      sounding as before, its Program sent once (at its start).
 *  10. a coarse step (1/8) and a span it does not divide: the copy is exactly
 *      the span, and made longer repeats exactly it.
 *  11. a drum region whose clip was emptied since: a copy of silence.
 *  12. a cc lane with no resting value recorded: given back past the combined
 *      region as the region that ended its span gave it back (saved too).
 *  13. pad pressure the region before the span left, held into its leading
 *      stretch.
 *  14. pad pressure across the same clip launched again (or carried straight
 *      on): not sent back to 0, as playback does not. */
#include "unroll_fuzz.h"

static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 40000, 100) >= 0, "the jobs never finished");
}
static void keyf(hx_t *h, const char *k, const char *fmt, int a, int b, int c) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c);
    hx_set_param(h, k, v);
}
static void link1(hx_t *h, int start, int t, int c) {
    keyf(h, "song_link", "%d %d %d", start, t, c);
    hx_set_param(h, "song_link_done", "");
}
static int combine(hx_t *h, int a, int b) {
    const uint32_t seq = song_dg(h).jseq;
    keyf(h, "song_combine", "%d %d", a, b, 0);
    wait_jobs(h);
    const song_dg_t d = song_dg(h);
    char m[96];
    snprintf(m, sizeof m, "Combine answered %u times", d.jseq - seq);
    HX_ASSERT(d.jseq == seq + 1, m);
    return d.err;
}
/* the song-wide region starting at step start (its index in song order, -1
 * none; *w filled) */
static int sr_at(hx_t *h, uint32_t start, song_rb_region_t *w) {
    static song_rb_region_t l[SONG_RB_MAX];
    const int n = song_regions(h, l);
    for (int k = 0; k < n; k++) if (l[k].start == start) { if (w) *w = l[k]; return k; }
    return -1;
}
static int n_sr(hx_t *h) {
    static song_rb_region_t l[SONG_RB_MAX];
    return song_regions(h, l);
}
/* track t's entry starting at step start: 1 and *e filled, 0 none */
static int ent(hx_t *h, int t, uint32_t start, song_rb_entry_t *e) {
    return song_entry_at(h, t, start, e) >= 0;
}
/* a combined copy's baked mark (song_edge_t.bk), -1 no entry */
static int ent_bk(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++) if (song_st(&I->song, t, i) == start) return I->song.rg[t][i].e.bk;   /* internal: bk (a combined copy baked) has no read-back */
    return -1;
}
static uint64_t held(seq8_instance_t *I) {
    uint64_t m = 0;
    for (int t = 0; t < SONG_TRACKS; t++) m |= I->song.hold[t];   /* internal: rows held for a job under way have no read-back */
    return m;
}
static int n_unique(hx_t *h) {
    static song_rb_region_t l[SONG_RB_MAX];
    const int n = song_regions(h, l);
    int u = 0;
    for (int k = 0; k < n; k++) u += (l[k].flags & SONG_SR_UNIQUE) != 0;
    return u;
}
/* note-ons AND note-offs (pitch, tick), compared exactly — but for the one
 * thing a note cannot hold: a note that playback struck and ended on the same
 * tick (an echo cut by the next note's Retrig the tick it sounds) is a note of
 * one tick, the shortest a clip has, so its end is a tick later */
static int cmp_onoff(int verbose) {
    static ev_t A[EV_MAX], B[EV_MAX];
    int an = 0, bn = 0, bad = 0;
    for (int i = 0; i < g_an; i++) if (g_a[i].kind == 0 || g_a[i].kind == 3) A[an++] = g_a[i];
    for (int i = 0; i < g_bn; i++) if (g_b[i].kind == 0 || g_b[i].kind == 3) B[bn++] = g_b[i];
    for (int x = 0; x < an; x++) {
        if (A[x].kind != 3) continue;
        int on = 0, off = 0;
        for (int y = 0; y < an; y++) {
            if (A[y].tick != A[x].tick || A[y].a != A[x].a) continue;
            on += A[y].kind == 0; off += A[y].kind == 3;
        }
        if (on && on == off) A[x].tick++;
    }
    qsort(A, (size_t)an, sizeof *A, evcmp); qsort(B, (size_t)bn, sizeof *B, evcmp);
    int i = 0, j = 0;
    while (i < an || j < bn) {
        const int c = i >= an ? 1 : j >= bn ? -1 : evcmp(&A[i], &B[j]);
        if (!c) { i++; j++; continue; }
        bad++;
        if (verbose && bad <= 8) {
            const ev_t *e = c < 0 ? &A[i] : &B[j];
            printf("    only %s: %s %u v%u @%u (step %u+%u)\n", c < 0 ? "before" : "combined", e->kind ? "off" : "on",
                   e->a, e->b, e->tick, e->tick / 24, e->tick % 24);
        }
        if (c < 0) i++; else j++;
    }
    if (verbose && bad) printf("    (%d before, %d combined, %d differ)\n", an, bn, bad);
    return bad;
}
/* play() counting the Program changes that go out */
static int g_pcs;
static void play_pcs(hx_t *h, uint32_t end, ev_t *out, int *n) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_clear_capture(h);
    g_seen = 0; *n = 0; g_pcs = 0;
    song_play_from(h, 0);
    while (inst->playing && song_now(h) < ST(end)) {
        hx_render(h, 1);
        for (int i = g_seen; i < hx_stub_event_count(); i++) {
            const hx_midi_event *e = hx_stub_event(i);
            if (e->kind != HX_PARAM_SET && (e->bytes[1] & 0xF0) == 0xC0) g_pcs++;
        }
        drain(out, n, song_now(h) ? song_now(h) - 1 : 0);
    }
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) hx_render(h, 1);
    for (int t = 0; t < NUM_TRACKS; t++) { inst->tracks[t].pfx.event_count = 0; memset(inst->tracks[t].pfx.pitch_refcount, 0, 128); }
}
static int ons(const ev_t *e, int n) { int c = 0; for (int i = 0; i < n; i++) c += !e[i].kind; return c; }
static int session_sig(seq8_instance_t *I) {
    uint32_t h = 1;
    for (int t = 0; t < 8; t++)
        for (int c = 0; c < NUM_CLIPS; c++) {
            const clip_t *cl = &I->tracks[t].clips[c];
            h = h * 31u + cl->note_count; h = h * 31u + cl->length;
            for (int i = 0; i < cl->note_count; i++) h = h * 31u + cl->notes[i].tick + cl->notes[i].pitch * 7u + cl->notes[i].gate;
            const uint8_t *p = (const uint8_t *)&cl->pfx_params;
            for (size_t k = 0; k < sizeof cl->pfx_params; k++) h = h * 31u + p[k];
        }
    return (int)h;
}

/* Track 1, slot 0: notes, a harmony, echoes (3/16, 2 repeats — never landing
 * on a note's own tick: an echo is timed in samples, a note in ticks, so which
 * goes first on one tick is a race playback itself does not decide); slot 1: other
 * notes, velocity -10, an arpeggio. Track 2, slot 0: a note a bar with NOTE FX
 * gate 50 %. Track 7, slot 2: a region after the range, so the song runs on. */
static void content(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 5, 64); song_note(h, 1, 0, 9, 67);
    clip_t *a = &I->tracks[1].clips[0];
    a->pfx_params.harmonize_1 = 7;
    a->pfx_params.repeat_times = 2; a->pfx_params.delay_level = 100; a->pfx_params.delay_time_idx = 10;
    song_note(h, 1, 1, 0, 62); song_note(h, 1, 1, 4, 65); song_note(h, 1, 1, 8, 69);
    clip_t *b = &I->tracks[1].clips[1];
    b->pfx_params.velocity_offset = -10;
    b->pfx_params.seq_arp_style = 1; b->pfx_params.seq_arp_rate = 1; b->pfx_params.seq_arp_gate = 41;
    song_note(h, 2, 0, 0, 48); song_note(h, 2, 0, 8, 50);
    I->tracks[2].clips[0].pfx_params.gate_time = 50;
    song_note(h, 2, 1, 2, 52);
    song_note(h, 7, 2, 0, 40);
}

int main(void) {
    /* ================= 1. two linked regions with a gap ================= */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        content(h);
        hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");   /* S1: bars 1 */
        link1(h, 32, 1, 1); link1(h, 32, 2, 1);                                         /* S2: bar 3 */
        link1(h, 64, 7, 2);
        {
            static song_rb_region_t l[SONG_RB_MAX];
            HX_ASSERT(song_regions(h, l) == 3 && l[0].len == 16 && l[1].start == 32, "setup: two regions and a gap");
        }
        hx_set_param(h, "song_color", "32 9");                                          /* (not the anchor) */
        play(h, 64, g_a, &g_an);
        const int sess = session_sig(I);
        const uint64_t old1 = song_track_rows(&I->song, 1) | song_track_rows(&I->song, 2);   /* internal: the hidden rows a track holds have no read-back */
        HX_ASSERT(!old1, "setup: linked regions hold no rows");
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_combine", "4 40");
        HX_ASSERT(song_dg(h).jseq == seq && song_jobs_busy(I), "Combine answered before its copies were built");
        const uint32_t rev = song_dg(h).rev;
        for (int k = 0; k < 20000 && song_dg(h).jobs > 1; k++) hx_render(h, 1);
        HX_ASSERT(song_dg(h).rev == rev && n_sr(h) == 3, "a copy being built changed the song");
        wait_jobs(h);
        HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_OK, "Combine: one answer, OK");
        song_rb_region_t w;
        const int k = sr_at(h, 0, &w);
        HX_ASSERT(k >= 0 && n_sr(h) == 2 && w.len == 48, "one region, bar 1 to the end of bar 3");
        HX_ASSERT(w.flags == SONG_SR_UNIQUE, "UNIQUE (its effects live, not baked)");
        HX_ASSERT(w.color == 0, "the anchor had no color: the unique default");
        HX_ASSERT(w.tracks == 0x06, "tracks 1 and 2");
        song_rb_entry_t ea, eb;
        const song_rb_entry_t *a = ent(h, 1, 0, &ea) ? &ea : NULL, *b = ent(h, 2, 0, &eb) ? &eb : NULL;
        HX_ASSERT(a && b && a->slot < 0 && b->slot < 0 && a->row == b->row, "copies in one row index");
        HX_ASSERT(a->len == 48 && a->loop == 1 && !a->off && a->id == w.id, "each its span, looping from its top");
        const clip_t *ca = &I->tracks[1].clips[CLIP_HID0 + a->row];
        HX_ASSERT((uint32_t)ca->length * ca->ticks_per_step == 48u * TICKS_PER_STEP, "the copy is exactly the span");
        HX_ASSERT(ca->pfx_params.harmonize_1 == 7 && ca->pfx_params.repeat_times == 2 && !ca->pfx_params.seq_arp_style
                  && !ca->pfx_params.velocity_offset, "live: the copy holds its first region's play effects");
        HX_ASSERT(I->tracks[2].clips[CLIP_HID0 + b->row].pfx_params.gate_time == 50, "live: track 2's gate, its first region's");
        {   /* the second region's: SETTING lanes, its values from its start */
            const char *want[] = { "seq:1:harm_interval1", "seq:1:delay_repeats", "seq:1:noteFX_velocity", "seq:1:seq_arp_style", "seq:2:noteFX_gate" };
            for (int w = 0; w < 5; w++) {
                const int tt = want[w][4] - '0';
                const int cc = CLIP_HID0 + (tt == 1 ? a->row : b->row);
                int found = 0;
                for (int e = 0; e < PA_MAX_ENTRIES && !found; e++) {
                    const pa_entry_t *pe = &I->pa_entries[e];
                    found = pe->used && pe->track == tt && pe->clip == cc && !strcmp(I->pa_targets[pe->target], want[w]) && pe->count >= 2
                            && pe->points[pe->count - 1].tick == 32u * TICKS_PER_STEP;
                }
                char m[96]; snprintf(m, sizeof m, "a SETTING lane %s, stepping at the second region", want[w]);
                HX_ASSERT(found, m);
            }
        }
        HX_ASSERT(!held(I) && !song_jobs_busy(I) && !I->song.promised, "rows or memory still held after the swap");   /* internal: promised (memory reserved for the copies) has no read-back */
        HX_ASSERT(session_sig(I) == sess, "a Session clip was written");
        play(h, 64, g_b, &g_bn);
        HX_ASSERT(ons(g_a, g_an) > 12, "control: the song plays notes");
        HX_ASSERT(!cmp_onoff(1), "combined, it plays note for note as the regions did");
        /* a Session edit after: the combined region does not hear it */
        song_note(h, 1, 0, 2, 72);
        play(h, 64, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), "a Session edit reached the combined region");
        hx_destroy(h);
    }

    /* ======= 2. unique + a region between + linked, held in reverse; the anchor's color ======= */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        content(h);
        hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 32");
        link1(h, 32, 1, 1);
        link1(h, 48, 2, 1); link1(h, 48, 1, 0);
        link1(h, 96, 7, 2);
        hx_set_param(h, "song_unique", "0");
        wait_jobs(h);
        {
            static song_rb_region_t l[SONG_RB_MAX];
            HX_ASSERT(song_regions(h, l) == 4 && (l[0].flags & SONG_SR_UNIQUE), "setup: a unique region, two linked");
        }
        const uint64_t uqrows = song_track_rows(&I->song, 1) | song_track_rows(&I->song, 2);   /* internal: the hidden rows a track holds have no read-back */
        hx_set_param(h, "song_color", "50 14");                     /* the anchor's */
        play(h, 96, g_a, &g_an);
        HX_ASSERT(combine(h, 50, 2) == SONG_JOB_OK, "combined, held B before A");
        song_rb_region_t w;
        const int k = sr_at(h, 0, &w);
        HX_ASSERT(n_sr(h) == 2 && k >= 0 && w.len == 64, "min start .. max end, the region between in it");
        HX_ASSERT(w.color == 14, "the anchor's color");
        HX_ASSERT(n_unique(h) == 1, "one unique region");
        hx_set_param(h, "song_undo_drop", "");          /* (an undo step keeps the rows it names) */
        song_rb_entry_t ea;
        const song_rb_entry_t *a = ent(h, 1, 0, &ea) ? &ea : NULL;
        HX_ASSERT(a && !((uqrows >> a->row) & 1u), "a row of its own");
        for (int x = 0; x < SONG_ROWS; x++)
            if (((uqrows >> x) & 1u) && x != a->row) HX_ASSERT(!I->tracks[1].clips[CLIP_HID0 + x].note_count, "an old row was not let go");
        HX_ASSERT(!held(I), "rows held");
        play(h, 96, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), "unique + linked combined: as it played");
        /* ---- 5. made longer: it repeats only its span ---- */
        hx_set_param(h, "song_len", "0 96");                         /* to the region at 96 */
        HX_ASSERT(sr_at(h, 0, &w) >= 0 && w.len == 96, "setup: lengthened");
        play(h, 96, g_b, &g_bn);
        {
            static ev_t want[EV_MAX];
            int n = 0;
            for (int i = 0; i < g_an && n < EV_MAX; i++)
                if ((g_a[i].kind == 0 || g_a[i].kind == 3) && g_a[i].tick < ST(64)) want[n++] = g_a[i];
            const int one = n;
            for (int i = 0; i < one && n < EV_MAX; i++)
                if (want[i].tick + ST(64) < ST(96)) { want[n] = want[i]; want[n].tick += ST(64); n++; }
            int bn = 0;
            static ev_t got[EV_MAX];
            for (int i = 0; i < g_bn; i++) if ((g_b[i].kind == 0 || g_b[i].kind == 3) && g_b[i].tick < ST(96)) got[bn++] = g_b[i];
            /* (a note-off past 64 that the first pass made rings into the second: compare note-ons) */
            int wa = 0, wb = 0;
            static ev_t A[EV_MAX], B[EV_MAX];
            for (int i = 0; i < n; i++) if (!want[i].kind) A[wa++] = want[i];
            for (int i = 0; i < bn; i++) if (!got[i].kind) B[wb++] = got[i];
            qsort(A, (size_t)wa, sizeof *A, evcmp); qsort(B, (size_t)wb, sizeof *B, evcmp);
            int ok = wa == wb && wa > 10;
            /* (an echo goes out at the block its samples fall in: a pass
             * that starts at another place in the block grid may put one on
             * the neighbouring tick — the tie the Combine fuzz forgives, and
             * only that: same pitch and velocity, a tick apart) */
            for (int i = 0; ok && i < wa; i++) {
                if (!evcmp(&A[i], &B[i])) continue;
                int t = -1;
                for (int j = 0; j < wb && t < 0; j++)
                    if (B[j].a == A[i].a && B[j].b == A[i].b && B[j].kind == A[i].kind && (B[j].tick + 1 == A[i].tick || A[i].tick + 1 == B[j].tick)) t = j;
                ok = t >= 0;
            }
            if (!ok && getenv("TDBG")) {
                printf("want %d got %d\n", wa, wb);
                for (int i = 0, j = 0; i < wa || j < wb; ) {
                    const int c = i >= wa ? 1 : j >= wb ? -1 : evcmp(&A[i], &B[j]);
                    if (!c) { i++; j++; continue; }
                    if (c < 0) { printf("  only want: %u@%u\n", A[i].a, A[i].tick); i++; }
                    else { printf("  only got: %u@%u\n", B[j].a, B[j].tick); j++; }
                }
            }
            HX_ASSERT(ok, "lengthened, the combined region repeats its span");
        }
        hx_destroy(h);
    }

    /* ================= 3. a drum track ================= */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        hx_set_param(h, "t2_l1_note_add", "0 100 6");
        hx_set_param(h, "t2_l3_note_add", "24 100 6");
        dl_rt(I->tracks[2].drum_clips[0], 3)->clip.length = 3;
        dl_rt(I->tracks[2].drum_clips[0], 1)->pfx_params.repeat_times = 2;
        dl_rt(I->tracks[2].drum_clips[0], 1)->pfx_params.delay_level = 100;
        dl_rt(I->tracks[2].drum_clips[0], 1)->pfx_params.delay_time_idx = 10;
        I->tracks[2].active_clip = 1;                 /* (a lane write goes to the active clip) */
        hx_set_param(h, "t2_l5_note_add", "48 90 6");
        hx_set_param(h, "t2_l1_note_add", "12 80 6");
        I->tracks[2].active_clip = 0;
        song_note(h, 7, 2, 0, 40);
        link1(h, 0, 2, 0);
        link1(h, 32, 2, 1);
        link1(h, 64, 7, 2);
        HX_ASSERT(n_sr(h) == 3, "setup: two drum regions");
        play(h, 64, g_a, &g_an);
        /* a drum lane's effects have no automation: lane 1 echoing in one
         * region and not the other, the regions cannot be one clip live —
         * the track's copy is BAKED (its effects written into the notes) */
        {
            const int ok = combine(h, 0, 32) == SONG_JOB_OK;
            song_rb_entry_t eb;
            const song_rb_entry_t *b = ent(h, 2, 0, &eb) ? &eb : NULL;
            HX_ASSERT(ok && b && b->len == 48 && ent_bk(I, 2, 0) > 0, "drum, a lane's effects differing: combined, baked");   /* internal: bk, via ent_bk */
            play(h, 64, g_b, &g_bn);
            HX_ASSERT(ons(g_a, g_an) > 6 && !cmp_onoff(1), "drum baked: as it played");
            song_save_blob(I, song_blob);
            hx_destroy(h);
            h = hx_create(NULL);
            I = (seq8_instance_t *)h->inst;
            HX_NO_LEAD(h);
            hx_set_param(h, "bpm", "120");
            song_load_blob(I, song_blob);
            HX_ASSERT(ent(h, 2, 0, NULL) && ent_bk(I, 2, 0) > 0, "drum baked: the mark saved and loaded");   /* internal: bk, via ent_bk */
            play(h, 64, g_b, &g_bn);
            HX_ASSERT(!cmp_onoff(1), "drum baked: as it played, after save / load");
            hx_destroy(h);
        }
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        hx_set_param(h, "t2_l1_note_add", "0 100 6");
        hx_set_param(h, "t2_l3_note_add", "24 100 6");
        dl_rt(I->tracks[2].drum_clips[0], 3)->clip.length = 3;
        dl_rt(I->tracks[2].drum_clips[0], 1)->pfx_params.repeat_times = 2;
        dl_rt(I->tracks[2].drum_clips[0], 1)->pfx_params.delay_level = 100;
        dl_rt(I->tracks[2].drum_clips[0], 1)->pfx_params.delay_time_idx = 10;
        I->tracks[2].active_clip = 1;
        hx_set_param(h, "t2_l5_note_add", "48 90 6");
        hx_set_param(h, "t2_l1_note_add", "12 80 6");
        I->tracks[2].active_clip = 0;
        song_note(h, 7, 2, 0, 40);
        link1(h, 0, 2, 0);
        link1(h, 32, 2, 1);
        link1(h, 64, 7, 2);
        dl_rt(I->tracks[2].drum_clips[1], 1)->pfx_params.repeat_times = 2;    /* the same echoes on both: one clip */
        dl_rt(I->tracks[2].drum_clips[1], 1)->pfx_params.delay_level = 100;
        dl_rt(I->tracks[2].drum_clips[1], 1)->pfx_params.delay_time_idx = 10;
        play(h, 64, g_a, &g_an);
        HX_ASSERT(combine(h, 0, 32) == SONG_JOB_OK, "drum combined");
        song_rb_entry_t ea;
        const song_rb_entry_t *a = ent(h, 2, 0, &ea) ? &ea : NULL;
        HX_ASSERT(a && a->len == 48 && !ent_bk(I, 2, 0) && I->tracks[2].drum_clips[CLIP_HID0 + a->row], "the drum copy, its span, live");   /* internal: bk, via ent_bk */
        play(h, 64, g_b, &g_bn);
        HX_ASSERT(ons(g_a, g_an) > 6 && !cmp_onoff(1), "drum combined: as it played");
        hx_destroy(h);
    }

    /* ================= 4. only with the transport stopped: asked for while
     * it plays, refused (PLAYING), nothing changed; the transport started
     * while the copies are built (a clock from outside), refused at the swap,
     * nothing changed, no row held; stopped again, it combines ================= */
    for (int v = 0; v < 2; v++) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        content(h);
        hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 32");
        link1(h, 32, 1, 1); link1(h, 32, 2, 1);
        link1(h, 64, 7, 2);
        const int n0 = n_sr(h);
        const uint32_t seq = song_dg(h).jseq;
        if (!v) {
            song_play_from(h, 0);
            for (int k = 0; k < 40; k++) hx_render(h, 1);
            HX_ASSERT(I->playing, "setup: playing");
            hx_set_param(h, "song_combine", "0 32");
            HX_ASSERT(song_dg(h).jseq == seq + 1 && song_dg(h).err == SONG_JOB_PLAYING && !song_jobs_busy(I) && !held(I),
                      "asked while playing: refused at once, nothing built");
        } else {
            hx_set_param(h, "song_combine", "0 32");
            HX_ASSERT(song_dg(h).jseq == seq && song_jobs_busy(I), "setup: its copies being built");
            song_play_from(h, 0);                        /* (as an outside start would) */
        }
        for (int k = 0; k < 400; k++) hx_render(h, 1);
        wait_jobs(h);
        char m[120];
        const song_dg_t d = song_dg(h);
        snprintf(m, sizeof m, "%s: answered %u times, %d (want PLAYING), %d regions", v ? "started while it was built" : "asked while playing",
                 d.jseq - seq, d.err, n_sr(h));
        HX_ASSERT(d.jseq == seq + 1 && d.err == SONG_JOB_PLAYING && n_sr(h) == n0, m);
        HX_ASSERT(!held(I) && !song_jobs_busy(I) && !I->song.promised, "...nothing held");   /* internal: promised (memory reserved for the copies) has no read-back */
        hx_set_param(h, "transport", "stop");
        for (int k = 0; k < 64; k++) hx_render(h, 1);
        HX_ASSERT(combine(h, 0, 32) == SONG_JOB_OK && n_sr(h) == n0 - 1, "stopped, it combines");
        hx_destroy(h);
    }

    /* ================= 6. refusals ================= */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        content(h);
        I->tracks[1].clips[0].program = 5;
        I->tracks[1].clips[1].program = 9;
        hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
        link1(h, 32, 1, 1);
        link1(h, 64, 7, 2);
        const int n0 = n_sr(h);
        HX_ASSERT(combine(h, 0, 32) == SONG_JOB_PROGRAM && n_sr(h) == n0, "Program differs: refused (PROGRAM), nothing changed");
        HX_ASSERT(!held(I) && !song_jobs_busy(I) && !I->song.promised, "...nothing held");   /* internal: promised (memory reserved for the copies) has no read-back */
        {
            song_rb_entry_t e0, e1;
            HX_ASSERT(ent(h, 1, 0, &e0) && e0.slot >= 0 && ent(h, 1, 32, &e1) && e1.slot >= 0, "...the regions as they were");
        }
        I->tracks[1].clips[1].program = 5;
        HX_ASSERT(combine(h, 0, 4) == SONG_JOB_MOVED && n_sr(h) == n0, "one region: refused");
        HX_ASSERT(combine(h, 0, 20) == SONG_JOB_MOVED && n_sr(h) == n0, "a gap: refused");
        /* the range changed while the copies were built */
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_combine", "0 32");
        hx_render(h, 1);
        HX_ASSERT(song_dg(h).jseq == seq && song_jobs_busy(I), "setup: building");
        hx_set_param(h, "song_len", "32 8");
        wait_jobs(h);
        HX_ASSERT(song_dg(h).err == SONG_JOB_MOVED && n_sr(h) == n0 && !held(I), "changed meanwhile: refused, nothing changed");
        {
            static song_rb_region_t l[SONG_RB_MAX];
            HX_ASSERT(song_regions(h, l) > 1 && l[1].len == 8, "...the edit kept");
        }
        HX_ASSERT(combine(h, 0, 32) == SONG_JOB_OK && n_sr(h) == n0 - 1, "then it combines");
        hx_destroy(h);
    }
    /* what the bake read changed after a track's copy was built, before the
     * swap: a Session clip the range plays, the clip of the region before
     * the span (its chain, lanes and pressure are read back from there), or
     * that region itself — REGION CHANGED, nothing changed; untouched, it
     * combines */
    for (int v = 0; v < 5; v++) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        content(h);
        link1(h, 0, 1, 0);                                   /* the region before the span: track 1, slot 0 */
        keyf(h, "song_link", "%d %d %d", 16, 1, 1); keyf(h, "song_link", "%d %d %d", 16, 2, 1);
        hx_set_param(h, "song_link_done", "");
        keyf(h, "song_link", "%d %d %d", 48, 1, 1); keyf(h, "song_link", "%d %d %d", 48, 2, 0);
        hx_set_param(h, "song_link_done", "");
        link1(h, 80, 7, 2);
        const int n0 = n_sr(h);
        HX_ASSERT(n0 == 4, "setup: a region before, two to combine, one after");
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_combine", "16 48");
        HX_ASSERT(song_dg(h).jseq == seq && song_jobs_busy(I), "setup: building");
        const song_t *s = &I->song;   /* internal: which track's copy is built (uq.done / uq.need) has no read-back */
        int k;
        for (k = 0; k < 20000 && !(s->uq.done[1] == s->uq.need[1] && s->uq.done[2] < s->uq.need[2]); k++) hx_render(h, 1);   /* internal: uq.done / uq.need */
        HX_ASSERT(s->uq.op == SONG_UQ_COMBINE && s->uq.done[1] == s->uq.need[1] && s->uq.done[2] < s->uq.need[2],   /* internal: uq.op / uq.done / uq.need */
                  "setup: track 1's copy built, track 2's not yet");
        static const char *const what[] = { "a Session clip in the range", "the clip of the region before the span",
                                            "the region before the span", "a note moved (no count changed)", "nothing" };
        if (v == 0) song_note(h, 1, 1, 6, 71);
        if (v == 1) song_note(h, 1, 0, 6, 71);
        if (v == 2) hx_set_param(h, "song_len", "0 8");
        if (v == 3) I->tracks[1].clips[1].notes[0].tick += 6;
        wait_jobs(h);
        char m[160];
        const song_dg_t d = song_dg(h);
        snprintf(m, sizeof m, "%s edited after track 1's copy: answered %d, %d regions", what[v], d.err, n_sr(h));
        if (v < 4) HX_ASSERT(d.err == SONG_JOB_MOVED && n_sr(h) == n0 && !held(I) && !song_jobs_busy(I), m);
        else HX_ASSERT(d.err == SONG_JOB_OK && n_sr(h) == n0 - 1, m);
        hx_destroy(h);
    }
    {   /* the other reasons: the Conductor's responses, an Audio track (and every drum lane in two regions: no refusal) */
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        content(h);
        hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
        link1(h, 32, 1, 1);
        link1(h, 64, 7, 2);
        const int n0 = n_sr(h);
        I->conductor_track = 1;
        I->tracks[1].clips[1].cond_resp[3] = 0;   /* (on by default) */
        HX_ASSERT(combine(h, 0, 32) == SONG_JOB_COND && n_sr(h) == n0 && !held(I), "the Conductor responds differently: COND");
        I->tracks[1].clips[1].cond_resp[3] = 1;
        I->conductor_track = -1;
        hx_destroy(h);
    }
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        char k[32];
        for (int l = 0; l < DRUM_LANES; l++) { snprintf(k, sizeof k, "t2_l%d_note_add", l); hx_set_param(h, k, "0 100 6"); }
        I->tracks[2].active_clip = 1;
        hx_set_param(h, "t2_l0_note_add", "0 100 6");
        I->tracks[2].active_clip = 0;
        song_note(h, 7, 2, 0, 40);
        link1(h, 0, 2, 0); link1(h, 32, 2, 1); link1(h, 64, 7, 2);
        const int n0 = n_sr(h);
        /* (a lane's note is the track's, so the regions' lanes are never more
         * notes than a drum clip has lanes: the LANES refusal cannot happen) */
        HX_ASSERT(combine(h, 0, 32) == SONG_JOB_OK && n_sr(h) == n0 - 1 && !held(I),
                  "every lane of the track in two regions: one copy (a note per lane, as the track's)");
        hx_destroy(h);
    }
    for (int full = 0; full < 2; full++) {   /* SONG FULL: 62 unique regions, then a Combine (always possible) */
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        song_note(h, 1, 0, 0, 60);
        song_note(h, 2, 0, 0, 50);
        for (int r = 0; r < SONG_UQ_MAX + 2; r++) link1(h, r * 16, r < SONG_UQ_MAX ? 1 : 2, 0);
        for (int r = 0; r < SONG_UQ_MAX; r++) { keyf(h, "song_unique", "%d", r * 16, 0, 0); wait_jobs(h); }
        HX_ASSERT(n_unique(h) == SONG_UQ_MAX && SONG_UQ_MAX == 62, "setup: 62 unique regions (SONG FULL)");
        const int n0 = n_sr(h);
        keyf(h, "song_unique", "%d", SONG_UQ_MAX * 16, 0, 0); wait_jobs(h);
        HX_ASSERT(song_dg(h).err == SONG_JOB_UFULL && n_sr(h) == n0, "a 63rd: SONG FULL");
        HX_ASSERT(combine(h, SONG_UQ_MAX * 16, (SONG_UQ_MAX + 1) * 16) == SONG_JOB_UFULL && n_sr(h) == n0,
                  "two linked regions at 62 unique: refused (UFULL)");
        if (!full) HX_ASSERT(combine(h, 0, 16) == SONG_JOB_OK && n_unique(h) == SONG_UQ_MAX - 1, "two unique ones combine, one fewer");
        else HX_ASSERT(combine(h, 0, (SONG_UQ_MAX - 1) * 16) == SONG_JOB_OK && n_unique(h) == 1, "all 62 combine into one");
        HX_ASSERT(!held(I) && !song_jobs_busy(I), "rows held");
        hx_destroy(h);
    }

    /* ======= 9. one clip's effects throughout: kept live, playing as
     * before, its Program sent once ======= */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        song_note(h, 3, 0, 0, 60); song_note(h, 3, 0, 5, 64);
        clip_t *c = &I->tracks[3].clips[0];
        c->pfx_params.repeat_times = 3; c->pfx_params.delay_level = 100; c->pfx_params.delay_time_idx = 10;   /* 3/16: never on a note's tick */
        c->program = 7;
        song_note(h, 7, 2, 0, 40);
        link1(h, 0, 3, 0); link1(h, 24, 3, 0); link1(h, 48, 7, 2);
        play_pcs(h, 48, g_a, &g_an);
        const int pcs0 = g_pcs;
        HX_ASSERT(combine(h, 0, 24) == SONG_JOB_OK && n_sr(h) == 2, "combined");
        play_pcs(h, 48, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), "one clip's echoes throughout: as before");
        /* (live, the second region's launch sends the same Program again;
         * the one region sends it once, at its start) */
        { char m[80]; snprintf(m, sizeof m, "its Program sent at the region's start (%d; %d before)", g_pcs, pcs0); HX_ASSERT(pcs0 == 2 && g_pcs == 1, m); }
        song_rb_entry_t er;
        const song_rb_entry_t *r = ent(h, 3, 0, &er) ? &er : NULL;
        HX_ASSERT(r && I->tracks[3].clips[CLIP_HID0 + r->row].pfx_params.repeat_times == 3 && I->tracks[3].clips[CLIP_HID0 + r->row].program == 7,
                  "one clip's effects throughout: kept live, its Program kept");
        hx_destroy(h);
    }
    /* ======= 10. a coarse step and a span it does not divide: the copy is exactly the span ======= */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 1, 62);
        I->tracks[1].clips[0].ticks_per_step = 48; I->tracks[1].clips[0].length = 4;
        song_note(h, 7, 2, 0, 40);
        link1(h, 0, 1, 0); hx_set_param(h, "song_len", "0 4");
        link1(h, 8, 1, 0); hx_set_param(h, "song_len", "8 5");
        link1(h, 32, 7, 2);
        play(h, 32, g_a, &g_an);
        HX_ASSERT(combine(h, 0, 8) == SONG_JOB_OK, "combined");
        song_rb_entry_t r;
        HX_ASSERT(ent(h, 1, 0, &r), "the copy's entry");
        const clip_t *cc = &I->tracks[1].clips[CLIP_HID0 + r.row];
        HX_ASSERT(r.len == 13 && (uint32_t)cc->length * cc->ticks_per_step == 13u * TICKS_PER_STEP, "the copy is exactly 13 steps");
        hx_set_param(h, "song_len", "0 26");
        play(h, 32, g_b, &g_bn);
        int n13 = 0, n26 = 0;
        for (int i = 0; i < g_bn; i++) if (!g_b[i].kind) { n13 += g_b[i].tick < ST(13); n26 += g_b[i].tick >= ST(13) && g_b[i].tick < ST(26); }
        HX_ASSERT(n13 > 0 && n13 == n26, "made longer, it repeats exactly its 13 steps");
        hx_destroy(h);
    }
    /* ======= 11. a drum region whose clip was emptied since: a copy of silence, still on the track ======= */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t2_l1_note_add", "0 100 6");
        song_note(h, 1, 0, 0, 60);
        link1(h, 0, 2, 0); link1(h, 0, 1, 0); link1(h, 32, 1, 0);
        drum_clip_t *dc = I->tracks[2].drum_clips[0];
        song_dc_release(I, dc); drum_lanes_init(I, dc);
        HX_ASSERT(combine(h, 0, 32) == SONG_JOB_OK, "combined with an emptied drum clip");
        song_rb_entry_t e;
        HX_ASSERT(ent(h, 2, 0, &e) && I->tracks[2].drum_clips[CLIP_HID0 + e.row], "the drum track's copy: an empty drum clip");
        hx_destroy(h);
    }

    /* ======= 12. a cc lane with no resting value recorded: past the combined
     * region, given back as the region that ended its span gave it back ======= */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 62); song_note(h, 1, 2, 0, 64);
        hx_set_param(h, "t1_pa_set", "0 cc:21 0 3000"); hx_set_param(h, "t1_pa_set", "0 cc:21 200 9000");
        hx_set_param(h, "t1_pa_set", "1 cc:21 0 12000"); hx_set_param(h, "t1_pa_set", "1 cc:21 200 5000");
        {   /* (no resting value: each lane gives back its own first point) */
            const int id = pa_target_lookup(I, "cc:21");
            HX_ASSERT(id >= 0, "setup: the lane");
            I->pa_knob_valid &= ~(1ull << id);
        }
        link1(h, 0, 1, 0); link1(h, 16, 1, 1); link1(h, 32, 1, 2);
        play(h, 48, g_a, &g_an);
        HX_ASSERT(combine(h, 0, 16) == SONG_JOB_OK, "combined");
        play(h, 48, g_b, &g_bn);
        HX_ASSERT(!cmp_cc(21, ST(48), 1), "past the combined region the lane is given back as before");
        song_save_blob(I, song_blob);
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        song_load_blob(I, song_blob);
        play(h, 48, g_b, &g_bn);
        HX_ASSERT(!cmp_cc(21, ST(48), 1), "...and after save / load");
        hx_destroy(h);
    }
    /* ======= 13. pad pressure the region before the span left, held into its
     * leading stretch (the track's first region in it starts later) ======= */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 62); song_note(h, 2, 0, 0, 50);
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        at_auto_t *aa = at_w(I, &I->tracks[1], 0);
        HX_ASSERT(aa, "setup: a pressure lane");
        aa->pitch[0] = AT_LANE_CHAN; aa->count[0] = 2;
        aa->ticks[0][0] = 0; aa->vals[0][0] = 20; aa->ticks[0][1] = 300; aa->vals[0][1] = 90;
        link1(h, 0, 1, 0);                               /* pressure, ending at 90 */
        link1(h, 16, 2, 0);                              /* the span's start: track 2 only */
        link1(h, 32, 1, 1);                              /* track 1's first region in it: no pressure */
        link1(h, 48, 2, 0);
        play(h, 64, g_a, &g_an);
        HX_ASSERT(combine(h, 16, 32) == SONG_JOB_OK, "combined");
        play(h, 64, g_b, &g_bn);
        HX_ASSERT(!cmp_cc(255, ST(64), 1), "pressure held into the combined region as before");
        hx_destroy(h);
    }

    /* ======= 14. pad pressure across a launch of the same clip again: playback
     * sends it back to 0 only when the clip changes, so it holds ======= */
    for (int chain = 0; chain < 2; chain++) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        song_note(h, 1, 0, 0, 60); song_note(h, 7, 2, 0, 40);
        I->tracks[1].clips[0].ticks_per_step = 12; I->tracks[1].clips[0].length = 5;   /* 60 ticks a pass */
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        at_auto_t *aa = at_w(I, &I->tracks[1], 0);
        HX_ASSERT(aa, "setup: a pressure lane");
        aa->pitch[0] = AT_LANE_CHAN; aa->count[0] = 3;
        aa->ticks[0][0] = 8; aa->vals[0][0] = 58; aa->ticks[0][1] = 38; aa->vals[0][1] = 121; aa->ticks[0][2] = 50; aa->vals[0][2] = 90;
        /* chain 1: 20 steps = 8 passes, so the clip carries straight on; 0: it is launched again */
        link1(h, 0, 1, 0); hx_set_param(h, "song_len", chain ? "0 20" : "0 22");
        link1(h, chain ? 20 : 22, 1, 0); link1(h, 48, 7, 2);
        play(h, 48, g_a, &g_an);
        HX_ASSERT(combine(h, 0, chain ? 20 : 22) == SONG_JOB_OK, "combined");
        play(h, 48, g_b, &g_bn);
        HX_ASSERT(!cmp_cc(255, ST(48), 1), chain ? "pressure carried straight on, as before" : "pressure held across the same clip launched again");
        hx_destroy(h);
    }

    /* ================= 7. save and load ================= */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        content(h);
        hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
        link1(h, 32, 1, 1); link1(h, 32, 2, 1);
        link1(h, 64, 7, 2);
        hx_set_param(h, "song_color", "0 21");
        HX_ASSERT(combine(h, 0, 32) == SONG_JOB_OK, "combined");
        play(h, 64, g_a, &g_an);
        song_save_blob(I, song_blob);
        song_rb_entry_t e;
        HX_ASSERT(ent(h, 1, 0, &e), "the copy's entry");
        const int row = e.row;
        hx_destroy(h);                                 /* (one instance at a time: the pools are the process's) */
        hx_t *h2 = hx_create(NULL);
        seq8_instance_t *I2 = (seq8_instance_t *)h2->inst;
        HX_NO_LEAD(h2);
        hx_set_param(h2, "bpm", "120");
        song_load_blob(I2, song_blob);
        song_rb_region_t w;
        const int k = sr_at(h2, 0, &w);
        HX_ASSERT(k >= 0 && w.flags == SONG_SR_UNIQUE && w.len == 48
                  && w.color == 21, "loaded: one region, UNIQUE, its color");
        HX_ASSERT(ent(h2, 1, 0, &e) && e.row == row, "loaded: its row");
        play(h2, 64, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), "loaded, it plays the same");
        hx_destroy(h2);
    }

    printf("PASS: song combine (two linked regions and a gap, effects live, note for note; unique + linked held in reverse, "
           "the anchor's color; a drum track; only stopped; made longer; refusals and their reasons; SONG FULL at 62 and Combine then; save / load; one clip's effects, its Program; a coarse step; an emptied drum clip)\n");
    return 0;
}
