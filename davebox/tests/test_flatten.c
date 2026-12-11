/* tests/test_flatten.c — the flatten engine (seq8_flatten.c) as Combine runs
 * it (song_combine "a b": the regions over a range, every track of them,
 * walked into one copy), the cases a random song does not reach:
 *   1. a looping link, a unique region and a split's right half (an offset):
 *      one region, first start to last end, looping its span from its top, on
 *      a row of its own; the old rows let go, nothing held; it plays as the
 *      regions did
 *   2. a harmony landing on a pitch still sounding: struck once, as playback
 *      strikes it
 *   3. save and load after a Combine over 556 steps: the one region and its
 *      long clip back, playing the same
 *   4. a song reset during a Combine: nothing left held, nothing built
 *   5. echoes across regions: a tail rings into the next region, and the
 *      region playing when a note strikes decides whether it drops them
 *      (Retrig) — every combination
 *   6. a Program unset on a region before one that sets it: refused
 *      (PROGRAM); set, then unset: combined, the Program kept
 *   7. a drum lane written in (the regions' lane effects differ: the copy is
 *      baked) ends its notes where playback did: at the note's gate or the
 *      lane's own (300 %: 36 ticks), the later; a Gate below 100 % (30 %) not
 *      lengthened by the lane's own
 *   8. a drum lane with echoes, written in: they sound as they did, not twice
 *   9. arpeggios written in (the regions' SEQ ARP step patterns differ: the
 *      copy is baked) play as playback plays them: a phrase starts on the
 *      note (Sync off) or the boundary (on), and the arpeggio's held-back
 *      notes go out in order at a region's end
 * Whole-track Flatten's own cases went with it (its refusal of a linked
 * region, a track with nothing on it, Flatten Song); what Combine shares with
 * it is pinned in test_song_combine.c (several tracks at once, only with the
 * transport stopped, a differing Program or Conductor refused whole, an edit
 * while the copies are built refused). */
#include "unroll_fuzz.h"

static song_rb_entry_t g_rg[SONG_RB_MAX];
static song_rb_region_t g_sr[SONG_RB_MAX];
static int ons(const ev_t *e, int n) { int c = 0; for (int i = 0; i < n; i++) c += !e[i].kind; return c; }
/* a region of one step on track 7 at `at`, so the song runs to there */
static void tail_at(hx_t *h, int at) {
    hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
    HX_ASSERT(sv_link_len(h, at, 7, 1, 1) == SONG_JOB_OK, "setup: the song's end");
}
static uint64_t held(const seq8_instance_t *I) {
    uint64_t m = 0;
    for (int t = 0; t < SONG_TRACKS; t++) m |= I->song.hold[t];   /* internal: rows held for a job under way have no read-back */
    return m;
}
/* a combined copy's baked mark (song_edge_t.bk), -1 no entry */
static int ent_bk(const seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++) if (song_st(&I->song, t, i) == start) return I->song.rg[t][i].e.bk;   /* internal: bk (a combined copy baked) has no read-back */
    return -1;
}
/* track t's copy at step start: its clip (in its hidden row), or NULL */
static const clip_t *copy_clip(hx_t *h, int t, uint32_t start, song_rb_entry_t *e) {
    if (song_entry_at(h, t, start, e) < 0 || e->slot >= 0) return NULL;
    return &((seq8_instance_t *)h->inst)->tracks[t].clips[CLIP_HID0 + e->row];
}

int main(void) {
    /* ---- 1. the regions become one ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 5, 62);
        song_note(h, 1, 1, 2, 64);
        HX_ASSERT(sv_link_len(h, 4, 1, 0, 32) == SONG_JOB_OK, "setup: a looping link");
        HX_ASSERT(sv_link_len(h, 40, 1, 1, 16) == SONG_JOB_OK && sv_unique(h, 40) == SONG_JOB_OK, "setup: a unique region");
        HX_ASSERT(sv_link_len(h, 60, 1, 0, 24) == SONG_JOB_OK && sv_split(h, 64) == SONG_JOB_OK
                  && sv_clr(h, 60, 64) == SONG_JOB_OK, "setup: a split's right half, alone");
        tail_at(h, 84);
        {
            static song_rb_entry_t l[SONG_RB_MAX];
            const int n = song_entries(h, 1, l);
            HX_ASSERT(n == 3 && l[0].start == 4 && l[0].slot == 0 && l[1].start == 40 && l[1].slot < 0
                      && l[2].start == 64 && l[2].len == 20 && l[2].off == 4 && l[2].slot == 0,
                      "control: a link, a copy, a link with an offset");
        }
        const uint64_t old = song_track_rows(&inst->song, 1);   /* internal: the hidden rows a track holds have no read-back */
        HX_ASSERT(old, "control: the unique region holds a row");
        play(h, 84, g_a, &g_an);
        HX_ASSERT(sv_combine(h, 4, 64) == SONG_JOB_OK, "combined");
        hx_set_param(h, "song_undo_drop", "");          /* (an undo step keeps the rows it names) */
        song_rb_entry_t r;
        HX_ASSERT(song_entries(h, 1, g_rg) == 1 && copy_clip(h, 1, 4, &r), "one region, a copy");
        HX_ASSERT(r.start == 4 && r.len == 80 && r.loop && !r.off, "first start to last end, looping its span from its top");
        HX_ASSERT(!((old >> r.row) & 1u), "...on a row of its own");
        for (int h2 = 0; h2 < SONG_ROWS; h2++)
            if ((old >> h2) & 1u) HX_ASSERT(!inst->tracks[1].clips[CLIP_HID0 + h2].note_count, "the old rows let go");
        HX_ASSERT(!held(inst), "nothing left held");
        play(h, 84, g_b, &g_bn);
        HX_ASSERT(ons(g_a, g_an) > 4 && !cmp_notes(1), "it plays as the regions did");
        hx_destroy(h);
    }

    /* ---- 2. a harmony on a pitch still sounding: struck once ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        /* clip 0: 60 long; clip 1: 62 with a harmony -2 = 60, while the
         * first 60 still sounds */
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t1_c1_step_0_toggle", "62 100");
        clip_t *c0 = &inst->tracks[1].clips[0], *c1 = &inst->tracks[1].clips[1];
        c0->notes[0].gate = (uint16_t)(ST(20)); clip_build_steps_from_notes(c0);
        c1->pfx_params.harmonize_1 = -2;
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 4) == SONG_JOB_OK && sv_link_len(h, 4, 1, 1, 8) == SONG_JOB_OK, "setup");
        tail_at(h, 24);
        play(h, 24, g_a, &g_an);
        HX_ASSERT(sv_combine(h, 0, 4) == SONG_JOB_OK, "combined");
        play(h, 24, g_b, &g_bn);
        int a60 = 0, b60 = 0;
        for (int i = 0; i < g_an; i++) a60 += !g_a[i].kind && g_a[i].a == 60;
        for (int i = 0; i < g_bn; i++) b60 += !g_b[i].kind && g_b[i].a == 60;
        HX_ASSERT(a60 == 1, "control: playback strikes 60 once (the harmony lands on it sounding)");
        HX_ASSERT(b60 == 1 && !cmp_notes(1), "combined: struck once too");
        hx_destroy(h);
    }

    /* ---- 3. save and load ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 7, 65);
        song_note(h, 1, 1, 0, 61);
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 256) == SONG_JOB_OK && sv_link_len(h, 256, 1, 1, 300) == SONG_JOB_OK, "setup");
        tail_at(h, 556);
        HX_ASSERT(sv_combine(h, 0, 256) == SONG_JOB_OK, "combined");
        song_rb_entry_t r;
        HX_ASSERT(song_entries(h, 1, g_rg) == 1 && copy_clip(h, 1, 0, &r) && r.len == 556, "control: one long region");
        play(h, 556, g_a, &g_an);
        song_save_blob(inst, song_blob);
        hx_destroy(h);
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_load_blob(inst, song_blob);
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        const clip_t *cl = copy_clip(h, 1, 0, &r);
        HX_ASSERT(song_entries(h, 1, g_rg) == 1 && cl && r.len == 556, "loaded: one region");
        HX_ASSERT(cl->ext && (uint32_t)cl->length * cl->ticks_per_step >= ST(556), "...its long clip whole");
        play(h, 556, g_b, &g_bn);
        HX_ASSERT(!cmp_notes(1), "...and it plays the same");
        hx_destroy(h);
    }

    /* ---- 4. a song reset mid-Combine ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 62);
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 300) == SONG_JOB_OK && sv_link_len(h, 300, 1, 1, 300) == SONG_JOB_OK, "setup");
        hx_set_param(h, "song_combine", "0 300");
        for (int k = 0; k < 6; k++) hx_render(h, 1);
        HX_ASSERT(song_jobs_busy(inst), "control: still building");
        hx_set_param(h, "song_clear", "1");
        for (int k = 0; k < 40; k++) hx_render(h, 1);
        HX_ASSERT(!song_regions(h, g_sr) && !song_entries(h, 1, g_rg) && !held(inst) && !song_jobs_busy(inst),
                  "cleared: no regions, nothing held, no Combine");
        hx_destroy(h);
    }

    /* ---- 5. echoes across regions: a tail rings into the next region, and
     * the region playing when a note strikes decides whether it drops them
     * (Retrig) — every combination ---- */
    for (int rtA = 0; rtA <= 1; rtA++) for (int rtB = 0; rtB <= 1; rtB++) for (int pB = 60; pB <= 62; pB += 2) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t1_c0_step_3_toggle", "60 100");
        char v[16]; snprintf(v, sizeof v, "%d 100", pB);
        hx_set_param(h, "t1_c1_step_2_toggle", v);
        clip_t *c0 = &inst->tracks[1].clips[0], *c1 = &inst->tracks[1].clips[1];
        c0->length = 4; c1->length = 4;
        c0->pfx_params.repeat_times = 2; c0->pfx_params.delay_level = 100; c0->pfx_params.delay_time_idx = 11;   /* 1/4: 96 ticks */
        c0->pfx_params.delay_retrig = rtA;
        c1->pfx_params.delay_retrig = rtB; c1->pfx_params.velocity_offset = -5;
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 4) == SONG_JOB_OK && sv_link_len(h, 4, 1, 1, 12) == SONG_JOB_OK, "setup");
        tail_at(h, 16);
        play(h, 16, g_a, &g_an);
        HX_ASSERT(sv_combine(h, 0, 4) == SONG_JOB_OK && song_entries(h, 1, g_rg) == 1, "combined");
        play(h, 16, g_b, &g_bn);
        char m[96]; snprintf(m, sizeof m, "echoes across regions: Retrig %d then %d, pitch %d: as played", rtA, rtB, pB);
        HX_ASSERT(ons(g_a, g_an) >= 2 && !cmp_notes(1), m);
        hx_destroy(h);
    }

    /* ---- 6. a Program unset on a region before one that sets it: refused ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 62);
        inst->tracks[1].clips[1].program = 5;
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 16) == SONG_JOB_OK && sv_link_len(h, 16, 1, 1, 16) == SONG_JOB_OK, "setup");
        HX_ASSERT(sv_combine(h, 0, 16) == SONG_JOB_PROGRAM && song_entries(h, 1, g_rg) == 2,
                  "unset, then set: refused (the set one would move to the start)");
        HX_ASSERT(!held(inst), "...nothing held");
        hx_destroy(h);
    }
    {   /* ...set, then unset: fine (unset sends nothing, the one before stays) */
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 62);
        inst->tracks[1].clips[0].program = 5;
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 16) == SONG_JOB_OK && sv_link_len(h, 16, 1, 1, 16) == SONG_JOB_OK, "setup");
        song_rb_entry_t r;
        const int err = sv_combine(h, 0, 16);
        const clip_t *cl = copy_clip(h, 1, 0, &r);
        HX_ASSERT(err == SONG_JOB_OK && song_entries(h, 1, g_rg) == 1 && cl && cl->program == 5,
                  "set, then unset: combined, the Program kept");
        hx_destroy(h);
    }

    /* ---- 7. a drum lane written in ends its notes where playback did: at
     * the note's gate or the lane's own (300 %: 36 ticks), the later; and a
     * Gate below 100 % (30 %) not lengthened by the one lane's own ---- */
    for (int gt12 = 30; gt12 <= 300; gt12 += 270) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        hx_set_param(h, "t2_l3_note_add", "0 100 6");   /* track 3 a drum track; clip 0, lane 3: a note at 0, gate 6 */
        drum_lane_t *a = inst->tracks[2].drum_clips[0]->lane_p[3];
        drum_lane_t *b = dl_w(inst, inst->tracks[2].drum_clips[1], 3);
        clip_insert_note(&b->clip, 0, 6, inst->tracks[2].drum_lane_note[3], 100); clip_build_steps_from_notes(&b->clip);
        if (gt12 < 100) {                                /* short Gate on long notes: 40 ticks x 30 % */
            a->clip.notes[0].gate = 40; clip_build_steps_from_notes(&a->clip);
            b->clip.notes[0].gate = 40; clip_build_steps_from_notes(&b->clip);
        }
        a->pfx_params.gate_time = gt12;                  /* clip 0's lane: long, or short */
        b->pfx_params.gate_time = gt12 < 100 ? gt12 : 100;
        b->pfx_params.velocity_offset = -10;            /* clip 1's: its own, so the lane is written in */
        HX_ASSERT(sv_link_len(h, 0, 2, 0, 16) == SONG_JOB_OK && sv_link_len(h, 16, 2, 1, 16) == SONG_JOB_OK, "setup");
        tail_at(h, 32);
        play(h, 32, g_a, &g_an);
        HX_ASSERT(sv_combine(h, 0, 16) == SONG_JOB_OK && song_entries(h, 2, g_rg) == 1, "combined");
        HX_ASSERT(ent_bk(inst, 2, 0) > 0, "...baked (the lanes' effects differ)");
        play(h, 32, g_b, &g_bn);
        int na = 0, nb = 0, same = 1;
        uint32_t oa[64], ob[64];
        for (int i = 0; i < g_an; i++) if (g_a[i].kind == 3 && g_a[i].a == inst->tracks[2].drum_lane_note[3] && na < 64) oa[na++] = g_a[i].tick;
        for (int i = 0; i < g_bn; i++) if (g_b[i].kind == 3 && g_b[i].a == inst->tracks[2].drum_lane_note[3] && nb < 64) ob[nb++] = g_b[i].tick;
        for (int i = 0; i < na && i < nb; i++) same &= oa[i] + 1 >= ob[i] && ob[i] + 1 >= oa[i];   /* (a Gate's own length is samples: within a tick) */
        if (getenv("FL12")) { for (int i = 0; i < na; i++) printf(" a%u", oa[i]); printf("\n"); for (int i = 0; i < nb; i++) printf(" b%u", ob[i]); printf("\n"); }
        char m12[96]; snprintf(m12, sizeof m12, "a drum note ends where it did (Gate %d %%: first off %u, combined %u)", gt12, na ? oa[0] : 0, nb ? ob[0] : 0);
        HX_ASSERT(na >= 2 && (gt12 < 100 || oa[0] >= 36) && na == nb && same, m12);
        HX_ASSERT(!cmp_notes(1), "...its note-ons too");
        hx_destroy(h);
    }
    /* ---- 8. a drum lane with echoes, written in: they sound as they did,
     * not twice ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        hx_set_param(h, "t2_l3_note_add", "0 100 6");
        drum_lane_t *a = inst->tracks[2].drum_clips[0]->lane_p[3];
        drum_lane_t *b = dl_w(inst, inst->tracks[2].drum_clips[1], 3);
        clip_insert_note(&b->clip, 0, 6, inst->tracks[2].drum_lane_note[3], 100); clip_build_steps_from_notes(&b->clip);
        for (drum_lane_t *x = a; x; x = x == a ? b : NULL) {
            x->pfx_params.repeat_times = 3; x->pfx_params.delay_level = 100; x->pfx_params.delay_time_idx = 10;
        }
        b->pfx_params.velocity_offset = -10;          /* written in */
        HX_ASSERT(sv_link_len(h, 0, 2, 0, 32) == SONG_JOB_OK && sv_link_len(h, 32, 2, 1, 32) == SONG_JOB_OK, "setup");
        tail_at(h, 64);
        play(h, 64, g_a, &g_an);
        HX_ASSERT(sv_combine(h, 0, 32) == SONG_JOB_OK && song_entries(h, 2, g_rg) == 1 && ent_bk(inst, 2, 0) > 0, "combined, baked");
        play(h, 64, g_b, &g_bn);
        char m[80]; snprintf(m, sizeof m, "drum echoes written in: as played (%d / %d)", ons(g_a, g_an), ons(g_b, g_bn));
        HX_ASSERT(ons(g_a, g_an) > 4 && ons(g_a, g_an) == ons(g_b, g_bn), m);
        hx_destroy(h);
    }
    /* ---- 9. arpeggios written in play as playback plays them: a phrase
     * starts on the note (Sync off) or the boundary (on), and the arpeggio's
     * held-back notes go out in order at a region's end ---- */
    for (int sync = 0; sync <= 1; sync++) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        for (int c = 0; c < 2; c++) {
            char k[48]; snprintf(k, sizeof k, "t1_c%d_step_0_toggle", c); hx_set_param(h, k, "60 100");
            clip_t *cl = &inst->tracks[1].clips[c];
            cl->note_count = 0; cl->length = 5; cl->ticks_per_step = 12; cl->pfx_params.gate_time = 171;
            clip_insert_note(cl, 30, 30, 60, 100); clip_insert_note(cl, 56, 7, 64, 100);
            clip_build_steps_from_notes(cl);
            cl->pfx_params.seq_arp_style = 1; cl->pfx_params.seq_arp_rate = 1; cl->pfx_params.seq_arp_gate = 41;
            cl->pfx_params.seq_arp_sync = sync;
            if (c) {
                cl->pfx_params.velocity_offset = -10;
                /* a step pattern of its own (its Steps off: unheard) —
                 * automation cannot carry it, so the copy is baked */
                cl->pfx_params.seq_arp_step_vel[7] = (uint8_t)(cl->pfx_params.seq_arp_step_vel[7] ^ 1);
            }
        }
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 16) == SONG_JOB_OK && sv_link_len(h, 16, 1, 1, 8) == SONG_JOB_OK, "setup");
        tail_at(h, 24);
        play(h, 24, g_a, &g_an);
        HX_ASSERT(sv_combine(h, 0, 16) == SONG_JOB_OK && ent_bk(inst, 1, 0) > 0, "combined, baked");
        play(h, 24, g_b, &g_bn);
        char m[80]; snprintf(m, sizeof m, "arpeggio written in, Sync %d: as played", sync);
        HX_ASSERT(ons(g_a, g_an) > 8 && !cmp_notes(1), m);
        hx_destroy(h);
    }
    printf("PASS: flatten (Combine: one region from a link, a copy and an offset; a harmony on a sounding pitch; "
           "save / load of a long one; a reset mid-Combine; echoes across regions under each Retrig; a late Program refused; "
           "a drum note's end; drum echoes written in; arpeggios written in)\n");
    return 0;
}
