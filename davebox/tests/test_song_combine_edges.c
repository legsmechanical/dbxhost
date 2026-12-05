/* tests/test_song_combine_edges.c — Combine where a linked region's clip
 * carried straight on across the span's edge (the same Session slot, end to
 * start, at the same place): live it is never launched there, so the combined
 * region goes on across those edges unlaunched too (song_edge_t.cin / cout):
 *   1. a chain into the span's start and on from its end: Iter counted from
 *      the chain's launch on both sides, a ratchet's hits carried over the
 *      start, the Program sent once, pressure held — note-ons, note-offs and
 *      pressure as before, the edges kept on the region, and the same after
 *      save / load.
 *   2. no chain (the clip launched again at the edge): nothing kept, and it
 *      still sounds as before.
 *   3. pressure the span's last launch put on, held into the same clip
 *      launched again after a gap (song_edge_t.cat).
 *   4. a lane copied by Make unique gives back what its source gives back
 *      (its source's first point, with no resting value recorded), so a
 *      Combine over it sounds as before.
 *   5. pressure held into the span's start from the same clip before it,
 *      launched again there (the copy's held first point).
 *   6. pressure held across a gap inside the span to the same clip launched
 *      again (the joined lane's hold point before the launch).
 *   7. a table groove playing steps early: early across the edges, as the
 *      clip that carried on played them.
 *   8. the combined region combined again with the link before it: the walk
 *      goes on across the edge it kept.
 *   9. ...and with the link after it: the new region keeps the edge in.
 *  10. a note ringing into the span from a live region with NOTE FX Octave,
 *      the span's first note baked to the carried note's key: it does not
 *      cut the carried note (live, another key does not); one ringing out
 *      of the span (its key what it sounds) into a live note of that key
 *      that sounds another pitch; another key sounding the carried pitch
 *      (not struck again, live); the same key out of the span sounding
 *      another pitch (ends it, live) — a baked note keeps its clip keys.
 *  11. a pitch two keys held ringing out of the span: the key that held it
 *      last ends it there.
 *  12. played from inside a chain: the link's passes from the chain's launch.
 *  13. a drum lane's ratchet hit and a note on one tick: the note's gate.
 *  14. one drum lane, another note in each region: a hit ends the other. */
#include "unroll_fuzz.h"

static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 60000, 0) >= 0, "the jobs never finished");
}
static void keyf(hx_t *h, const char *k, const char *fmt, int a, int b, int c) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c);
    hx_set_param(h, k, v);
}
/* a region of track t's slot c at `start`, `len` steps long */
static void region_at(hx_t *h, int start, int len, int t, int c) {
    keyf(h, "song_link", "%d %d %d", start, t, c);
    hx_set_param(h, "song_link_done", "");
    keyf(h, "song_len", "%d %d", start, len, 0);
}
static int combine(hx_t *h, int a, int b) {
    const uint32_t seq = song_dg(h).jseq;
    keyf(h, "song_combine", "%d %d", a, b, 0);
    wait_jobs(h);
    const song_dg_t d = song_dg(h);
    HX_ASSERT(d.jseq == seq + 1, "Combine answered once");
    return d.err;
}
/* track t's entry starting at step start: 1 and *e filled, 0 none */
static int ent(hx_t *h, int t, uint32_t start, song_rb_entry_t *e) {
    return song_entry_at(h, t, start, e) >= 0;
}
/* the same entry's combined-edge fields (cin cq ca cb cout ce c0 cat), which
 * no read-back carries */
static const song_rg_t *cent(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++) if (song_st(&I->song, t, i) == start) return &I->song.rg[t][i];   /* internal: the combined-edge fields have no read-back */
    return NULL;
}
/* play() as unroll_fuzz.h's, counting the Program changes that go out */
static int g_pc;
static void play_pc(hx_t *h, uint32_t end, ev_t *out, int *n) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_clear_capture(h);
    g_seen = 0; *n = 0; g_pc = 0;
    song_play_from(h, 0);
    int guard = 4000000;
    while (inst->playing && song_now(h) < ST(end) && guard-- > 0) {
        hx_render(h, 1);
        for (int i = g_seen; i < hx_stub_event_count(); i++) {
            const hx_midi_event *e = hx_stub_event(i);
            if (e->kind != HX_PARAM_SET && (e->bytes[1] & 0xF0) == 0xC0) g_pc++;
        }
        drain(out, n, song_now(h) ? song_now(h) - 1 : 0);
        if (hx_stub_event_count() > 4096) { hx_clear_capture(h); g_seen = 0; }
    }
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) hx_render(h, 1);
    for (int t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].pfx.event_count = 0;
        memset(inst->tracks[t].pfx.pitch_refcount, 0, sizeof inst->tracks[t].pfx.pitch_refcount);
    }
}
/* note-ons and note-offs, exactly */
static int cmp_onoff(int verbose) {
    static ev_t A[EV_MAX], B[EV_MAX];
    int an = 0, bn = 0, bad = 0;
    for (int i = 0; i < g_an; i++) if (g_a[i].kind == 0 || g_a[i].kind == 3) A[an++] = g_a[i];
    for (int i = 0; i < g_bn; i++) if (g_b[i].kind == 0 || g_b[i].kind == 3) B[bn++] = g_b[i];
    qsort(A, (size_t)an, sizeof *A, evcmp); qsort(B, (size_t)bn, sizeof *B, evcmp);
    int i = 0, j = 0;
    while (i < an || j < bn) {
        const int c = i >= an ? 1 : j >= bn ? -1 : evcmp(&A[i], &B[j]);
        if (!c) { i++; j++; continue; }
        bad++;
        if (verbose && bad <= 8) {
            const ev_t *e = c < 0 ? &A[i] : &B[j];
            printf("    only %s: %s %u @%u (step %u+%u)\n", c < 0 ? "before" : "combined", e->kind ? "off" : "on",
                   e->a, e->tick, e->tick / 24, e->tick % 24);
        }
        if (c < 0) i++; else j++;
    }
    return bad;
}
static hx_t *fresh(void) {
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    hx_set_param(h, "bpm", "120");
    return h;
}
/* Track 1 slot 0: four steps, a note on each; Iter 2:3 on step 1 (its pass
 * count decides what sounds), a ratchet of 4 on step 3 under a note late in
 * the step (its hits run into the next pass), Program 5, a pressure lane.
 * Track 7 slot 2: a region after the song's last, so it runs on. */
static void clip_setup(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 1, 62); song_note(h, 1, 0, 2, 64);
    song_note(h, 7, 2, 0, 40);
    clip_t *c = &I->tracks[1].clips[0];
    c->length = 4;
    clip_insert_note(c, 3 * 24 + 8, 4, 67, 100);      /* hits at 80, 86, 92, 98: the last in the next pass */
    clip_build_steps_from_notes(c);
    c->step_iter[1] = 3 << 4 | 2;
    c->step_ratchet[3] = 4;
    c->program = 5;
    for (int i = 0; i < 20; i++) hx_render(h, 1);
    at_auto_t *aa = at_w(I, &I->tracks[1], 0);
    HX_ASSERT(aa, "setup: a pressure lane");
    aa->pitch[0] = AT_LANE_CHAN; aa->count[0] = 2;
    aa->ticks[0][0] = 6; aa->vals[0][0] = 30; aa->ticks[0][1] = 80; aa->vals[0][1] = 110;
}

int main(void) {
    static char blob[1 << 20];

    /* ======= 1. a chain into the span's start and on from its end ======= */
    {
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        clip_setup(h);
        region_at(h, 0, 20, 1, 0);                       /* launched at 0: 5 passes */
        region_at(h, 20, 12, 1, 0);                      /* the span: carried on into... */
        region_at(h, 32, 8, 1, 0);
        region_at(h, 40, 20, 1, 0);                      /* ...and on from */
        region_at(h, 60, 4, 7, 2);
        play_pc(h, 64, g_a, &g_an);
        const int pc_live = g_pc;
        HX_ASSERT(pc_live == 1, "setup: live, the Program goes out once (the chain launches once)");
        HX_ASSERT(combine(h, 20, 32) == SONG_JOB_OK, "combined");
        song_rb_entry_t e;
        HX_ASSERT(ent(h, 1, 20, &e) && e.slot < 0 && e.len == 20, "one region over the span");
        const song_rg_t *r = cent(I, 1, 20);
        HX_ASSERT(r->e.cin == 1 && r->e.cq == 0 && r->e.ca == 0 && r->e.cb == 20, "the chain into its start, kept");   /* internal: cin cq ca cb */
        HX_ASSERT(r->e.cout == 1 && r->e.ce == 40 && r->e.c0 == 0, "the chain on from its end: 40 steps from its launch at 0");   /* internal: cout ce c0 */
        play_pc(h, 64, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), "it sounds as before: Iter from the chain's launch on both sides, the ratchet's hits across the start");
        HX_ASSERT(g_pc == pc_live, "the Program not sent again at either edge");
        HX_ASSERT(!cmp_cc(255, ST(64), 1), "pressure held across both edges");
        song_save_blob(I, blob);
        hx_destroy(h);
        h = fresh();
        I = (seq8_instance_t *)h->inst;
        song_load_blob(I, blob);
        r = cent(I, 1, 20);
        HX_ASSERT(r && r->e.cin == 1 && r->e.cb == 20 && r->e.cout == 1 && r->e.ce == 40 && r->e.c0 == 0, "loaded: the edges");   /* internal: cin cb cout ce c0 */
        play_pc(h, 64, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), "loaded, it sounds as before");
        hx_destroy(h);
    }

    /* ======= 2. no chain: the clip launched again at each edge ======= */
    {
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        clip_setup(h);
        I->tracks[1].clips[0].length = 6;                /* no region a whole number of passes: each launches */
        region_at(h, 0, 20, 1, 0);
        region_at(h, 20, 12, 1, 0);
        region_at(h, 32, 8, 1, 0);
        region_at(h, 40, 20, 1, 0);
        region_at(h, 60, 4, 7, 2);
        play_pc(h, 64, g_a, &g_an);
        HX_ASSERT(combine(h, 20, 32) == SONG_JOB_OK, "combined");
        const song_rg_t *r = cent(I, 1, 20);
        HX_ASSERT(r && !r->e.cin && !r->e.cout, "nothing kept: each edge launches");   /* internal: cin cout */
        play_pc(h, 64, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), "it sounds as before");
        HX_ASSERT(!cmp_cc(255, ST(64), 1), "pressure as before");
        hx_destroy(h);
    }

    /* ======= 3. pressure held into the same clip launched after a gap ======= */
    {
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        clip_setup(h);
        song_note(h, 1, 1, 0, 72);
        I->tracks[1].clips[1].program = 5;               /* (a Program that differs is refused) */
        region_at(h, 0, 8, 1, 1);                        /* the span: slot 1, then slot 0 */
        region_at(h, 8, 10, 1, 0);
        region_at(h, 22, 8, 1, 0);                       /* after a gap: slot 0 again */
        region_at(h, 30, 4, 7, 2);
        play_pc(h, 34, g_a, &g_an);
        HX_ASSERT(combine(h, 0, 8) == SONG_JOB_OK, "combined");
        HX_ASSERT(cent(I, 1, 0) && cent(I, 1, 0)->e.cat == 1, "the clip its last launch put on, kept");   /* internal: cat */
        play_pc(h, 34, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), "notes as before");
        HX_ASSERT(!cmp_cc(255, ST(34), 1), "pressure held into the same clip launched again, as before");
        hx_destroy(h);
    }

    /* ======= 4. Make unique's lane gives back as its source ======= */
    {
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 62); song_note(h, 7, 2, 0, 40);
        I->tracks[1].clips[0].length = 10;
        hx_set_param(h, "t1_pa_set", "0 cc:21 0 8000");
        hx_set_param(h, "t1_pa_set", "0 cc:21 100 15000");
        hx_set_param(h, "t1_pa_set", "0 cc:21 200 3000");
        const int id = pa_target_lookup(I, "cc:21");
        HX_ASSERT(id >= 0 && !((I->pa_knob_valid >> id) & 1u), "setup: no resting value recorded");
        region_at(h, 4, 20, 1, 0);
        hx_set_param(h, "song_split", "8");               /* (both halves linked) */
        wait_jobs(h);
        hx_set_param(h, "song_unique", "8");              /* its second half unique, entered 4 steps in */
        wait_jobs(h);
        keyf(h, "song_link", "%d %d %d", 4, 1, 1);        /* the first half: slot 1, no lane (gives back slot 0's at its launch) */
        hx_set_param(h, "song_link_done", "");
        region_at(h, 24, 4, 7, 2);
        song_rb_entry_t eu, e4;
        const song_rb_entry_t *u = ent(h, 1, 8, &eu) ? &eu : NULL;
        HX_ASSERT(u && u->slot < 0 && ent(h, 1, 4, &e4) && e4.slot >= 0, "setup: a link, then a unique half");
        const pa_entry_t *src = lane(I, 1, 0, "cc:21"), *cp = lane(I, 1, CLIP_HID0 + u->row, "cc:21");
        HX_ASSERT(src && cp, "setup: the copy has the lane");
        uint16_t rs = 0, rc = 0;
        HX_ASSERT(pa_rest_value(I, src, &rs) && pa_rest_value(I, cp, &rc) && rs == rc && rs == 8000,
                  "the copy gives back its source's first point");
        play_pc(h, 28, g_a, &g_an);
        HX_ASSERT(combine(h, 4, 8) == SONG_JOB_OK, "combined");
        play_pc(h, 28, g_b, &g_bn);
        HX_ASSERT(!cmp_cc(21, ST(28), 1), "the joined lane holds what the region before its lane gave back, as before");
        hx_destroy(h);
    }

    /* ======= 5. pressure held into the span's start: the region before it is
     * the same clip, launched again there (not carried on) — no release, so
     * the copy holds what it left until its own first point ======= */
    /* ======= 6. ...and across a gap inside the span: the same clip launched
     * again after it holds what it left until the launch, then jumps to its
     * first point (no glide across the gap) ======= */
    for (int sec = 5; sec <= 6; sec++) {
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        song_note(h, 1, 0, 0, 60); song_note(h, 7, 2, 0, 40);
        clip_t *c = &I->tracks[1].clips[0];
        c->ticks_per_step = 12; c->length = 5;          /* 60 ticks a pass */
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        at_auto_t *aa = at_w(I, &I->tracks[1], 0);
        HX_ASSERT(aa, "setup: a pressure lane");
        aa->pitch[0] = AT_LANE_CHAN; aa->count[0] = 3;
        if (sec == 5) { aa->ticks[0][0] = 8; aa->vals[0][0] = 58; }    /* its first point a little in */
        else          { aa->ticks[0][0] = 0; aa->vals[0][0] = 20; }    /* its first point on its first tick */
        aa->ticks[0][1] = 38; aa->vals[0][1] = 121; aa->ticks[0][2] = 50; aa->vals[0][2] = 90;
        if (sec == 5) {
            region_at(h, 0, 22, 1, 0);                   /* 8.8 passes: launched again at 22 */
            region_at(h, 22, 12, 1, 0);
            region_at(h, 34, 12, 1, 0);
            region_at(h, 48, 4, 7, 2);
        } else {
            region_at(h, 0, 8, 1, 0);
            region_at(h, 16, 8, 1, 0);                   /* after a gap: the same clip */
            region_at(h, 28, 4, 7, 2);
        }
        const int end = sec == 5 ? 52 : 32;
        play_pc(h, end, g_a, &g_an);
        HX_ASSERT(combine(h, sec == 5 ? 22 : 0, sec == 5 ? 34 : 16) == SONG_JOB_OK, "combined");
        play_pc(h, end, g_b, &g_bn);
        HX_ASSERT(!cmp_cc(255, ST(end), 1), sec == 5 ? "pressure held into the span's start, as before"
                                                     : "pressure held across the gap, then its first point, as before");
        hx_destroy(h);
    }

    /* ======= 7. a table groove playing the even steps early: across the
     * edges the clip carried on, so its notes went early there too ======= */
    /* ======= 8. the combined region combined again with the link before it:
     * the walk goes on across its kept edge (no pressure released there) ======= */
    /* ======= 9. ...and with the link after it: the new region starts where
     * the old one did, so it keeps the edge in ======= */
    for (int sec = 7; sec <= 9; sec++) {
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        clip_setup(h);
        song_note(h, 1, 0, 3, 65);
        if (sec == 7) {
            groove_t *g = &I->groove;
            memset(g->off, 0, sizeof g->off);
            g->kind = GROOVE_TABLE; g->base = 24; g->n_slots = 2;
            g->off[0] = (int16_t)(-6 * 16);              /* even steps six ticks early */
            g->amt = 100;
            /* (no ratchet: a hit written into a note moves with the groove
             * of the step it lands on, as Bake and Flatten write it) */
            I->tracks[1].clips[0].step_ratchet[3] = 0;
        }
        region_at(h, 0, 20, 1, 0);
        region_at(h, 20, 12, 1, 0);
        region_at(h, 32, 8, 1, 0);
        region_at(h, 40, 20, 1, 0);
        region_at(h, 60, 4, 7, 2);
        if (sec >= 8) {
            HX_ASSERT(combine(h, 20, 32) == SONG_JOB_OK, "combined once");
            HX_ASSERT(cent(I, 1, 20) && cent(I, 1, 20)->e.cin == 1, "its edge into it kept");   /* internal: cin */
        }
        play_pc(h, 64, g_a, &g_an);
        HX_ASSERT(combine(h, sec == 7 ? 20 : sec == 8 ? 0 : 20, sec == 7 ? 32 : sec == 8 ? 20 : 40) == SONG_JOB_OK,
                  sec == 7 ? "combined" : "combined again");
        if (sec == 9) {
            song_rb_entry_t e;
            HX_ASSERT(ent(h, 1, 20, &e) && cent(I, 1, 20)->e.cin == 1 && e.len == 40, "the edge in kept by the new region");   /* internal: cin */
        }
        play_pc(h, 64, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), sec == 7 ? "early across the edges, as before" : "combined again, it sounds as before");
        HX_ASSERT(!cmp_cc(255, ST(64), 1), sec == 7 ? "pressure as before" : "combined again: pressure held across the old edge, as before");
        hx_destroy(h);
    }

    /* ======= 10. a note ringing into the span from a live region with
     * Octave +1 (key 60, sounding 72), and the span's first note sounding 60
     * (key 48, Octave +1): live, the new note is another key and the
     * carried one rings to its gate. Combined, the span's note is baked to 60
     * — the carried note's KEY — and must not cut it either; then the same
     * with the octaves the other way (the carried note sounding 48 from key
     * 60, Octave -1, the span's baked note 60 from key 72) ======= */
    /* dir 0: into the span — Octave +1 (key 60, 72) into key 48, Octave +1
     *        (60): another key on the carried note's key; rings on.
     * dir 1: the same with Octave -1 (key 60, 48) into key 72, -1 (60).
     * dir 2: out of the span — Octave +1 (key 60, 72) into a live key 72,
     *        Octave -1 (60); rings on.
     * dir 3: into the span — key 60, Octave +1 (72) into key 72 with no
     *        Octave (72): another key on its pitch — live it is not struck
     *        again and the carried note rings on (keyed, not by its sound).
     * dir 4: out of the span — key 60, Octave +1 (72) into a live key 60
     *        with no Octave (60): the same key — live it ends the carried
     *        note there (keyed, not by its sound). */
    for (int dir = 0; dir < 5; dir++) {
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        song_note(h, 7, 2, 0, 40);
        clip_t *a = &I->tracks[1].clips[0], *b = &I->tracks[1].clips[1];
        static const int bkey[5] = { 48, 72, 72, 72, 60 }, aoct[5] = { 1, -1, 1, 1, 1 }, boct[5] = { 1, -1, -1, 0, 0 };
        a->note_count = 0;
        clip_insert_note(a, 12 * 24, 8 * 24, 60, 100);   /* step 12, eight steps: past its region's end */
        clip_build_steps_from_notes(a);
        a->pfx_params.octave_shift = aoct[dir];
        b->note_count = 0;
        clip_insert_note(b, 0, 2 * 24, bkey[dir], 100);
        clip_insert_note(b, 8 * 24, 2 * 24, 50, 100);
        clip_build_steps_from_notes(b);
        b->pfx_params.octave_shift = boct[dir];
        const int out = dir == 2 || dir == 4;
        if (out) {
            region_at(h, 0, 16, 1, 0);
            region_at(h, 16, 16, 1, 0);                  /* the span: two regions of slot 0 */
            region_at(h, 32, 16, 1, 1);                  /* the live region after it */
        } else {
            region_at(h, 0, 16, 1, 0);
            region_at(h, 16, 16, 1, 1);                  /* the span: two regions of slot 1 */
            region_at(h, 32, 16, 1, 1);
        }
        region_at(h, 48, 4, 7, 2);
        play_pc(h, 52, g_a, &g_an);
        const uint32_t edge = out ? 32 : 16, ends = dir == 4 ? edge : edge + 4;
        {   /* control: live, the carried note ends at its gate (four steps on), or — the same key — at the edge */
            int off = -1;
            const uint8_t carried = dir == 1 ? 48 : 72;
            for (int i = 0; i < g_an; i++) if (g_a[i].kind == 3 && g_a[i].a == carried && g_a[i].tick >= ST(edge) && off < 0) off = (int)g_a[i].tick;
            char m[96];
            snprintf(m, sizeof m, "control %d: live, the carried %u ends at tick %d (step %u is %u)", dir, carried, off, ends, ST(ends));
            HX_ASSERT(off == (int)ST(ends), m);
        }
        HX_ASSERT(combine(h, out ? 0 : 16, out ? 16 : 32) == SONG_JOB_OK, "combined");
        play_pc(h, 52, g_b, &g_bn);
        static const char *const what[5] = { "Octave +1: the carried note rings on, as before", "Octave -1: the carried note rings on, as before",
                                             "out of the span: the carried note rings on, as before",
                                             "another key on its pitch: the carried note rings on, as before",
                                             "out of the span, the same key: the carried note ends there, as before" };
        HX_ASSERT(!cmp_onoff(1), what[dir]);
        hx_destroy(h);
    }

    /* ======= 11. a pitch two keys held, ringing out of the span: key 60
     * (harmony +12: 60, 72) struck, then key 72 (72, 84) — 72 not struck
     * again, held by key 72 once key 60 ends. The copy's one note of 72 was
     * struck by key 60 and held last by key 72; past the span a live key 72
     * ends it, as live (key 72's note, not key 60's) ======= */
    {
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        song_note(h, 7, 2, 0, 40);
        clip_t *a = &I->tracks[1].clips[0], *b = &I->tracks[1].clips[1];
        a->note_count = 0;
        clip_insert_note(a, 8 * 24, 2 * 24, 60, 100);
        clip_insert_note(a, 9 * 24, 12 * 24, 72, 100);  /* rings past its region's end, to step 21 */
        clip_build_steps_from_notes(a);
        a->pfx_params.harmonize_1 = 12;
        b->note_count = 0;
        clip_insert_note(b, 1 * 24, 2 * 24, 72, 100);
        clip_build_steps_from_notes(b);
        region_at(h, 0, 16, 1, 0);
        region_at(h, 16, 16, 1, 0);                      /* the span */
        region_at(h, 32, 16, 1, 1);                      /* live after it: key 72 at step 33 */
        region_at(h, 48, 4, 7, 2);
        play_pc(h, 52, g_a, &g_an);
        int off = -1;
        for (int i = 0; i < g_an; i++) if (g_a[i].kind == 3 && g_a[i].a == 84 && g_a[i].tick >= ST(32) && off < 0) off = (int)g_a[i].tick;
        HX_ASSERT(off == (int)ST(33), "control: live, key 72 ends the carried key-72 note at step 33");
        HX_ASSERT(combine(h, 0, 16) == SONG_JOB_OK, "combined");
        play_pc(h, 52, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), "a pitch two keys held, out of the span: the key that held it last ends it, as before");
        hx_destroy(h);
    }

    /* ======= 12. played from inside a chain: a link its clip carries
     * straight on into counts its passes (Iter) from the chain's launch, as
     * the song playing to it does — not from where the play began, nor from
     * the region's start (a clip of four steps, Iter 1:2 on its first: which
     * pass sounds it tells the count) ======= */
    {
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        song_note(h, 7, 2, 0, 40);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 2, 64);
        I->tracks[1].clips[0].length = 4;
        I->tracks[1].clips[0].step_iter[0] = 2 << 4 | 1;    /* 1:2 */
        region_at(h, 0, 4, 1, 0);
        region_at(h, 4, 12, 1, 0);                       /* carried straight on into */
        region_at(h, 16, 4, 7, 2);
        play_pc(h, 16, g_a, &g_an);
        int ref[16] = { 0 };
        for (int k = 0; k < g_an; k++) if (!g_a[k].kind && g_a[k].tick % 24 == 0 && g_a[k].tick / 24 < 16) ref[g_a[k].tick / 24] = g_a[k].a;
        HX_ASSERT(ref[2] == 64 && ref[0] != ref[4] && ref[8] == ref[0], "control: from the start, Iter 1:2 every other pass of the chain");
        /* from step 6 */
        hx_clear_capture(h); g_seen = 0; g_bn = 0;
        song_play_from(h, 6);
        while (I->playing && song_now(h) < ST(10)) { hx_render(h, 1); drain(g_b, &g_bn, song_now(h) ? song_now(h) - 1 : 0); }
        hx_set_param(h, "transport", "stop");
        for (int k = 0; k < 64; k++) hx_render(h, 1);
        int got[10] = { 0 };
        for (int k = 0; k < g_bn; k++) if (!g_b[k].kind && g_b[k].tick % 24 == 0 && g_b[k].tick / 24 < 10) got[g_b[k].tick / 24] = g_b[k].a;
        char m[200];
        snprintf(m, sizeof m, "played from step 6, steps 6..15: %d %d %d %d %d %d %d %d %d %d; from the start %d %d %d %d %d %d %d %d %d %d",
                 got[0], got[1], got[2], got[3], got[4], got[5], got[6], got[7], got[8], got[9],
                 ref[6], ref[7], ref[8], ref[9], ref[10], ref[11], ref[12], ref[13], ref[14], ref[15]);
        for (int k = 0; k < 10; k++) HX_ASSERT(got[k] == ref[6 + k], m);
        hx_destroy(h);
    }

    /* ======= 13. a drum lane's ratchet hit and a note of the lane on one
     * tick: playback fires the hit it scheduled first, then the note, so the
     * note's gate is the one that ends the lane's sound — combined, too
     * (the note before the ratchet's in the clip, so the order is not the
     * clip's) ======= */
    {
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        song_note(h, 7, 2, 0, 40);
        hx_set_param(h, "t2_l0_note_add", "0 100 6");    /* (track 2 a drum track) */
        drum_lane_t *ln = dl_w(I, I->tracks[2].drum_clips[0], 1);
        HX_ASSERT(ln, "setup: a lane");
        clip_t *dl = &ln->clip;
        dl->note_count = 0; dl->length = 2; dl->ticks_per_step = 24;
        clip_insert_note(dl, 12, 30, ln->midi_note, 100);     /* first in the clip: mid-step, a long note */
        clip_insert_note(dl, 0, 6, ln->midi_note, 100);       /* then a ratchet of 2: its second hit on tick 12 */
        clip_build_steps_from_notes(dl);
        dl->step_ratchet[0] = 2;
        region_at(h, 0, 4, 2, 0);
        region_at(h, 4, 4, 2, 0);
        region_at(h, 8, 4, 7, 2);
        play_pc(h, 12, g_a, &g_an);
        HX_ASSERT(combine(h, 0, 4) == SONG_JOB_OK, "combined");
        play_pc(h, 12, g_b, &g_bn);
        HX_ASSERT(!cmp_onoff(1), "a ratchet hit and a note on one tick: the note's gate, as before");
        hx_destroy(h);
    }

    /* ======= 14. one drum lane, another note in each region: live, the
     * second region's hit on the lane ends the note the first left ringing
     * on it. Combined, the two notes are two lanes of the one clip (its
     * effects live, Josh 2026-12-01): a seam inside the span is gone, so the
     * first note rings on to its own end — and what follows the span sounds
     * as it did ======= */
    for (int v = 0; v < 2; v++) {   /* v 1: the note itself let go, its lane's longer Gate still sounding it (its off queued) */
        hx_t *h = fresh();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        song_note(h, 7, 2, 0, 40);
        hx_set_param(h, "t2_l0_note_add", "0 100 6");    /* (track 2 a drum track) */
        for (int c = 0; c < 2; c++) {
            drum_lane_t *ln = dl_w(I, I->tracks[2].drum_clips[c], 1);
            HX_ASSERT(ln, "setup: a lane");
            ln->midi_note = c ? 50 : 37;
            clip_t *dl = &ln->clip;
            dl->note_count = 0; dl->length = 4; dl->ticks_per_step = 24;
            if (c) clip_insert_note(dl, 3 * 24, 12, ln->midi_note, 100);
            else if (v) { clip_insert_note(dl, 3 * 24 + 20, 1, ln->midi_note, 100); ln->pfx_params.gate_time = 400; }   /* (let go on tick 96, sounding on to its Gate) */
            else clip_insert_note(dl, 3 * 24, 4 * 24, ln->midi_note, 100);      /* slot 0's: step 3, rings past the region */
            if (c) clip_insert_note(dl, 0, 12, ln->midi_note, 100);              /* slot 1's: on its first step */
            clip_build_steps_from_notes(dl);
        }
        region_at(h, 0, 4, 2, 0);
        region_at(h, 4, 4, 2, 1);
        region_at(h, 8, 4, 7, 2);
        play_pc(h, 12, g_a, &g_an);
        int off = -1;
        for (int k = 0; k < g_an; k++) if (g_a[k].kind == 3 && g_a[k].a == 37 && off < 0) off = (int)g_a[k].tick;
        /* (v 1: the hit is another pitch — it brings forward only its own
         * pitch's queued note-off, so the first note sounds on to its Gate) */
        { char m[120]; snprintf(m, sizeof m, "control %d: live, the note on the lane ends at %d", v, off); HX_ASSERT(off == (int)(v ? 140 : ST(4)), m); }
        HX_ASSERT(combine(h, 0, 4) == SONG_JOB_OK, "combined");
        play_pc(h, 12, g_b, &g_bn);
        {
            int off2 = -1, bad = 0;
            for (int k = 0; k < g_bn; k++) if (g_b[k].kind == 3 && g_b[k].a == 37 && off2 < 0) off2 = (int)g_b[k].tick;
            char m[120]; snprintf(m, sizeof m, "%d: combined, the first note rings on to its own end (%d)", v, off2);
            HX_ASSERT(off2 == (int)(v ? 140 : 3 * 24 + 4 * 24), m);
            /* after the span: the same */
            for (int k = 0; k < g_an; k++) if (g_a[k].tick >= ST(8) && (g_a[k].kind == 0 || g_a[k].kind == 3)) {
                int hit = 0;
                for (int q = 0; q < g_bn && !hit; q++) hit = g_b[q].tick == g_a[k].tick && g_b[q].kind == g_a[k].kind && g_b[q].a == g_a[k].a;
                bad += !hit;
            }
            HX_ASSERT(!bad, "one lane, two notes: after the span, as before");
        }
        hx_destroy(h);
    }

    printf("PASS: song combine edges (a chain into and on from the span, Iter, ratchet hits, the Program, pressure, save / load; "
           "no chain; pressure held after a gap; Make unique's give-back; pressure held into the span and across a gap in it; a table groove's early notes at the edges; combined again; a carried note's key struck baked; the key that held a pitch last; played from inside a chain; a ratchet hit and a note on one tick; one drum lane, two notes)\n");
    return 0;
}
