/* seq8_flatten.c — Flatten: every region of a track written into ONE region,
 * from the first region's start to the last one's end, loop off. Part of the
 * seq8.c single translation unit (included after seq8_unroll.c); never
 * compiled on its own. Runs on the SPI thread as a song job, a bounded amount
 * per audio block: no allocation, no file I/O, no logging.
 *
 * Each region is walked with the Unroll engine (song_t.ur): its notes as they
 * play — passes, Iter, direction, offset, a play-once region's end — written
 * at the region's place in the one clip (ur.xo). The regions keep playing
 * their own rows while the clip is built in a fresh row; the swap (the
 * regions go, the one region comes, their rows are let go) is one change on
 * this thread. An edit to the track's regions or their clips meanwhile starts
 * it again.
 *
 * SAME settings (every region's clip: play effects, quantize, step size, and
 * its steps on the one clip's grid): the notes keep their micro-timing and the
 * clip carries the settings, live, as each region did. Ratchet, Random and a
 * Slicer step's sound stay step settings.
 *
 * Automation: each target any region automates becomes one lane over the
 * whole span, written as playback hands it over — inside a region what its
 * lane plays (its Scale written into the values); after a region the value
 * its lane left holds until the next region launches; a region launching
 * without the lane gets the outgoing lane's give-back (pa_midi_give_back /
 * its rest); before the first region with it, that lane's rest. Pad pressure
 * the same, 0 at each launch (at_auto_release), nothing before its first
 * point. */

_Static_assert(FL_TARGETS == PA_MAX_TARGETS, "song_flat_t.tgt holds every target");
_Static_assert(sizeof(((song_flat_t *)0)->apitch) == AT_MAX_LANES, "song_flat_t.apitch holds every pressure lane");

enum { FL_SETUP = 0, FL_COUNT, FL_ROW, FL_GROW, FL_WRITE, FL_LANES, FL_AT, FL_SWAP };
enum { FLL_COUNT = 0, FLL_GROW, FLL_WRITE };

/* The slot a region's content is read from: its row, or — a split's right
 * half still waiting for its copy — the row that copy reads. */
static int fl_src_slot(const song_t *s, int t, int i) {
    return song_job_root(s, t, CLIP_HID0 + s->rg[t][i].row);
}

/* The play effects of two clips the same (the struct up to its last field:
 * no padding inside it, only after). */
static int fl_pfx_same(const clip_pfx_params_t *a, const clip_pfx_params_t *b) {
    return !memcmp(a, b, offsetof(clip_pfx_params_t, rmx_bdep) + sizeof a->rmx_bdep);
}

/* The track's regions and everything about their clips the one clip is built
 * from, folded into one number: a change meanwhile starts Flatten again. */
static uint32_t fl_sig(const seq8_instance_t *inst, int t) {
    const song_t *s = &inst->song;
    const seq8_track_t *tr = &inst->tracks[t];
    uint32_t h = 2166136261u;
#define FLH(v) do { h ^= (uint32_t)(v); h *= 16777619u; } while (0)
    FLH(s->rg_n[t]);
    for (int i = 0; i < s->rg_n[t]; i++) {
        const song_rg_t *r = &s->rg[t][i];
        const int sc = fl_src_slot(s, t, i);
        FLH(r->start); FLH(r->len); FLH(r->off); FLH((uint32_t)r->row | (uint32_t)r->loop << 8); FLH(sc);
        if (tr->pad_mode == PAD_MODE_DRUM) { FLH(ur_drum_sig(tr->drum_clips[sc])); continue; }
        const clip_t *c = &tr->clips[sc];
        FLH(c->length); FLH(c->loop_start); FLH(c->ticks_per_step);
        FLH((uint32_t)c->playback_dir << 8 | c->playback_audio_reverse); FLH(c->note_count);
        const uint8_t *p = (const uint8_t *)&c->pfx_params;
        for (size_t k = 0; k < offsetof(clip_pfx_params_t, rmx_bdep) + 1; k++) FLH(p[k]);
        for (int e = 0; e < PA_MAX_ENTRIES; e++) {
            const pa_entry_t *pe = &inst->pa_entries[e];
            if (pe->used && pe->track == t && pe->clip == sc) { FLH(pe->target); FLH(pe->count); FLH(pe->flags); }
        }
        const at_auto_t *a = at_r((seq8_track_t *)tr, sc);
        for (int l = 0; l < AT_MAX_LANES; l++) { FLH(a->pitch[l]); FLH(a->count[l]); }
    }
#undef FLH
    return h;
}

static void fl_release_dst(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    if (!f->dst_set) return;
    s->hold[f->t] &= ~(1ull << f->dst_row);
    song_row_release(inst, f->t, f->dst_row);
    f->dst_set = 0;
}

static void fl_abandon(seq8_instance_t *inst, int err) {
    song_t *s = &inst->song;
    fl_release_dst(inst);
    s->job_err = (uint8_t)err;
    memset(&s->fl, 0, sizeof s->fl);
    memset(&s->ur, 0, sizeof s->ur);
}

/* Region i of the track walked with the Unroll engine: what it plays, from
 * its offset, for as long as it plays (its length; a play-once region to its
 * content's end), landing at its place in the one clip. 0 = it plays nothing. */
static int fl_region_setup(seq8_instance_t *inst, int i, int notes) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    song_unroll_t *u = &s->ur;
    const seq8_track_t *tr = &inst->tracks[f->t];
    const song_rg_t *r = &s->rg[f->t][i];
    const int sc = fl_src_slot(s, f->t, i);
    const clip_t *src = &tr->clips[sc];
    memset(u, 0, sizeof *u);
    u->t = f->t; u->src_row = (uint8_t)(sc - CLIP_HID0);
    u->tps = src->ticks_per_step ? src->ticks_per_step : TICKS_PER_STEP;
    u->L = src->length ? src->length : 1;
    u->ls = src->loop_start;
    u->dir = src->playback_dir; u->aud = src->playback_audio_reverse;
    u->cyc = (uint32_t)playback_cycle_steps(u->dir, u->aud, u->L) * u->tps;
    if (!u->cyc) return 0;
    u->el0 = u->pos0 = r->off * (uint32_t)TICKS_PER_STEP;
    u->rloop = r->loop;
    if (r->loop) {
        u->R = r->len * (uint32_t)TICKS_PER_STEP;
    } else {
        const uint32_t content = song_content_ticks(tr, sc);
        if (u->el0 >= content) return 0;
        u->R = content - u->el0;
        if (u->R > r->len * (uint32_t)TICKS_PER_STEP) u->R = r->len * (uint32_t)TICKS_PER_STEP;
    }
    u->k0 = u->kp = u->el0 / u->cyc;
    u->kN = (u->pos0 + u->R - 1) / u->cyc + 1;
    u->k = u->k0;
    u->tps_out = f->tps_out;
    {
        play_fx_t fx;
        pfx_init_defaults(&fx);
        pfx_apply_params(&fx, &src->pfx_params);
        u->q = (uint8_t)clamp_i(fx.quantize, 0, 100);
    }
    u->qo = f->wi ? 0 : u->q;
    u->xo = (r->start - f->a0) * (uint32_t)TICKS_PER_STEP;
    u->W = u->R;
    if (notes) ur_map_cycle(u, src);
    return 1;
}

/* Can the regions be copied with their settings kept live? Every clip the
 * same play effects and step size, its steps on the one clip's grid, and
 * nothing a forward clip cannot play live (Audio style moving backwards under
 * quantize, a REMIX, which plays the clip's own loop). */
static int fl_same(const seq8_instance_t *inst, int t) {
    const song_t *s = &inst->song;
    const seq8_track_t *tr = &inst->tracks[t];
    const clip_t *c0 = &tr->clips[fl_src_slot(s, t, 0)];
    const uint32_t T = c0->ticks_per_step ? c0->ticks_per_step : TICKS_PER_STEP;
    for (int i = 0; i < s->rg_n[t]; i++) {
        const song_rg_t *r = &s->rg[t][i];
        const clip_t *c = &tr->clips[fl_src_slot(s, t, i)];
        const uint32_t tc = c->ticks_per_step ? c->ticks_per_step : TICKS_PER_STEP;
        if (tc != T || !fl_pfx_same(&c->pfx_params, &c0->pfx_params)) return 0;
        if (c->pfx_params.rmx_on) return 0;
        if (c->playback_audio_reverse && c->playback_dir && c->pfx_params.quantize) return 0;
        /* the region's content steps fall on the one clip's steps */
        const uint32_t xo = (r->start - s->rg[t][0].start) * (uint32_t)TICKS_PER_STEP;
        if ((xo + T * 64u - (r->off * (uint32_t)TICKS_PER_STEP) % (T * 64u)) % T) return 0;
    }
    return 1;
}

/* What can never be written into notes: a clip's Program / Bank (sent at its
 * launch), and on the Conductor track who responds. 1 = the regions agree. */
static int fl_agree(const seq8_instance_t *inst, int t, int16_t pb[3]) {
    const song_t *s = &inst->song;
    const seq8_track_t *tr = &inst->tracks[t];
    pb[0] = pb[1] = pb[2] = -1;
    for (int i = 0; i < s->rg_n[t]; i++) {
        const clip_t *c = &tr->clips[fl_src_slot(s, t, i)];
        const int16_t v[3] = { c->program, c->bank_msb, c->bank_lsb };
        for (int k = 0; k < 3; k++) {
            if (v[k] < 0) continue;              /* unset: sends nothing, the one before stays */
            if (pb[k] >= 0 && pb[k] != v[k]) return 0;
            pb[k] = v[k];
        }
        if (t == inst->conductor_track && i) {
            const clip_t *c0 = &tr->clips[fl_src_slot(s, t, 0)];
            if (memcmp(c->cond_resp, c0->cond_resp, sizeof c->cond_resp) || memcmp(c->cond_oct, c0->cond_oct, sizeof c->cond_oct)
                || memcmp(c->cond_when, c0->cond_when, sizeof c->cond_when) || c->cond_lock != c0->cond_lock) return 0;
        }
    }
    return 1;
}

/* ---- lanes -------------------------------------------------------------- */

/* Does region i launch its clip at all? A play-once region whose offset is
 * past its content's end plays nothing (song_place_track): no launch, so
 * nothing is handed over at its start. */
static int fl_launches(const seq8_instance_t *inst, int i) {
    const song_t *s = &inst->song;
    const song_rg_t *r = &s->rg[s->fl.t][i];
    return r->loop || r->off * (uint32_t)TICKS_PER_STEP < song_content_ticks(&inst->tracks[s->fl.t], fl_src_slot(s, s->fl.t, i));
}

/* The value lane e gives back when the clip it is on is left for one without
 * it (pa_release_scan): 1 = there is one. */
static int fl_give_back(const seq8_instance_t *inst, const pa_entry_t *e, uint16_t *v) {
    int mcc;
    if (e->target < PA_MAX_TARGETS && pa_target_is_midi(inst->pa_targets[e->target], &mcc)) {
        if (mcc == PA_CC_PB) { *v = 8192; return 1; }
        if (mcc == PA_CC_AT) { *v = 0; return 1; }
    }
    return pa_rest_value(inst, e, v);
}

/* Region i's lane for target `tgt`, driving: or NULL. */
static const pa_entry_t *fl_entry(const seq8_instance_t *inst, int i, uint16_t tgt) {
    const song_t *s = &inst->song;
    const int sc = fl_src_slot(s, s->fl.t, i);
    for (int k = 0; k < PA_MAX_ENTRIES; k++) {
        const pa_entry_t *e = &inst->pa_entries[k];
        if (e->used && e->track == s->fl.t && e->clip == sc && e->target == tgt && e->count && (e->flags & PA_FLAG_ACTIVE)) return e;
    }
    return NULL;
}

/* The joined lane's Scale, when it keeps the regions' one: values are stored
 * raw, so a value that PLAYS (a rest, a give-back) is stored unscaled. */
static pa_entry_t fl_sc_e;
static void fl_sc_set(const song_flat_t *f) {
    fl_sc_e.scale_off = f->ksc ? f->sco : 0;
    fl_sc_e.scale_ctr1 = f->ksc ? f->sctr : 0;
}

/* One point of the joined lane (written when `d` is given, else counted).
 * `v` is the value that plays: stored through the kept Scale's inverse. */
static void fl_pt(song_flat_t *f, pa_entry_t *d, uint32_t x, uint16_t v) {
    if (f->have && x <= f->lastx) return;         /* strictly after the last */
    const uint16_t sv = f->ksc ? pa_unscaled(&fl_sc_e, v) : v;
    if (d && f->need < d->pcap) { d->points[f->need].tick = x; d->points[f->need].val = sv; }
    f->need++;
    f->have = 1; f->lastx = x; f->lastv = v;
}

/* Does every region's lane for the target share one Scale, through which
 * every value that plays between them (rests, give-backs) can be stored? */
static void fl_scale_pick(seq8_instance_t *inst) {
    song_flat_t *f = &inst->song.fl;
    const uint16_t tgt = f->tgt[f->ti];
    int seen = 0;
    f->ksc = 1;
    for (int i = 0; i < f->rn && f->ksc; i++) {
        const pa_entry_t *e = fl_entry(inst, i, tgt);
        if (!e) continue;
        if (!seen) { f->sco = e->scale_off; f->sctr = e->scale_ctr1; seen = 1; }
        else if (e->scale_off != f->sco || e->scale_ctr1 != f->sctr) f->ksc = 0;
    }
    if (!f->sco && !f->sctr) f->ksc = 0;        /* 100 %: nothing to keep */
    fl_sc_set(f);
    for (int i = 0; i < f->rn && f->ksc; i++) {
        const pa_entry_t *e = fl_entry(inst, i, tgt);
        uint16_t v;
        if (e && fl_give_back(inst, e, &v) && pa_scaled(&fl_sc_e, pa_unscaled(&fl_sc_e, v)) != v) f->ksc = 0;
    }
    fl_sc_set(f);
}

/* The joined lane of target f->tgt[f->ti], region by region from f->ri: its
 * points counted (d NULL) or written. 1 = every region done. */
static int fl_lane_pass(seq8_instance_t *inst, pa_entry_t *d) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    song_unroll_t *u = &s->ur;
    const uint16_t tgt = f->tgt[f->ti];
    while (f->ri < f->rn) {
        const pa_entry_t *e = fl_entry(inst, f->ri, tgt);
        const seq8_track_t *tr = &inst->tracks[f->t];
        if (!f->rin && !fl_launches(inst, f->ri)) { f->ri++; continue; }
        if (!f->rin) {
            const uint32_t xo = (s->rg[f->t][f->ri].start - f->a0) * (uint32_t)TICKS_PER_STEP;
            /* this region's launch hands over: the last value held up to it */
            if (f->have && xo && (f->pend || e)) fl_pt(f, d, xo - 1u, f->lastv);
            if (f->pend == 1 && !e) fl_pt(f, d, xo, f->pendv);   /* launched without the lane: its give-back */
            f->pend = 0;
            if (!e) { f->ri++; continue; }
            if (!f->have) {                       /* before the first region with it: its rest */
                uint16_t rv;
                if (fl_give_back(inst, e, &rv)) {
                    if (xo) fl_pt(f, d, 0, rv);
                    if (xo > 1) fl_pt(f, d, xo - 1u, rv);
                }
            }
            if (!fl_region_setup(inst, f->ri, 0)) { f->ri++; continue; }
            ur_lane_begin(u, &tr->clips[fl_src_slot(s, f->t, f->ri)]);
            u->lsc = f->ksc ? NULL : e;           /* its Scale written in, unless the joined lane keeps it */
            u->lstp = (uint8_t)pa_target_stepped(inst, tgt);
            u->lrok = 0;
            u->lbase = f->need;
            f->rin = 1;
        }
        const clip_t *src = &tr->clips[fl_src_slot(s, f->t, f->ri)];
        if (!ur_lane_walk(inst, u, src, e, d)) return 0;
        if (u->lpts) {
            f->need += u->lpts;
            f->have = 1; f->lastx = u->xo + u->lxw;
            f->lastv = f->ksc ? pa_scaled(&fl_sc_e, u->lval) : u->lval;   /* (lastv: the value that plays) */
        }
        {
            uint16_t gv;
            f->pend = fl_give_back(inst, e, &gv) ? 1 : 2;
            f->pendv = gv;
        }
        f->rin = 0;
        f->ri++;
    }
    return 1;
}

/* Region i's pressure lane for `pitch`, or -1. */
static int fl_at_lane(const seq8_instance_t *inst, int i, uint8_t pitch) {
    const song_t *s = &inst->song;
    const at_auto_t *a = at_r((seq8_track_t *)&inst->tracks[s->fl.t], fl_src_slot(s, s->fl.t, i));
    for (int l = 0; l < AT_MAX_LANES; l++) if (a->pitch[l] == pitch && a->count[l]) return l;
    return -1;
}

/* One pressure point of the joined lane. */
static void fl_at_pt(song_flat_t *f, at_auto_t *da, uint32_t x, uint8_t v) {
    if (f->have && x <= f->lastx) return;
    if (da && f->need < AT_MAX_POINTS) { da->ticks[f->al][f->need] = x; da->vals[f->al][f->need] = v; }
    f->need++;
    f->have = 1; f->lastx = x; f->lastv = v;
}

/* The joined pressure lane f->al (its pitch f->apitch[f->al]), region by
 * region: counted (da NULL) or written. 1 = done. */
static int fl_at_pass(seq8_instance_t *inst, at_auto_t *da) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    song_unroll_t *u = &s->ur;
    const uint8_t pitch = f->apitch[f->al];
    seq8_track_t *tr = &inst->tracks[f->t];
    while (f->ri < f->rn) {
        const int l = fl_at_lane(inst, f->ri, pitch);
        const at_auto_t *sa = at_r(tr, fl_src_slot(s, f->t, f->ri));
        if (!f->rin && !fl_launches(inst, f->ri)) { f->ri++; continue; }
        if (!f->rin) {
            const uint32_t xo = (s->rg[f->t][f->ri].start - f->a0) * (uint32_t)TICKS_PER_STEP;
            /* each launch sends what was sent back to 0 (at_auto_release):
             * the last value held up to it */
            if (f->have && xo) fl_at_pt(f, da, xo - 1u, (uint8_t)f->lastv);
            if (f->have && f->lastv && l < 0) fl_at_pt(f, da, xo, 0);
            if (l < 0) { f->ri++; continue; }
            if (!fl_region_setup(inst, f->ri, 0)) { f->ri++; continue; }
            ur_lane_begin(u, &tr->clips[fl_src_slot(s, f->t, f->ri)]);
            u->lbase = f->need;
            if (f->have) { u->at_def = 1; u->at_v = 0; }   /* released at the launch: 0 until its first point */
            f->rin = 1;
        }
        if (!ur_at_walk(u, NULL, sa, l, da ? da : NULL)) return 0;
        if (u->lpts) {
            f->need += u->lpts;
            f->have = 1; f->lastx = u->xo + u->lxw; f->lastv = u->lval;
        }
        f->rin = 0;
        f->ri++;
    }
    return 1;
}

/* ---- the job ------------------------------------------------------------ */

/* Flatten at the head of the queue. 1 = finished (done or abandoned), 0 =
 * more next block. */
static int song_flatten_run(seq8_instance_t *inst, const song_job_t *j) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    song_unroll_t *u = &s->ur;
    if (!f->busy) {
        memset(f, 0, sizeof *f);
        f->busy = 1;
        f->t = j->t;
        f->phase = FL_SETUP;
    }
    seq8_track_t *tr = &inst->tracks[f->t];
    if (f->phase != FL_SETUP && fl_sig(inst, f->t) != f->sig) {
        /* the regions or their clips changed: from the top, as they are now */
        const uint8_t t = f->t;
        fl_release_dst(inst);
        memset(f, 0, sizeof *f);
        memset(u, 0, sizeof *u);
        f->busy = 1; f->t = t; f->phase = FL_SETUP;
    }

    switch (f->phase) {
    case FL_SETUP: {
        if (tr->pad_mode == PAD_MODE_AUDIO) { fl_abandon(inst, SONG_JOB_EMPTY); return 1; }
        if (!s->rg_n[f->t]) { fl_abandon(inst, SONG_JOB_OK); return 1; }   /* nothing on it */
        if (tr->pad_mode == PAD_MODE_DRUM) { fl_abandon(inst, SONG_JOB_EMPTY); return 1; }
        int16_t pb[3];
        if (!fl_agree(inst, f->t, pb)) { fl_abandon(inst, SONG_JOB_DIFFERS); return 1; }
        f->rn = s->rg_n[f->t];
        f->a0 = s->rg[f->t][0].start;
        {
            const song_rg_t *last = &s->rg[f->t][f->rn - 1];
            f->span = (last->start + last->len - f->a0) * (uint32_t)TICKS_PER_STEP;
        }
        const clip_t *c0 = &tr->clips[fl_src_slot(s, f->t, 0)];
        f->tps_out = c0->ticks_per_step ? c0->ticks_per_step : TICKS_PER_STEP;
        f->len_out = (f->span + f->tps_out - 1u) / f->tps_out;
        f->wi = !fl_same(inst, f->t) || f->len_out > CLIP_CAP_MAX;
        if (f->wi) { fl_abandon(inst, SONG_JOB_DIFFERS); return 1; }   /* written in: not built yet */
        f->sig = fl_sig(inst, f->t);
        f->ri = 0; f->rin = 0; f->notes = 0;
        f->phase = FL_COUNT;
        return 0;
    }
    case FL_COUNT: {
        /* one region per block (each maps its playback cycle) */
        if (f->ri < f->rn) {
            if (!f->rin) {
                if (!fl_region_setup(inst, f->ri, 1)) { f->ri++; return 0; }
                f->rin = 1;
            }
            if (!ur_notes(u, &tr->clips[fl_src_slot(s, f->t, f->ri)], NULL)) return 0;
            f->notes += u->notes;
            f->rin = 0;
            f->ri++;
            return 0;
        }
        {   /* a step of storage past the length: a note early for the step after the last */
            const uint32_t need = f->len_out < CLIP_CAP_MAX ? f->len_out + 1u : f->len_out;
            const uint32_t by_len = (need + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
            const uint32_t by_notes = (f->notes + MAX_NOTES_PER_CLIP - 1) / MAX_NOTES_PER_CLIP * SEQ_STEPS;
            f->cap = by_len > by_notes ? by_len : by_notes;
            if (f->cap < SEQ_STEPS) f->cap = SEQ_STEPS;
            if (f->cap > CLIP_CAP_MAX) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }
        }
        f->phase = FL_ROW;
    }
    /* fall through */
    case FL_ROW: {
        if (!f->dst_set) {
            if (s->rg_n[f->t] + __builtin_popcountll(s->hold[f->t]) >= SONG_ROWS) { fl_abandon(inst, SONG_JOB_ROWS); return 1; }
            const int h = song_free_row(inst, f->t, 0);
            if (h < 0) return 0;                  /* the feeder has not locked one yet */
            hid_row_ensure(inst, h);
            song_row_release(inst, f->t, h);
            f->dst_row = (uint8_t)h; f->dst_set = 1;
            s->hold[f->t] |= 1ull << h;
        }
        f->phase = FL_GROW;
    }
    /* fall through */
    case FL_GROW: {
        const int dc = CLIP_HID0 + f->dst_row;
        clip_t *dst = &tr->clips[dc];
        if (f->cap > SEQ_STEPS && (!dst->ext || dst->cap < f->cap)) {
            if (inst->cb_refused[f->t][dc]) { fl_abandon(inst, SONG_JOB_FULL); return 1; }
            if (!inst->cb_pending[f->t][dc]) clip_grow_request(inst, f->t, dc, f->cap);
            return 0;
        }
        const clip_t *c0 = &tr->clips[fl_src_slot(s, f->t, 0)];
        int16_t pb[3];
        (void)fl_agree(inst, f->t, pb);
        dst->pfx_params = c0->pfx_params;         /* the same on every region: live, as it was */
        dst->program = pb[0]; dst->bank_msb = pb[1]; dst->bank_lsb = pb[2];
        clip_copy_cond_fields(dst, c0);
        dst->ticks_per_step = f->tps_out;
        dst->length = (uint16_t)f->len_out;
        dst->loop_start = 0;
        dst->playback_dir = 0;
        dst->playback_audio_reverse = 0;
        dst->pp_dir_state = +1;
        memset(ur_own, 0, sizeof ur_own);
        f->ri = 0; f->rin = 0;
        f->phase = FL_WRITE;
        return 0;
    }
    case FL_WRITE: {
        clip_t *dst = &tr->clips[CLIP_HID0 + f->dst_row];
        if (f->ri < f->rn) {
            if (!f->rin) {
                if (!fl_region_setup(inst, f->ri, 1)) { f->ri++; return 0; }
                f->rin = 1;
            }
            if (!ur_notes(u, &tr->clips[fl_src_slot(s, f->t, f->ri)], dst)) return 0;
            f->rin = 0;
            f->ri++;
            return 0;
        }
        clip_build_steps_from_notes(dst);
        inst->note_epoch_t[f->t]++;
        /* the targets any region automates */
        f->tn = 0;
        for (int i = 0; i < f->rn; i++) {
            const int sc = fl_src_slot(s, f->t, i);
            for (int k = 0; k < PA_MAX_ENTRIES; k++) {
                const pa_entry_t *e = &inst->pa_entries[k];
                if (!(e->used && e->track == f->t && e->clip == sc && e->count && (e->flags & PA_FLAG_ACTIVE))) continue;
                int dup = 0;
                for (int q = 0; q < f->tn; q++) dup |= f->tgt[q] == e->target;
                if (!dup && f->tn < FL_TARGETS) f->tgt[f->tn++] = e->target;
            }
        }
        f->ti = 0; f->lph = FLL_COUNT;
        f->ri = 0; f->rin = 0; f->have = 0; f->pend = 0; f->need = 0;
        f->phase = FL_LANES;
        return 0;
    }
    case FL_LANES: {
        const int dc = CLIP_HID0 + f->dst_row;
        while (f->ti < f->tn) {
            if (f->lph == FLL_COUNT) {
                if (!f->ri && !f->rin && !f->need) fl_scale_pick(inst);
                if (!fl_lane_pass(inst, NULL)) return 0;
                if (f->need > PA_POINTS_MAX) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }
                f->lph = FLL_GROW;
            }
            pa_lock(inst); pa_write_begin(inst);
            pa_entry_t *d = pa_get(inst, f->t, dc, f->tgt[f->ti]);
            pa_write_end(inst); pa_unlock(inst);
            if (!d) { fl_abandon(inst, SONG_JOB_FULL); return 1; }
            const int di = (int)(d - inst->pa_entries);
            if (f->lph == FLL_GROW) {
                if (d->pcap < f->need) {
                    if (inst->pg_refused[di]) { fl_abandon(inst, SONG_JOB_FULL); return 1; }
                    if (inst->pg_want[di] < f->need) inst->pg_want[di] = f->need;
                    return 0;
                }
                inst->pg_want[di] = f->need;      /* empty while it is written: not a zombie */
                pa_lock(inst); pa_write_begin(inst);
                d->count = 0;
                pa_write_end(inst); pa_unlock(inst);
                f->ri = 0; f->rin = 0; f->have = 0; f->pend = 0; f->need = 0;
                f->lph = FLL_WRITE;
            }
            pa_lock(inst); pa_write_begin(inst);
            const int done = fl_lane_pass(inst, d);
            if (done) {
                d->count = (uint16_t)(f->need < d->pcap ? f->need : d->pcap);
                d->loop_off = 0;
                d->loop_len = f->len_out * f->tps_out;   /* its own window, the clip: it never comes round */
                d->resolution = 0;
                d->step_ticks = 0;
                /* Reset: after its last point the last value holds (the region never
                 * comes round, and a Carry lane would glide toward its first point) */
                d->flags = (uint8_t)(d->flags | PA_FLAG_ACTIVE | PA_FLAG_WRAP_RESET);
                d->scale_off = f->ksc ? f->sco : 0;    /* the regions' one Scale, kept; else each in the values */
                d->scale_ctr1 = f->ksc ? f->sctr : 0;
                d->last_sent_valid = 0;
                inst->pg_want[di] = 0;
            }
            pa_write_end(inst); pa_unlock(inst);
            if (!done) return 0;
            pa_mark_dirty(inst);
            f->ti++;
            f->lph = FLL_COUNT;
            f->ri = 0; f->rin = 0; f->have = 0; f->pend = 0; f->need = 0;
        }
        /* the pressure lanes any region has, by pitch */
        f->an = 0;
        for (int i = 0; i < f->rn; i++) {
            const at_auto_t *a = at_r(tr, fl_src_slot(s, f->t, i));
            for (int l = 0; l < AT_MAX_LANES; l++) {
                if (a->pitch[l] == AT_LANE_FREE || !a->count[l]) continue;
                int dup = 0;
                for (int q = 0; q < f->an; q++) dup |= f->apitch[q] == a->pitch[l];
                if (!dup && f->an < AT_MAX_LANES) f->apitch[f->an++] = a->pitch[l];
            }
        }
        f->al = 0; f->lph = FLL_COUNT;
        f->ri = 0; f->rin = 0; f->have = 0; f->need = 0;
        f->phase = FL_AT;
        return 0;
    }
    case FL_AT: {
        const int dc = CLIP_HID0 + f->dst_row;
        if (f->an) {
            at_auto_t *da = (at_auto_t *)at_r(tr, dc);
            if (da == g_at_empty) {               /* a pressure block from the pool (the SPI thread never allocates) */
                if (!(da = at_w_pool(inst, tr, dc))) return 0;
                for (int l = 0; l < AT_MAX_LANES; l++) { da->pitch[l] = AT_LANE_FREE; da->count[l] = 0; }
                da->loop_len = 0;
            }
            while (f->al < f->an) {
                if (f->lph == FLL_COUNT) {
                    if (!fl_at_pass(inst, NULL)) return 0;
                    if (f->need > AT_MAX_POINTS) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }
                    __atomic_store_n(&da->count[f->al], 0, __ATOMIC_RELEASE);
                    da->pitch[f->al] = f->apitch[f->al];
                    f->ri = 0; f->rin = 0; f->have = 0; f->need = 0;
                    f->lph = FLL_WRITE;
                }
                if (!fl_at_pass(inst, da)) return 0;
                __atomic_store_n(&da->count[f->al], (uint16_t)f->need, __ATOMIC_RELEASE);
                f->al++;
                f->lph = FLL_COUNT;
                f->ri = 0; f->rin = 0; f->have = 0; f->need = 0;
            }
        }
        f->phase = FL_SWAP;
    }
    /* fall through */
    case FL_SWAP: {
        const uint8_t t = f->t;
        uint64_t old = 0;
        int playing_old = 0;
        for (int i = 0; i < s->rg_n[t]; i++) {
            old |= 1ull << s->rg[t][i].row;
            if (tr->active_clip == CLIP_HID0 + s->rg[t][i].row) playing_old = 1;
        }
        const int focused = !inst->playing && playing_old;
        song_rg_t r;
        memset(&r, 0, sizeof r);
        r.start = f->a0;
        r.len = f->span / (uint32_t)TICKS_PER_STEP;
        r.off = 0; r.row = f->dst_row; r.loop = 0;
        s->rg[t][0] = r;
        s->rg_n[t] = 1;
        s->hold[t] &= ~(1ull << f->dst_row);
        if (s->run == SONG_RUNNING && !((s->off >> t) & 1u)) {
            const uint32_t pos = song_pos(inst);
            if (pos >= r.start && pos < r.start + r.len) {
                /* goes on from the one region on this very tick */
                const uint32_t el = (pos - r.start) * (uint32_t)TICKS_PER_STEP + inst->master_tick_in_step;
                const uint32_t ct = song_content_ticks(tr, CLIP_HID0 + f->dst_row);
                song_carry_hand_off(inst, tr);
                track_launch_at(inst, t, CLIP_HID0 + f->dst_row, el);
                s->cur[t] = 0; s->cur_row[t] = f->dst_row; s->cur_start[t] = r.start;
                s->done &= (uint8_t)~(1u << t);
                s->stop_at[t] = inst->global_tick * (uint32_t)TICKS_PER_STEP + inst->master_tick_in_step + (ct > el ? ct - el : 0);
                s->stop_mask |= (uint8_t)(1u << t);
            } else {
                s->cur[t] = SONG_RG_NONE;
            }
        }
        if (focused) song_focus(inst, t, 0);
        for (int h = 0; h < SONG_ROWS; h++) if ((old >> h) & 1u) song_row_release(inst, t, h);
        s->job_err = SONG_JOB_OK;
        memset(f, 0, sizeof *f);
        memset(u, 0, sizeof *u);
        song_changed(inst);
        return 1;
    }
    }
    return 1;
}
