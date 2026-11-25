/* tests/test_drum_print.c — drum regions are printed on placement and
 * unrolled like melodic ones, each lane on its own length, step size,
 * direction, Iter and quantize (their polymeter kept), all from the one
 * region offset; the drum clip's automation and pad pressure (which run on
 * the master clock, not the lanes' playheads) are written out to match.
 *   - fuzz: random 1–4-lane drum clips placed live (the reference) and
 *     placed printed, looping or not, under offsets — note-ons exact; then
 *     Unrolled — note-ons exact
 *   - a drum automation lane (with and without a cycle of its own) and pad
 *     pressure over a printed Backward lane: the same values */
#include "unroll_fuzz.h"
#ifndef FZ0
#define FZ0 1
#define FZ1 160
#endif

static void wait_jobs(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 4000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
}

/* the drum clip of fuzz seed `seed` on track 2's Session clip 0 */
static void drum_clip(hx_t *h, int seed, char *desc, int *len, int *off, int *loop) {
    static const int TPS[] = { 12, 24, 48, 96 };
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    rs = (uint32_t)seed * 2654435761u;
    const int nl = 1 + rnd(4);
    int dn = 0;
    for (int k = 0; k < nl; k++) {
        const int l = 2 * k + 1;
        char key[32]; snprintf(key, sizeof key, "t2_l%d_note_add", l);
        hx_set_param(h, key, "0 100 6");                    /* track 3 a drum track; the lane owned */
        drum_lane_t *ln = inst->tracks[2].drum_clips[0]->lane_p[l];
        clip_t *cl = &ln->clip;
        const int tps = TPS[rnd(4)];
        const int L = 1 + rnd(12), ls = rnd(2) * rnd(6);
        const int dir = rnd(4), aud = rnd(2);
        cl->note_count = 0;
        cl->ticks_per_step = tps; cl->length = L; cl->loop_start = ls;
        cl->playback_dir = dir; cl->playback_audio_reverse = aud;
        cl->pp_dir_state = initial_pp_dir(dir);
        const int nn = 1 + rnd(4);
        dn += snprintf(desc + dn, 900 - dn, " [l%d tps %d L %d ls %d dir %d aud %d", l, tps, L, ls, dir, aud);
        for (int i = 0; i < nn; i++) {
            const int st = ls + rnd(L);
            const int mi = (int)rnd(tps) - tps / 2;
            int tk = st * tps + mi; if (tk < 0) tk = 0;
            const int gate = 1 + rnd(tps * 2);
            clip_insert_note(cl, tk, gate, ln->midi_note, 60 + 10 * i);
            dn += snprintf(desc + dn, 900 - dn, " n@%d(st%d%+d)", tk, st, mi);
        }
        clip_build_steps_from_notes(cl);
        {
            const int qq = (int)rnd(4), q = qq == 0 ? 0 : qq == 1 ? 100 : (int)rnd(99) + 1;
            ln->pfx_params.quantize = q;
            dn += snprintf(desc + dn, 900 - dn, " q%d", q);
        }
        for (int i = 0; i < 2; i++) if (rnd(2)) {
            const int st = ls + rnd(L), it = 1 + rnd(3), idx = 1 + rnd(it);
            cl->step_iter[st] = (uint8_t)(it << 4 | idx);
            dn += snprintf(desc + dn, 900 - dn, " it[%d]=%d:%d", st, idx, it);
        }
        dn += snprintf(desc + dn, 900 - dn, "]");
    }
    pfx_sync_from_clip(&inst->tracks[2]);
    *len = 8 + rnd(100);
    *off = rnd(3) ? rnd(30) : 0;
    *loop = rnd(4) != 0;
    snprintf(desc + dn, 900 - dn, " len %d off %d loop %d", *len, *off, *loop);
}

static int fuzz(int s0, int s1) {
    int fails = 0;
    for (int seed = s0; seed <= s1; seed++) {
        char desc[900]; int len, off, loop;
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        drum_clip(h, seed, desc, &len, &off, &loop);
        hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
        song_put_live(h, 2, 0, 0, len, loop);
        if (off) inst->song.rg[2][0].off = (uint32_t)off;
        song_put(h, 7, 1, len, 1, 1);
        play(h, (uint32_t)len, g_a, &g_an);
        hx_destroy(h);

        h = hx_create(NULL);
        inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        drum_clip(h, seed, desc, &len, &off, &loop);
        hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
        song_job_push(inst, 2, 0, 0, (uint32_t)len, (uint32_t)off, loop);
        wait_jobs(h);
        const int err = inst->song.job_err;
        song_put(h, 7, 1, len, 1, 1);
        const int row = inst->song.rg[2][0].row;
        /* (a play-once region whose offset is past its content plays nothing: nothing printed) */
        const int silent = !loop && (uint32_t)off * TICKS_PER_STEP >= song_content_ticks(&inst->tracks[2], CLIP_HID0 + row);
        const int printed = silent || !song_needs_print(inst, 2, CLIP_HID0 + row);
        play(h, (uint32_t)len, g_b, &g_bn);
        int bad = (err != SONG_JOB_OK && err != SONG_JOB_LONG) || !printed ? -1 : cmp_notes(0);
        if (bad) {
            fails++;
            printf("FAIL print seed %d:%s err %d printed %d\n", seed, desc, err, printed);
            if (bad > 0) cmp_notes(1);
        } else if (loop) {
            /* ...and the printed region unrolled */
            hx_set_param(h, "song_unroll", "2 0");
            wait_jobs(h);
            const int e2 = inst->song.job_err;
            play(h, (uint32_t)len, g_b, &g_bn);
            bad = e2 ? -1 : cmp_notes(0);
            if (bad) {
                fails++;
                printf("FAIL unroll seed %d:%s err %d\n", seed, desc, e2);
                if (bad > 0) cmp_notes(1);
            }
        }
        hx_destroy(h);
    }
    return fails;
}

static int g_d[2][8192][2], g_dn[2];
static void play_pressure(hx_t *h, uint32_t end, int w) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_clear_capture(h); int seen = 0; g_dn[w] = 0;
    song_play_from(h, 0);
    int guard = 4000000;
    while (inst->playing && song_now(h) < ST(end) && guard-- > 0) {
        hx_render(h, 1);
        for (; seen < hx_stub_event_count(); seen++) {
            const hx_midi_event *e = hx_stub_event(seen);
            if (e->kind == HX_PARAM_SET) continue;
            if ((e->bytes[1] & 0xF0) == 0xD0 && g_dn[w] < 8192) { g_d[w][g_dn[w]][0] = (int)song_now(h) - 1; g_d[w][g_dn[w]][1] = e->bytes[2]; g_dn[w]++; }
        }
    }
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) hx_render(h, 1);
}
static int pressure_same(uint32_t end) {
    int same = g_dn[0] > 20 && g_dn[1] > 20;
    for (int t = 0; same && t < (int)ST(end); t++) {
        int best = 999;
        for (int dt = -1; dt <= 1; dt++) {
            int va = -1, vb = -1;
            for (int i = 0; i < g_dn[0] && g_d[0][i][0] <= t; i++) va = g_d[0][i][1];
            for (int i = 0; i < g_dn[1] && g_d[1][i][0] <= t + dt; i++) vb = g_d[1][i][1];
            if (va >= 0 && vb >= 0 && abs(va - vb) < best) best = abs(va - vb);
        }
        if (best > 1) same = 0;
    }
    return same;
}

/* a two-lane drum clip: lane 1 Backward over 6 steps with Iter 1:2, lane 3
 * forward over 5; automation and pressure on the clip */
static void master_clock_clip(hx_t *h, int cyc) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t2_l1_note_add", "0 100 6");
    hx_set_param(h, "t2_l3_note_add", "24 100 6");
    drum_clip_t *dc = inst->tracks[2].drum_clips[0];
    clip_t *a = &dc->lane_p[1]->clip, *b = &dc->lane_p[3]->clip;
    a->length = 6; a->playback_dir = 1; a->pp_dir_state = initial_pp_dir(1);
    clip_insert_note(a, 3 * 24, 6, dc->lane_p[1]->midi_note, 90);
    clip_build_steps_from_notes(a);
    a->step_iter[3] = 2 << 4 | 1;
    b->length = 5;
    dc->lane_p[3]->midi_note = 77;                        /* a lane on a note of its own */
    for (int i = 0; i < b->note_count; i++) b->notes[i].pitch = 77;
    clip_build_steps_from_notes(b);
    hx_set_param(h, "t2_pa_set", "0 cc:20 0 1000");
    hx_set_param(h, "t2_pa_set", "0 cc:20 50 15000");
    hx_set_param(h, "t2_pa_set", "0 cc:20 110 4000");
    pa_entry_t *e = lane(inst, 2, 0, "cc:20");
    HX_ASSERT(e, "control: a drum automation lane");
    if (cyc) { e->loop_off = 0; e->loop_len = 7 * 24; } else { e->loop_off = 0; e->loop_len = 0; }
    at_auto_t *p = at_w(inst, &inst->tracks[2], 0);
    HX_ASSERT(p, "control: a pressure block");
    p->pitch[0] = AT_LANE_CHAN; p->count[0] = 3;
    p->ticks[0][0] = 0; p->vals[0][0] = 10; p->ticks[0][1] = 70; p->vals[0][1] = 120; p->ticks[0][2] = 130; p->vals[0][2] = 30;
}

int main(void) {
    /* ---- automation and pressure on the master clock ---- */
    for (int cyc = 0; cyc <= 1; cyc++) {
        for (int pass = 0; pass < 2; pass++) {
            hx_t *h = hx_create(NULL);
            seq8_instance_t *inst = (seq8_instance_t *)h->inst;
            HX_NO_LEAD(h);
            master_clock_clip(h, cyc);
            hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
            if (pass == 0) song_put_live(h, 2, 0, 0, 72, 1);
            else { song_put(h, 2, 0, 0, 72, 1); wait_jobs(h); }
            song_put(h, 7, 1, 72, 1, 1);
            if (pass == 1) {
                const drum_clip_t *pd = inst->tracks[2].drum_clips[CLIP_HID0 + inst->song.rg[2][0].row];
                HX_ASSERT(pd && pd->lane_p[1]->clip.playback_dir == 0 && pd->lane_p[1]->clip.length == 48
                          && pd->lane_p[3]->clip.length == 5,
                          "printed: lane 1 forward, two passes made a whole number of the drum window (16 steps, the "
                          "unowned lanes'), so the pressure comes round with it; lane 3 as it was");
                HX_ASSERT(pd->lane_p[3]->midi_note == 77, "...lane 3 still on its own note");
            }
            play(h, 72, pass ? g_b : g_a, pass ? &g_bn : &g_an);
            play_pressure(h, 72, pass);
            if (pass == 1) {
                HX_ASSERT(cmp_notes(1) == 0, cyc ? "notes (automation with its own cycle)" : "notes");
                HX_ASSERT(cmp_cc(20, ST(72) - 1, 1) == 0, cyc ? "a drum automation lane with its own cycle: the same values"
                                                          : "a drum automation lane on the drum window: the same values");
                HX_ASSERT(pressure_same(72), "pad pressure: the same values");
            }
            hx_destroy(h);
        }
    }

    {   /* a Forward drum clip (nothing to print): its song copy plays each lane on the clip's note */
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t2_l3_note_add", "0 100 6");
        drum_lane_t *ln = inst->tracks[2].drum_clips[0]->lane_p[3];
        ln->midi_note = 77;
        for (int i = 0; i < ln->clip.note_count; i++) ln->clip.notes[i].pitch = 77;
        clip_build_steps_from_notes(&ln->clip);
        song_put(h, 2, 0, 0, 16, 1);
        wait_jobs(h);
        const drum_clip_t *rd = inst->tracks[2].drum_clips[CLIP_HID0 + inst->song.rg[2][0].row];
        HX_ASSERT(rd && dl_owned(rd, 3) && rd->lane_p[3]->midi_note == 77, "a song copy keeps the lane's own note");
        hx_destroy(h);
    }
    /* ---- an edit to a lane the print has already written: begun again, the edit kept ---- */
    for (int which = 0; which < 2; which++) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t2_l1_note_add", "0 100 6");
        hx_set_param(h, "t2_l3_note_add", "24 100 6");
        drum_clip_t *dc = inst->tracks[2].drum_clips[0];
        dc->lane_p[1]->clip.playback_dir = 1; dc->lane_p[3]->clip.playback_dir = 1;
        hx_set_param(h, "song_put", "2 0 0 32 1");
        song_t *s = &inst->song;
        int edited = 0;
        for (int k = 0; k < 4000; k++) {
            hx_render(h, 1);
            if (!edited && s->ur.busy && s->ur.drum && s->ur.lane == 3 && s->ur.phase >= UR_COUNT) {
                drum_lane_t *ln = inst->tracks[2].drum_clips[CLIP_HID0 + s->ur.src_row]->lane_p[which ? 3 : 1];
                clip_insert_note(&ln->clip, 5 * 24, 6, ln->midi_note, 100);
                clip_build_steps_from_notes(&ln->clip);
                edited = 1;
            }
            if (k > 2 && edited && !s->ur.busy && s->job_head == s->job_tail) break;
        }
        const drum_clip_t *pd = inst->tracks[2].drum_clips[CLIP_HID0 + s->rg[2][0].row];
        HX_ASSERT(edited && s->job_err == SONG_JOB_OK && pd->lane_p[which ? 3 : 1]->clip.note_count == 2,
                  which ? "an edit to the lane being written: kept" : "an edit to a lane already written: kept");
        hx_destroy(h);
    }
    HX_ASSERT(fuzz(3030, 3030) == 0 && fuzz(5779, 5779) == 0, "play-once lanes whose step does not divide the content end");
    HX_ASSERT(fuzz(342, 342) == 0, "a play-once lane whose step does not divide the content: its tail written on its start");
    const int f = fuzz(FZ0, FZ1);
    HX_ASSERT(f == 0, "fuzz: every printed (and unrolled) drum region plays its lanes' notes exactly");
    printf("PASS: drum print (lanes on their own length, step, direction, Iter, quantize; automation on the drum "
           "window and with its own cycle; pad pressure; fuzz: 160 drum clips printed and unrolled)\n");
    return 0;
}
