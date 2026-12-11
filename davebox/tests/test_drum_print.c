/* tests/test_drum_print.c — drum regions written out by Make unique (what
 * print on placement wrote, the unroll engine now writes for every looping
 * copy): each lane on its own length, step size, direction, Iter and quantize
 * (their polymeter kept), all from the one region offset; the drum clip's
 * automation and pad pressure (which run on the master clock, not the lanes'
 * playheads) are written out to match.
 *   - fuzz: random 1–4-lane drum clips linked (the reference: a link plays
 *     the Session clip itself), under offsets (a longer link with its head
 *     cleared), then made unique — note-ons exact
 *   - a drum automation lane (with and without a cycle of its own) and pad
 *     pressure over a Backward lane: the same values
 *   - a Forward drum clip's copy keeps a lane's own note */
#include "unroll_fuzz.h"
#ifndef FZ0
#define FZ0 1
#define FZ1 160
#endif

/* track t's clip 0 linked at `off` for `len` steps, launching `off` steps
 * into its content (a longer link, its head cleared); the song plays on to
 * an end marker at off + len */
static void region_off(hx_t *h, int t, int off, int len) {
    region(h, t, off + len);
    if (off) HX_ASSERT(sv_clr(h, 0, off) == 0, "control: the head cleared");
}
/* Make unique on the region at `at`: track 2's copy, else NULL */
static const drum_clip_t *uniq_drum(hx_t *h, int at, int *err) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    song_rb_entry_t e;
    *err = sv_unique(h, at);
    if (*err || song_entry_at(h, 2, (uint32_t)at, &e) < 0 || e.slot >= 0 || !e.loop || e.off) return NULL;
    return inst->tracks[2].drum_clips[CLIP_HID0 + e.row];
}
/* every owned lane of a copy forward, no Iter left */
static int drum_written(const drum_clip_t *d) {
    if (!d) return 0;
    for (int l = 0; l < DRUM_LANES; l++) {
        if (!dl_owned(d, l)) continue;
        const clip_t *c = &d->lane_p[l]->clip;
        if (c->playback_dir) return 0;
        for (int i = 0; i < c->cap; i++) if (c->step_iter[i]) return 0;
    }
    return 1;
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
            clip_insert_note(cl, tk, gate, inst->tracks[2].drum_lane_note[l], 60 + 10 * i);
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

static int fuzz(int s0, int s1, int *ran) {
    int fails = 0;
    for (int seed = s0; seed <= s1; seed++) {
        char desc[900]; int len, off, loop;
        hx_t *h = hx_create(NULL);
        HX_NO_LEAD(h);
        drum_clip(h, seed, desc, &len, &off, &loop);
        /* a seed drawn not looping: skipped, since every entry loops (the
         * draw stays, so the seeds do not move) */
        if (!loop) { hx_destroy(h); continue; }
        (*ran)++;
        region_off(h, 2, off, len);
        play(h, (uint32_t)(off + len), g_a, &g_an);
        int err;
        const drum_clip_t *pd = uniq_drum(h, off, &err);
        const int written = drum_written(pd);
        play(h, (uint32_t)(off + len), g_b, &g_bn);
        const int bad = !written ? -1 : cmp_notes(0);
        if (bad) {
            fails++;
            printf("FAIL seed %d:%s err %d written %d\n", seed, desc, err, written);
            if (bad > 0) cmp_notes(1);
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
    clip_insert_note(a, 3 * 24, 6, inst->tracks[2].drum_lane_note[1], 90);
    clip_build_steps_from_notes(a);
    a->step_iter[3] = 2 << 4 | 1;
    b->length = 5;
    inst->tracks[2].drum_lane_note[3] = 77;               /* a lane on a note of its own */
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
        hx_t *h = hx_create(NULL);
        HX_NO_LEAD(h);
        master_clock_clip(h, cyc);
        region(h, 2, 72);
        play(h, 72, g_a, &g_an);
        play_pressure(h, 72, 0);
        int err;
        const drum_clip_t *pd = uniq_drum(h, 0, &err);
        HX_ASSERT(pd && drum_written(pd) && pd->lane_p[1]->clip.length == 72 && pd->lane_p[3]->clip.length == 72,
                  "written out: lane 1 forward, every lane over the region's span");
        HX_ASSERT(((seq8_instance_t *)h->inst)->tracks[2].drum_lane_note[3] == 77, "...lane 3 still on its own note (the track's)");
        play(h, 72, g_b, &g_bn);
        play_pressure(h, 72, 1);
        HX_ASSERT(cmp_notes(1) == 0, cyc ? "notes (automation with its own cycle)" : "notes");
        HX_ASSERT(cmp_cc(20, ST(72) - 1, 1) == 0, cyc ? "a drum automation lane with its own cycle: the same values"
                                                  : "a drum automation lane on the drum window: the same values");
        HX_ASSERT(pressure_same(72), "pad pressure: the same values");
        hx_destroy(h);
    }

    {   /* a Forward drum clip: its copy plays each lane on the clip's note */
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t2_l3_note_add", "0 100 6");
        drum_lane_t *ln = inst->tracks[2].drum_clips[0]->lane_p[3];
        inst->tracks[2].drum_lane_note[3] = 77;
        for (int i = 0; i < ln->clip.note_count; i++) ln->clip.notes[i].pitch = 77;
        clip_build_steps_from_notes(&ln->clip);
        HX_ASSERT(sv_link_len(h, 0, 2, 0, 16) == 0, "control: linked");
        int err;
        const drum_clip_t *rd = uniq_drum(h, 0, &err);
        HX_ASSERT(rd && dl_owned(rd, 3) && inst->tracks[2].drum_lane_note[3] == 77, "a copy plays the lane's own note (the track's)");
        hx_destroy(h);
    }
    int n = 0;
    const int f = fuzz(FZ0, FZ1, &n);
    HX_ASSERT(f == 0, "fuzz: every drum region made unique plays its lanes' notes exactly");
    HX_ASSERT(n > (FZ1 - FZ0) / 2, "control: the looping seeds ran");
    printf("PASS: drum write-out via Make unique (lanes on their own length, step, direction, Iter, quantize; automation on "
           "the drum window and with its own cycle; pad pressure; a lane's own note; fuzz: %d drum clips)\n", n);
    return 0;
}
