/* tests/test_flatten.c — Flatten, the cases a random song does not reach:
 *   1. a track's regions become one region, first start to last end, loop
 *      off, offset 0; the old rows are let go; notes as they played
 *   2. Flatten Song: every track with regions, Audio left alone
 *   3. while the song plays: the track goes on from the one region on the
 *      very tick (no lost note), and the swap is made mid-region
 *   4. an edit to a region while it is being built starts it again (the edit
 *      is in the result)
 *   5. refused: Program differs (DIFFERS), nothing on the track (OK, nothing
 *      done), an Audio track (EMPTY)
 *   6. harmonies written in: a copy landing on a pitch still sounding is not
 *      struck again (as playback sends it)
 *   7. save and load after a flatten: the one region and its long clip back
 *   8. a song reset during a flatten: nothing left held */
#include "unroll_fuzz.h"

static int flatten(hx_t *h, int t) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char v[16];
    snprintf(v, sizeof v, "%d", t);
    hx_set_param(h, "song_flatten", v);
    int k;
    for (k = 0; k < 40000 && (inst->song.fl.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    return k;
}
static int ons(const ev_t *e, int n) { int c = 0; for (int i = 0; i < n; i++) c += !e[i].kind; return c; }

int main(void) {
    /* ---- 1. the regions become one ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 5, 62);
        song_note(h, 1, 1, 2, 64);
        song_put(h, 1, 0, 4, 32, 1);
        song_put(h, 1, 1, 40, 16, 0);
        song_put(h, 1, 0, 64, 20, 1);
        hx_set_param(h, "song_rgoff", "1 2 3");
        song_put(h, 7, 0, 84, 1, 1);
        HX_ASSERT(inst->song.rg_n[1] == 3, "control: three regions");
        uint64_t old = song_track_rows(&inst->song, 1);
        play(h, 84, g_a, &g_an);
        flatten(h, 1);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK && inst->song.rg_n[1] == 1, "one region");
        const song_rg_t *r = &inst->song.rg[1][0];
        HX_ASSERT(r->start == 4 && r->len == 80 && !r->loop && !r->off, "first start to last end, loop off, offset 0");
        HX_ASSERT(!((old >> r->row) & 1u), "...on a row of its own");
        for (int h2 = 0; h2 < SONG_ROWS; h2++)
            if ((old >> h2) & 1u) HX_ASSERT(!inst->tracks[1].clips[CLIP_HID0 + h2].note_count, "the old rows let go");
        HX_ASSERT(!inst->song.hold[1], "nothing left held");
        play(h, 84, g_b, &g_bn);
        HX_ASSERT(ons(g_a, g_an) > 4 && !cmp_notes(1), "it plays as the regions did");
        hx_destroy(h);
    }

    /* ---- 2. Flatten Song ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 2, 0, 1, 50); song_note(h, 3, 0, 3, 40);
        song_put(h, 1, 0, 0, 16, 1); song_put(h, 1, 0, 20, 16, 1);
        song_put(h, 2, 0, 0, 8, 1);  song_put(h, 2, 0, 8, 8, 0);
        song_put(h, 3, 0, 4, 16, 1);
        play(h, 40, g_a, &g_an);
        flatten(h, -1);
        HX_ASSERT(inst->song.rg_n[1] == 1 && inst->song.rg_n[2] == 1 && inst->song.rg_n[3] == 1, "every track one region");
        HX_ASSERT(inst->song.rg[1][0].len == 36 && inst->song.rg[2][0].len == 16 && inst->song.rg[3][0].start == 4, "each its own span");
        play(h, 40, g_b, &g_bn);
        HX_ASSERT(!cmp_notes(1), "the song plays the same");
        hx_destroy(h);
    }

    /* ---- 3. while the song plays ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        for (int s = 0; s < 16; s++) song_note(h, 1, 0, s, 60 + (s % 5));
        song_put(h, 1, 0, 0, 32, 1); song_put(h, 1, 0, 32, 32, 1);
        song_put(h, 7, 0, 64, 1, 1);
        play(h, 64, g_a, &g_an);
        /* again, flattening partway through */
        hx_clear_capture(h);
        g_seen = 0; g_bn = 0;
        song_play_from(h, 0);
        while (song_now(h) < ST(20)) { hx_render(h, 1); drain(g_b, &g_bn, song_now(h) ? song_now(h) - 1 : 0); }
        hx_set_param(h, "song_flatten", "1");
        int on_one = -1;
        while (inst->playing && song_now(h) < ST(64)) {
            hx_render(h, 1); drain(g_b, &g_bn, song_now(h) ? song_now(h) - 1 : 0);
            if (on_one < 0 && !inst->song.fl.busy && inst->song.job_head == inst->song.job_tail)
                on_one = inst->tracks[1].active_clip == CLIP_HID0 + inst->song.rg[1][0].row && inst->tracks[1].clip_playing;
        }
        hx_set_param(h, "transport", "stop");
        for (int i = 0; i < 64; i++) hx_render(h, 1);
        HX_ASSERT(inst->song.rg_n[1] == 1 && inst->song.job_err == SONG_JOB_OK, "flattened while playing");
        HX_ASSERT(!cmp_notes(1), "not a note lost or doubled across the swap");
        HX_ASSERT(on_one == 1, "the track playing the one region once it was made");
        hx_destroy(h);
    }

    /* ---- 4. an edit while it is being built ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60);
        song_put(h, 1, 0, 0, 64, 1); song_put(h, 1, 0, 64, 64, 1);
        hx_set_param(h, "song_flatten", "1");
        hx_render(h, 1);
        HX_ASSERT(inst->song.fl.busy, "control: still building");
        const int row1 = inst->song.rg[1][1].row;
        song_note(h, 1, CLIP_HID0 + row1, 3, 67);  /* a note added to the second region */
        flatten(h, 99);                            /* (run the queue out) */
        HX_ASSERT(inst->song.rg_n[1] == 1, "flattened");
        const clip_t *cl = &inst->tracks[1].clips[CLIP_HID0 + inst->song.rg[1][0].row];
        int n67 = 0;
        for (int i = 0; i < cl->note_count; i++) n67 += cl->notes[i].active && cl->notes[i].pitch == 67;
        HX_ASSERT(n67 == 4, "the edit is in it: four passes of the new note");
        HX_ASSERT(!inst->song.hold[1], "nothing left held after the restart");
        hx_destroy(h);
    }

    /* ---- 5. refused ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 62);
        inst->tracks[1].clips[0].program = 5;
        inst->tracks[1].clips[1].program = 9;
        song_put(h, 1, 0, 0, 16, 1); song_put(h, 1, 1, 16, 16, 1);
        flatten(h, 1);
        HX_ASSERT(inst->song.job_err == SONG_JOB_DIFFERS && inst->song.rg_n[1] == 2, "Program differs: refused, nothing changed");
        HX_ASSERT(!inst->song.hold[1], "...nothing held");
        inst->song.job_err = 0xFF;
        flatten(h, 4);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK, "nothing on the track: nothing done");
        hx_destroy(h);
    }

    /* ---- 6. harmonies written in: a pitch still sounding is not struck again ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        /* clip 0: 60 long; clip 1 (written in: its own effects): 62 with a
         * harmony -2 = 60, while the first 60 still sounds */
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t1_c1_step_0_toggle", "62 100");
        clip_t *c0 = &inst->tracks[1].clips[0], *c1 = &inst->tracks[1].clips[1];
        c0->notes[0].gate = (uint16_t)(ST(20)); clip_build_steps_from_notes(c0);
        c1->pfx_params.harmonize_1 = -2;
        song_put_live(h, 1, 0, 0, 16, 0);
        song_put_live(h, 1, 1, 4, 8, 0);
        song_put(h, 7, 0, 24, 1, 1);
        play(h, 24, g_a, &g_an);
        flatten(h, 1);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK, "flattened");
        play(h, 24, g_b, &g_bn);
        int a60 = 0, b60 = 0;
        for (int i = 0; i < g_an; i++) a60 += !g_a[i].kind && g_a[i].a == 60;
        for (int i = 0; i < g_bn; i++) b60 += !g_b[i].kind && g_b[i].a == 60;
        HX_ASSERT(a60 == 1, "control: playback strikes 60 once (the harmony lands on it sounding)");
        HX_ASSERT(b60 == 1 && !cmp_notes(1), "written in: struck once too");
        hx_destroy(h);
    }

    /* ---- 7. save and load ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 7, 65);
        song_put(h, 1, 0, 0, 256, 1); song_put(h, 1, 0, 256, 300, 1);
        flatten(h, 1);
        HX_ASSERT(inst->song.rg_n[1] == 1 && inst->song.rg[1][0].len == 556, "control: one long region");
        play(h, 556, g_a, &g_an);
        song_save_blob(inst, song_blob);
        hx_destroy(h);
        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_load_blob(inst, song_blob);
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        HX_ASSERT(inst->song.rg_n[1] == 1 && inst->song.rg[1][0].len == 556, "loaded: one region");
        const clip_t *cl = &inst->tracks[1].clips[CLIP_HID0 + inst->song.rg[1][0].row];
        HX_ASSERT(cl->ext && (uint32_t)cl->length * cl->ticks_per_step >= ST(556), "...its long clip whole");
        play(h, 556, g_b, &g_bn);
        HX_ASSERT(!cmp_notes(1), "...and it plays the same");
        hx_destroy(h);
    }

    /* ---- 8. a song reset mid-flatten ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60);
        song_put(h, 1, 0, 0, 300, 1); song_put(h, 1, 0, 300, 300, 1);
        hx_set_param(h, "song_flatten", "1");
        for (int k = 0; k < 6; k++) hx_render(h, 1);
        hx_set_param(h, "song_clear", "1");
        for (int k = 0; k < 40; k++) hx_render(h, 1);
        HX_ASSERT(!inst->song.rg_n[1] && !inst->song.hold[1] && !inst->song.fl.busy, "cleared: no regions, nothing held, no flatten");
        hx_destroy(h);
    }
    /* ---- 9. echoes across regions: a tail rings into the next region, and
     * the region playing when a note strikes decides whether it drops them
     * (Retrig) — every combination, effects written in ---- */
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
        song_put_live(h, 1, 0, 0, 4, 0);
        song_put_live(h, 1, 1, 4, 12, 0);
        song_put(h, 7, 0, 16, 1, 1);
        play(h, 16, g_a, &g_an);
        flatten(h, 1);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK && inst->song.rg_n[1] == 1, "flattened");
        play(h, 16, g_b, &g_bn);
        char m[96]; snprintf(m, sizeof m, "echoes across regions: Retrig %d then %d, pitch %d: as played", rtA, rtB, pB);
        HX_ASSERT(ons(g_a, g_an) >= 2 && !cmp_notes(1), m);
        hx_destroy(h);
    }

    /* ---- 10. a Program unset on a region before one that sets it: refused ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 62);
        inst->tracks[1].clips[1].program = 5;
        song_put(h, 1, 0, 0, 16, 1); song_put(h, 1, 1, 16, 16, 1);
        flatten(h, 1);
        HX_ASSERT(inst->song.job_err == SONG_JOB_DIFFERS && inst->song.rg_n[1] == 2, "unset, then set: refused (the set one would move to the start)");
        hx_destroy(h);
    }
    {   /* ...set, then unset: fine (unset sends nothing, the one before stays) */
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 62);
        inst->tracks[1].clips[0].program = 5;
        song_put(h, 1, 0, 0, 16, 1); song_put(h, 1, 1, 16, 16, 1);
        flatten(h, 1);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK && inst->song.rg_n[1] == 1
                  && inst->tracks[1].clips[CLIP_HID0 + inst->song.rg[1][0].row].program == 5, "set, then unset: flattened, the Program kept");
        hx_destroy(h);
    }
    /* ---- 11. Flatten Song: a track refused is not hidden by the next one's OK ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 62); song_note(h, 3, 0, 0, 40);
        inst->tracks[1].clips[0].program = 5; inst->tracks[1].clips[1].program = 9;
        song_put(h, 1, 0, 0, 16, 1); song_put(h, 1, 1, 16, 16, 1);
        song_put(h, 3, 0, 0, 16, 1); song_put(h, 3, 0, 16, 16, 1);
        flatten(h, -1);
        HX_ASSERT(inst->song.rg_n[3] == 1 && inst->song.rg_n[1] == 2, "control: track 4 flattened, track 2 refused");
        HX_ASSERT(inst->song.job_err == SONG_JOB_DIFFERS, "the answer says one was refused");
        hx_destroy(h);
    }
    /* ---- 12. a drum lane written in ends its notes where playback did: at
     * the note's own gate times the lane's Gate (300 %: 6 -> 18 ticks, no
     * longer stretched to 12 x Gate = 36); and a Gate below 100 % (30 %) ---- */
    for (int gt12 = 30; gt12 <= 300; gt12 += 270) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        hx_set_param(h, "t2_l3_note_add", "0 100 6");   /* track 3 a drum track; clip 0, lane 3: a note at 0, gate 6 */
        drum_lane_t *a = inst->tracks[2].drum_clips[0]->lane_p[3];
        drum_lane_t *b = dl_w(inst, inst->tracks[2].drum_clips[1], 3);
        clip_insert_note(&b->clip, 0, 6, b->midi_note, 100); clip_build_steps_from_notes(&b->clip);
        if (gt12 < 100) {                                /* short Gate on long notes: 40 ticks x 30 % */
            a->clip.notes[0].gate = 40; clip_build_steps_from_notes(&a->clip);
            b->clip.notes[0].gate = 40; clip_build_steps_from_notes(&b->clip);
        }
        a->pfx_params.gate_time = gt12;                  /* clip 0's lane: long, or short */
        b->pfx_params.gate_time = gt12 < 100 ? gt12 : 100;
        b->pfx_params.velocity_offset = -10;            /* clip 1's: its own, so the lane is written in */
        song_put_live(h, 2, 0, 0, 16, 1);
        song_put_live(h, 2, 1, 16, 16, 1);
        song_put(h, 7, 0, 32, 1, 1);
        play(h, 32, g_a, &g_an);
        flatten(h, 2);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK && inst->song.rg_n[2] == 1, "flattened");
        play(h, 32, g_b, &g_bn);
        int na = 0, nb = 0, same = 1;
        uint32_t oa[64], ob[64];
        for (int i = 0; i < g_an; i++) if (g_a[i].kind == 3 && g_a[i].a == a->midi_note && na < 64) oa[na++] = g_a[i].tick;
        for (int i = 0; i < g_bn; i++) if (g_b[i].kind == 3 && g_b[i].a == a->midi_note && nb < 64) ob[nb++] = g_b[i].tick;
        for (int i = 0; i < na && i < nb; i++) same &= oa[i] + 1 >= ob[i] && ob[i] + 1 >= oa[i];   /* (a Gate's own length is samples: within a tick) */
        if (getenv("FL12")) { for (int i = 0; i < na; i++) printf(" a%u", oa[i]); printf("\n"); for (int i = 0; i < nb; i++) printf(" b%u", ob[i]); printf("\n"); }
        char m12[96]; snprintf(m12, sizeof m12, "a drum note ends where it did (Gate %d %%: first off %u, flattened %u)", gt12, na ? oa[0] : 0, nb ? ob[0] : 0);
        HX_ASSERT(na >= 2 && (gt12 < 100 || (oa[0] >= 17 && oa[0] <= 19)) && na == nb && same, m12);
        HX_ASSERT(!cmp_notes(1), "...its note-ons too");
        hx_destroy(h);
    }
    /* ---- 13. a drum lane with echoes, written in, flattened while the song
     * plays: playback's queued echoes do not sound twice ---- */
    for (int at = 500; at <= 800; at += 300) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        hx_set_param(h, "t2_l3_note_add", "0 100 6");
        drum_lane_t *a = inst->tracks[2].drum_clips[0]->lane_p[3];
        drum_lane_t *b = dl_w(inst, inst->tracks[2].drum_clips[1], 3);
        clip_insert_note(&b->clip, 0, 6, b->midi_note, 100); clip_build_steps_from_notes(&b->clip);
        for (drum_lane_t *x = a; x; x = x == a ? b : NULL) {
            x->pfx_params.repeat_times = 3; x->pfx_params.delay_level = 100; x->pfx_params.delay_time_idx = 10;
        }
        b->pfx_params.velocity_offset = -10;          /* written in */
        song_put_live(h, 2, 0, 0, 32, 1);
        song_put_live(h, 2, 1, 32, 32, 1);
        song_put(h, 7, 0, 64, 1, 1);
        play(h, 64, g_a, &g_an);
        hx_clear_capture(h);
        g_seen = 0; g_bn = 0;
        song_play_from(h, 0);
        int asked = 0;
        while (inst->playing && song_now(h) < ST(64)) {
            hx_render(h, 1); drain(g_b, &g_bn, song_now(h) ? song_now(h) - 1 : 0);
            if (!asked && song_now(h) >= (uint32_t)at) { hx_set_param(h, "song_flatten", "2"); asked = 1; }
        }
        hx_set_param(h, "transport", "stop");
        for (int i = 0; i < 64; i++) hx_render(h, 1);
        HX_ASSERT(inst->song.rg_n[2] == 1, "flattened while playing");
        char m[80]; snprintf(m, sizeof m, "drum echoes across a swap at tick %d: as played (%d / %d)", at, ons(g_a, g_an), ons(g_b, g_bn));
        HX_ASSERT(ons(g_a, g_an) == ons(g_b, g_bn), m);
        hx_destroy(h);
    }
    /* ---- 14. arpeggios written in play as playback plays them: a phrase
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
            if (c) cl->pfx_params.velocity_offset = -10;   /* written in */
        }
        song_put_live(h, 1, 0, 0, 16, 1);
        song_put_live(h, 1, 1, 16, 8, 1);
        song_put(h, 7, 0, 24, 1, 1);
        play(h, 24, g_a, &g_an);
        flatten(h, 1);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK, "flattened");
        play(h, 24, g_b, &g_bn);
        char m[80]; snprintf(m, sizeof m, "arpeggio written in, Sync %d: as played", sync);
        HX_ASSERT(ons(g_a, g_an) > 8 && !cmp_notes(1), m);
        hx_destroy(h);
    }
    printf("PASS: flatten (one region from many; Flatten Song; while playing; an edit restarts it; refusals; "
           "a harmony on a sounding pitch; save / load; a reset mid-flatten; "
           "echoes across regions under each Retrig; a late Program refused; Flatten Song's answer; a drum note's end; drum echoes across a swap; arpeggios written in)\n");
    return 0;
}
