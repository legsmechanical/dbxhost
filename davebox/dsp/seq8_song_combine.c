/* seq8_song_combine.c — Combine: two held regions and everything between
 * them made ONE unique region, every track's copy baked; the signatures that
 * tell the range did not change meanwhile, and an empty clip fitted to a
 * region's length.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

/* ---- Combine ---------------------------------------------------------------
 *
 * Two held regions, and everything between them, made ONE unique region
 * from the first one's start to the last one's end: every track a copy of
 * its own in one hidden row index, gaps between the regions silent, and
 * every play effect (NOTE FX, HARMONY, DELAY, SEQ ARP) written into the
 * notes — BAKED. A linked region is walked from its Session clip, read and
 * never written; a unique one from its row. Each track's copy is Flatten's
 * range form (seq8_flatten.c), a song job of its own built into rows held
 * for it; then one swap puts the region in on every track at once, or — any
 * copy refused, the range changed meanwhile, or the transport started — lets
 * every row go and changes nothing. Only with the transport stopped (Josh,
 * 2026-11-30): the UI takes no input while it runs. */

/* A clip as the bake reads it, folded into h: its notes, steps, play
 * effects, Program, its drum lanes, its cc lanes' and pressure's points (an
 * Audio clip: its settings). Never what playback moves (its pass counters). */
#define CBH(v) (h = song_fnv1a(h, (uint32_t)(v)))
static uint32_t song_clip_sig1(const clip_t *c, uint32_t h) {
    CBH(c->length); CBH(c->loop_start); CBH(c->ticks_per_step);
    CBH((uint32_t)c->playback_dir << 8 | c->playback_audio_reverse); CBH(c->note_count);
    CBH((uint32_t)(uint16_t)c->program | (uint32_t)(uint16_t)c->bank_msb << 16); CBH((uint16_t)c->bank_lsb);
    for (int i = 0; i < c->note_count; i++) {
        const note_t *n = &c->notes[i];
        CBH(n->tick); CBH((uint32_t)n->gate | (uint32_t)n->pitch << 16 | (uint32_t)n->vel << 24); CBH(n->active);
    }
    const uint32_t ns = (uint32_t)c->loop_start + c->length < c->cap ? (uint32_t)c->loop_start + c->length : c->cap;
    for (uint32_t k = 0; k < ns; k++) {
        CBH((uint32_t)c->step_iter[k] | (uint32_t)c->step_random[k] << 8 | (uint32_t)c->step_ratchet[k] << 16);
        CBH((uint32_t)c->step_xrev[k] | (uint32_t)c->step_xsemi[k] << 8 | (uint32_t)c->step_xstart[k] << 16
            | (uint32_t)c->step_xlen[k] << 24);
    }
    const uint8_t *p = (const uint8_t *)&c->pfx_params;
    for (size_t k = 0; k < sizeof c->pfx_params; k++) CBH(p[k]);
    for (int k = 0; k < NUM_TRACKS; k++) CBH((uint32_t)c->cond_resp[k] | (uint32_t)(uint8_t)c->cond_oct[k] << 8 | (uint32_t)c->cond_when[k] << 16);
    CBH(c->cond_lock);
    return h;
}
/* An empty clip made for a region by the region clip editor's switch takes
 * the region's length, as far as the clip holds (Josh, 2026-12-02: "default
 * length for newly created clip should be region length"); from there it is
 * any clip's length to change. Only a clip that is new to the song: a unique
 * region's copy always; a linked Session clip only while it is still as a
 * fresh clip is (its default length, no region linking it) — one the user
 * sized, or another region plays, keeps its length. A drum clip's every lane,
 * all or none. A Session Audio or Slicer clip's length is left alone.
 * Lengths in each clip's own steps (its resolution), so it spans the region. */
static int song_fit_wants(const seq8_instance_t *inst, int t, int c, int session) {
    const seq8_track_t *tr = &inst->tracks[t];
    if (session && (tr->pad_mode == PAD_MODE_AUDIO || tr->pad_mode == PAD_MODE_SLICER)) return 0;
    if (song_slot_has_content(inst, t, c)) return 0;
    if (!session) return 1;
    const clip_t *cl = &tr->clips[c];
    if (cl->length != SEQ_STEPS_DEFAULT || cl->ticks_per_step != TICKS_PER_STEP || cl->loop_start) return 0;
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[c])
        for (int l = 0; l < DRUM_LANES; l++) {
            const clip_t *lc = &dl_r(tr->drum_clips[c], l)->clip;
            if (lc->length != SEQ_STEPS_DEFAULT || lc->ticks_per_step != TICKS_PER_STEP || lc->loop_start) return 0;
        }
    for (int i = 0; i < inst->song.rg_n[t]; i++)
        if (SONG_RG_LINKED(&inst->song.rg[t][i]) && SONG_RG_SLOT(&inst->song.rg[t][i]) == c) return 0;
    return 1;
}
/* What the fit needs to be had at once: a drum clip's lanes (and a drum clip,
 * if the slot has none). */
static int song_fit_ready(const seq8_instance_t *inst, int t, int c) {
    const seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode != PAD_MODE_DRUM) return 1;
    const drum_clip_t *dc = tr->drum_clips[c];
    uint32_t have = inst->lane_ring_head - inst->lane_ring_tail, want = 0;
    for (const lane_blk_t *b = inst->lane_free; b && have < DRUM_LANES; b = b->free_next) have++;
    for (int l = 0; l < DRUM_LANES; l++) want += (uint32_t)!(dc && dl_owned(dc, l));
    if (have < want) return 0;
    return dc || inst->dc_ring_tail != __atomic_load_n(&inst->dc_ring_head, __ATOMIC_ACQUIRE);
}
static uint16_t song_fit_steps(const clip_t *cl, uint32_t len) {
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t m = cl->cap > cl->loop_start ? cl->cap - cl->loop_start : 1u;
    uint32_t n = (len * TICKS_PER_STEP + tps - 1) / tps;
    if (n < 1) n = 1;
    return (uint16_t)(n < m ? n : m);
}
/* (song_fit_wants and song_fit_ready said yes) */
static void song_fit_empty(seq8_instance_t *inst, int t, int c, uint32_t len) {
    seq8_track_t *tr = &inst->tracks[t];
    const int live = c == (int)tr->active_clip;
    if (!len) return;
    if (tr->pad_mode == PAD_MODE_DRUM) {
        drum_clip_t *dc = tr->drum_clips[c];
        if (!dc) {
            if (!(dc = dc_ring_take(inst))) return;      /* (song_fit_ready: never) */
            __atomic_store_n(&tr->drum_clips[c], dc, __ATOMIC_RELEASE);
        }
        for (int l = 0; l < DRUM_LANES; l++) {
            drum_lane_t *dl = dl_w(inst, dc, l);
            if (!dl) continue;                            /* (song_fit_ready: never) */
            dl->clip.length = song_fit_steps(&dl->clip, len);
            if (!live) continue;                          /* (the lane playheads are the playing clip's) */
            const uint16_t le = (uint16_t)(dl->clip.loop_start + dl->clip.length);
            if (tr->drum_current_step[l] < dl->clip.loop_start || tr->drum_current_step[l] >= le)
                tr->drum_current_step[l] = dl->clip.loop_start;
            if (inst->playing) drum_lane_anchor_dc(inst, tr, dc, l);
        }
    }
    {
        clip_t *cl = &tr->clips[c];
        cl->length = song_fit_steps(cl, len);
        if (live) {                                       /* as the length key does */
            const uint16_t le = (uint16_t)(cl->loop_start + cl->length);
            if (tr->current_step < cl->loop_start || tr->current_step >= le) tr->current_step = cl->loop_start;
            if (inst->playing) {
                const uint16_t mtps = cl->ticks_per_step > 0 ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
                const uint32_t el = (uint32_t)inst->global_tick * (uint32_t)TICKS_PER_STEP + (uint32_t)inst->master_tick_in_step;
                tr->current_step = (uint16_t)(cl->loop_start + ((el / mtps) % cl->length));
                tr->tick_in_step = (uint16_t)(el % mtps);
            }
        }
    }
    rui_mark(inst, t, c);
    inst->state_dirty = 1;
}
static uint32_t song_clip_sig(const seq8_instance_t *inst, int t, int sc, uint32_t h) {
    const seq8_track_t *tr = &inst->tracks[t];
    CBH(sc);
    if (tr->pad_mode == PAD_MODE_AUDIO || tr->pad_mode == PAD_MODE_SLICER) {
        const au_clip_t *a = &inst->au_store[t][sc];
        CBH(a->gen); CBH(a->rstart); CBH(a->rend); CBH(a->rspan); CBH(a->rot);
        CBH((uint32_t)(uint8_t)a->pitch | (uint32_t)(uint8_t)a->detune << 8 | (uint32_t)(uint8_t)a->gain_db << 16 | (uint32_t)a->dir << 24);
        CBH((uint32_t)a->sync | (uint32_t)a->shot << 8 | (uint32_t)a->freerun << 16); CBH(a->bpm10); CBH(a->speed_pm);
        CBH((uint32_t)(uint16_t)a->nudge_ms);
    }
    h = song_clip_sig1(&tr->clips[sc], h);
    const drum_clip_t *dc = tr->pad_mode == PAD_MODE_DRUM ? tr->drum_clips[sc] : NULL;
    for (int l = 0; dc && l < DRUM_LANES; l++) {
        if (!dl_owned(dc, l)) continue;
        const drum_lane_t *dl = dl_r(dc, l);
        CBH(l); CBH(tr->drum_lane_note[l]);
        const uint8_t *p = (const uint8_t *)&dl->pfx_params;
        for (size_t k = 0; k < sizeof dl->pfx_params; k++) CBH(p[k]);
        h = song_clip_sig1(&dl->clip, h);
    }
    for (int e = 0; e < PA_MAX_ENTRIES; e++) {
        const pa_entry_t *pe = &inst->pa_entries[e];
        if (!pe->used || pe->track != t || pe->clip != sc) continue;
        CBH(pe->target); CBH(pe->count); CBH(pe->flags); CBH(pe->rest1); CBH(pe->loop_len); CBH(pe->loop_off);
        for (uint32_t k = 0; k < pe->count; k++) { CBH(pe->points[k].tick); CBH(pe->points[k].val); }
    }
    const at_auto_t *at = at_r(tr, sc);
    for (int l = 0; l < AT_MAX_LANES; l++) {
        CBH(at->pitch[l]); CBH(at->count[l]);
        for (int k = 0; k < at->count[l] && k < AT_MAX_POINTS; k++) { CBH(at->ticks[l][k]); CBH(at->vals[l][k]); }
    }
    CBH(at->loop_len);
    return h;
}

/* What a Combine of [a, b) is made from, folded into one number (taken when
 * it is asked for, and again at its swap: any difference, and it changes
 * nothing — REGION CHANGED). The regions in the range and every track's
 * entries there; on each track with any, every entry before the range too
 * (a chain carried on into it, and the lanes and pressure it inherits, are
 * read back from there) and the clips all of those play, as the bake reads
 * them. 0 when anything crosses an edge (the range is not regions). */
static uint32_t song_comb_sig(const seq8_instance_t *inst, uint32_t a, uint32_t b) {
    const song_t *s = &inst->song;
    uint32_t h = SONG_FNV_SEED;
    int any = 0;
    for (int k = 0; k < s->sr_n; k++) {
        const song_sr_t *w = &s->sr[k];
        const uint32_t e = w->start + w->len;
        if (e <= a || w->start >= b) continue;
        if (w->start < a || e > b) return 0;
        CBH(w->id); CBH(w->start); CBH(w->len); CBH(w->flags); CBH(w->tracks);
        any = 1;
    }
    for (int t = 0; t < SONG_TRACKS; t++) {
        int in = 0;
        for (int i = 0; i < s->rg_n[t]; i++) {
            const song_span_t sp = song_sp(s, t, i);
            const uint32_t e = sp.start + sp.len;
            if (e <= a || sp.start >= b) continue;
            if (sp.start < a || e > b) return 0;
            in = 1;
        }
        if (!in) continue;
        uint8_t seen[CLIP_SLOTS] = { 0 };
        for (int i = 0; i < s->rg_n[t] && song_st(s, t, i) < b; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const song_span_t sp = song_sp(s, t, i);
            CBH(t); CBH(sp.start); CBH(sp.len); CBH(r->off);
            CBH((uint32_t)r->row | (uint32_t)r->lnk << 8 | (uint32_t)r->id << 24);
            CBH((uint32_t)r->e.cin | (uint32_t)r->e.cout << 8 | (uint32_t)r->e.cat << 16); CBH(r->e.cq); CBH(r->e.ce); CBH(r->e.c0);
            const int sc = SONG_RG_LINKED(r) ? SONG_RG_SLOT(r) : CLIP_HID0 + r->row;
            if (sc < 0 || sc >= CLIP_SLOTS || seen[sc]++) continue;
            h = song_clip_sig(inst, t, sc, h);
        }
    }
    return any ? (h | 1u) : 0;
}
#undef CBH

/* What one track's copy may take from the song's memory: its two rows grown
 * to the span (a drum track's: one per lane any of its regions plays). */
static size_t song_comb_cost(const seq8_instance_t *inst, int t, uint32_t a, uint32_t b) {
    const song_t *s = &inst->song;
    const seq8_track_t *tr = &inst->tracks[t];
    const uint32_t cap = (b - a + 1 + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
    size_t one = 0;
    if (cap > SEQ_STEPS) for (int k = 0; k < CB_N; k++) one += cb_have(k, cap > CLIP_CAP_MAX ? CLIP_CAP_MAX : cap);
    if (tr->pad_mode != PAD_MODE_DRUM) return 2 * one;
    uint32_t seen = 0;                            /* (a unit per lane any region plays) */
    int units = 0;
    for (int i = 0; i < s->rg_n[t]; i++) {
        const song_rg_t *r = &s->rg[t][i];
        const song_span_t sp = song_sp(s, t, i);
        if (sp.start + sp.len <= a || sp.start >= b) continue;
        const int sc = SONG_RG_LINKED(r) ? SONG_RG_SLOT(r) : CLIP_HID0 + r->row;
        const drum_clip_t *dc = tr->drum_clips[sc];
        for (int l = 0; dc && l < DRUM_LANES; l++)
            if (dl_owned(dc, l) && !((seen >> l) & 1u)) { seen |= 1u << l; units++; }
    }
    return 2 * (size_t)(units ? units : 1) * one;
}

/* Is track t playing a BAKED region's copy (its play effects in its notes)?
 * A carried note across such a region's edge is matched by what it sounds
 * (song_carry_end_out); a drum note there without its lane (FL_PAD_KEY) by
 * its note. A Combine's baked drum copy is not one: its baked lanes' notes
 * all carry their lane, and a lane kept live is played as live. */
static int song_track_baked_scan(const seq8_instance_t *inst, int t, int c) {
    const song_t *s = &inst->song;
    const int i = song_rg_on_clip(s, t, c);
    if (i < 0) return 0;
    const song_rg_t *r = &s->rg[t][i];
    if (r->e.bk) return inst->tracks[t].pad_mode != PAD_MODE_DRUM;
    const int k = song_sr_id(s, r->id);
    return k >= 0 && (s->sr[k].flags & SONG_SR_BAKED);   /* (a Combine saved before the mark was per track) */
}
/* Asked per note (pfx_note_on, the arp, a carried note): the scan's answer
 * kept per track until gen, the clip or the track's kind moves. Under the
 * tests every answer is checked against the scan. */
static int song_track_baked(const seq8_instance_t *inst, int t) {
    const int c = inst->tracks[t].active_clip;
    if (c < CLIP_HID0 || t < 0 || t >= SONG_TRACKS) return 0;
    song_t *s = (song_t *)&inst->song;      /* (the cache only: the tables are read) */
    const uint8_t pm = inst->tracks[t].pad_mode;
    if (!s->bkc[t].ok || s->bkc[t].gen != s->gen || s->bkc[t].clip != (uint8_t)c || s->bkc[t].pm != pm) {
        s->bkc[t].v = (uint8_t)song_track_baked_scan(inst, t, c);
        s->bkc[t].gen = s->gen;
        s->bkc[t].clip = (uint8_t)c;
        s->bkc[t].pm = pm;
        s->bkc[t].ok = 1;
    }
#ifdef SEQ8_TESTING
    if (s->bkc[t].v != song_track_baked_scan(inst, t, c)) {
        fprintf(stderr, "SONG_GEN: song_track_baked's kept answer for track %d is stale (gen %u)\n", t, (unsigned)s->gen);
        abort();
    }
#endif
    return s->bkc[t].v;
}

/* Combine the regions over steps pa and pb (two different regions, either
 * order) and all between: queued, answered once by its swap. */
static int song_combine(seq8_instance_t *inst, uint32_t pa, uint32_t pb) {
    song_t *s = &inst->song;
    const int ka = song_sr_at(s, pa), kb = song_sr_at(s, pb);
    if (ka < 0 || kb < 0 || ka == kb) return SONG_JOB_MOVED;
    if (s->uq.op) return SONG_JOB_QUEUE;
    /* only with the transport stopped (Josh, 2026-11-30): the UI offers it so;
     * a request that arrives while it runs is refused */
    if (inst->playing || s->run == SONG_RUNNING) return SONG_JOB_PLAYING;
    const int k0 = ka < kb ? ka : kb, k1 = ka < kb ? kb : ka;
    const uint32_t a = s->sr[k0].start, b = s->sr[k1].start + s->sr[k1].len;
    uint8_t mask = 0;
    int nu = 0;
    for (int k = k0; k <= k1; k++) {
        mask |= s->sr[k].tracks;
        nu += (s->sr[k].flags & SONG_SR_UNIQUE) != 0;
    }
    const uint32_t sig = song_comb_sig(inst, a, b);
    if (!sig || !mask) return SONG_JOB_MOVED;
    if (song_uq_count(s) - nu + 1 > SONG_UQ_MAX) return SONG_JOB_UFULL;
    /* the row indices it frees: the unique rows only its range used (an
     * Audio track keeps a plain unique region's row, a part of its
     * composite, as it was: only a composite's own row goes there). What it
     * takes is counted once the rows are chosen, below. */
    uint64_t gone = 0;
    {
        uint64_t inr = 0, out = 0;
        for (int t = 0; t < SONG_TRACKS; t++) {
            const int au = inst->tracks[t].pad_mode == PAD_MODE_AUDIO;
            out |= s->prows[t] | s->hold[t];
            for (int i = 0; i < s->rg_n[t]; i++) {
                const song_rg_t *r = &s->rg[t][i];
                const int in = !(song_rg_end(s, t, i) <= a || song_st(s, t, i) >= b);
                if (SONG_RG_LINKED(r)) continue;
                if (in && !(au && !song_comp(inst, t, r))) inr |= 1ull << r->row;
                else out |= 1ull << r->row;
            }
        }
        gone = inr & ~out;
    }
    /* the copy's row and the row it is walked through: one index each across the tracks */
    const int h = song_shared_row(inst, mask, 0, 0);
    const int h2 = h >= 0 ? song_shared_row(inst, mask, 0, 1ull << h) : -1;
    if (h < 0 || h2 < 0) return SONG_JOB_NOROW;
    int n = 0;
    size_t cost = 0;
    /* an Audio track: a COMPOSITE, its parts the regions in the range as they
     * play — a unique one's row named as it is, a linked one copied (its
     * span, from its Session clip: never written) into a row of its own */
    uint8_t cnp[SONG_TRACKS] = { 0 }, cprow[SONG_TRACKS][AU_PARTS], cbuilt[SONG_TRACKS][AU_PARTS];
    uint32_t cpst[SONG_TRACKS][AU_PARTS], cpln[SONG_TRACKS][AU_PARTS], cpoff[SONG_TRACKS][AU_PARTS];
    song_uq_plan_t pp[SONG_TRACKS * AU_PARTS];     /* (each Audio track's own AU_PARTS at most) */
    int npp = 0;
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((mask >> t) & 1u)) continue;
        if (inst->tracks[t].pad_mode != PAD_MODE_AUDIO) {
            n++;
            cost += song_comb_cost(inst, t, a, b);
            continue;
        }
        int np = 0;
        uint64_t taken = (1ull << h) | (1ull << h2);
        for (int i = 0; i < s->rg_n[t]; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const song_span_t sp = song_sp(s, t, i);
            if (sp.start + sp.len <= a || sp.start >= b) continue;
            const au_clip_t *ca = song_comp(inst, t, r);
            if (ca) {
                int got = np;
                if (song_comp_window(ca, r->off, sp.len, sp.start - a, cprow[t], cpst[t], cpln[t], cpoff[t], &got, AU_PARTS) < 0)
                    return SONG_JOB_PARTS;
                for (int k = np; k < got; k++) cbuilt[t][k] = 0;
                np = got;
                continue;
            }
            if (np >= AU_PARTS || npp >= SONG_TRACKS * AU_PARTS) return SONG_JOB_PARTS;
            cpst[t][np] = sp.start - a; cpln[t][np] = sp.len; cbuilt[t][np] = 0;
            if (SONG_RG_LINKED(r)) {
                const int rr = song_shared_row(inst, (uint8_t)(1u << t), 0, taken);
                if (rr < 0)                      /* every index busy on this track: past the cap, SONG FULL */
                    return song_uq_rows(s) - __builtin_popcountll(gone) + 2 > SONG_UQ_MAX ? SONG_JOB_UFULL : SONG_JOB_NOROW;
                taken |= 1ull << rr;
                pp[npp] = song_uq_p(t, SONG_RG_SLOT(r), sp.start, sp.len, r->off, rr, 0, 0xFF);
                song_au_entry(inst, t, i, &pp[npp].off, &pp[npp].foff);
                npp++;
                cprow[t][np] = (uint8_t)rr; cpoff[t][np] = 0; cbuilt[t][np] = 1;
            } else {
                cprow[t][np] = r->row; cpoff[t][np] = r->off;
            }
            np++;
        }
        cnp[t] = (uint8_t)np;
    }
    {   /* the row indices in use once it is in, exactly: those in use now
         * (every track's, one index counted once), less what it frees, and
         * the copy's row and each linked Audio part's copy row (an index
         * another track already uses costs nothing). The walk's row (h2) is
         * held only while the copies are built. */
        uint64_t use = song_rows_in_use(s);
        use = (use & ~gone) | (1ull << h);
        for (int x = 0; x < npp; x++) use |= 1ull << pp[x].row;
        if (__builtin_popcountll(use) > SONG_UQ_MAX) return SONG_JOB_UFULL;
    }
    if (n + npp + 1 > song_queue_room(s)) return SONG_JOB_QUEUE;
    for (int x = 0; x < npp; x++) cost += song_uq_cost(inst, &pp[x]);
    if (!song_affords(inst, cost)) return SONG_JOB_FULL;
    {
        song_sr_t w;
        memset(&w, 0, sizeof w);
        w.start = a; w.len = b - a;
        song_uq_open(s, SONG_UQ_COMBINE, &w);
    }
    s->uq.csig = sig;
    s->uq.ccolor = s->sr[ka].color;                 /* the held anchor's; 0: the unique default */
    memcpy(s->cnp, cnp, sizeof cnp);
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int k = 0; k < cnp[t]; k++) {
            s->cprow[t][k] = cprow[t][k]; s->cbuilt[t][k] = cbuilt[t][k];
            s->cpst[t][k] = cpst[t][k]; s->cpln[t][k] = cpln[t][k]; s->cpoff[t][k] = cpoff[t][k];
        }
    for (int x = 0; x < npp; x++) {
        /* a linked Audio region's copy: built as Make unique builds one (its
         * row held; its part of no row bookkeeping but its own) */
        const song_uq_plan_t *q = &pp[x];
        song_job_t *j = &s->job[s->job_head % SONG_JOBS];
        const int un = song_uq_plan_unrolls(inst, q);
        memset(j, 0, sizeof *j);
        j->t = q->t; j->kind = SONG_JOB_UQB; j->src = q->src;
        j->start = q->start; j->len = q->len; j->off = q->off;
        j->row = q->row; j->asis = (uint8_t)!un; j->role = 0xFF; j->foff = q->foff;
        j->quiet = 1;
        j->cost = (uint32_t)song_uq_cost(inst, q);
        s->promised += j->cost;
        s->hold[q->t] |= 1ull << q->row;
        s->uq.need[q->t]++;
        s->job_head++;
    }
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((mask >> t) & 1u)) continue;
        if (inst->tracks[t].pad_mode == PAD_MODE_AUDIO) {
            s->hold[t] |= 1ull << h;                 /* its composite's row */
            s->uq.want |= (uint8_t)(1u << t);
            s->uq.row[t] = (uint8_t)h;
            continue;
        }
        song_job_t *j = &s->job[s->job_head % SONG_JOBS];
        memset(j, 0, sizeof *j);
        j->t = (uint8_t)t; j->kind = SONG_JOB_FLATTEN;
        j->start = a; j->len = b - a;
        j->row = (uint8_t)h; j->fscr = (uint8_t)h2;
        j->quiet = 1;
        j->cost = (uint32_t)song_comb_cost(inst, t, a, b);
        s->promised += j->cost;
        s->hold[t] |= (1ull << h) | (1ull << h2);
        s->uq.want |= (uint8_t)(1u << t);
        s->uq.need[t] = 1;
        s->uq.row[t] = (uint8_t)h;
        s->uq.stage[t] = (uint8_t)h2;               /* (let go at the swap) */
        s->job_head++;
    }
    song_uq_close(inst);
    return SONG_ANS_NONE;
}

/* The Combine's swap (its copies all built): the regions in the range out,
 * the one region in, on every track at once. SONG_JOB_OK, or why not —
 * nothing changed then. */
static int song_comb_apply(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_uq_t *q = &s->uq;
    const uint32_t a = q->start, b = q->start + q->len;
    uint64_t old[SONG_TRACKS] = { 0 };
    if (!q->csig || song_comb_sig(inst, a, b) != q->csig) return SONG_JOB_MOVED;
    /* the transport started while the copies were built (a clock or a start
     * from outside): nothing changes under it — the Combine is refused */
    if (inst->playing || s->run == SONG_RUNNING) return SONG_JOB_PLAYING;
    /* each track's edges a linked clip carried straight on across (the
     * copy was walked so: its passes from the chain's launch): kept on the
     * combined region, so it goes on across them unlaunched, as it did */
    song_edge_t edge[SONG_TRACKS];
    memset(edge, 0, sizeof edge);
    for (int t = 0; t < SONG_TRACKS; t++)
        if (((q->want >> t) & 1u) && inst->tracks[t].pad_mode != PAD_MODE_AUDIO) song_comb_edge(inst, t, a, b, &edge[t]);
    for (int t = 0; t < SONG_TRACKS; t++) {
        for (int i = s->rg_n[t] - 1; i >= 0; i--) {
            const song_rg_t *r = &s->rg[t][i];
            if (song_rg_end(s, t, i) <= a || song_st(s, t, i) >= b) continue;
            if (!SONG_RG_LINKED(r)) old[t] |= 1ull << r->row;
            song_rg_remove(inst, t, i, 0);
        }
    }
    for (int k = s->sr_n - 1; k >= 0; k--)
        if (s->sr[k].start >= a && s->sr[k].start < b) song_sr_remove(s, k);
    song_sr_t w;
    memset(&w, 0, sizeof w);
    w.start = a; w.len = b - a;
    w.id = song_sr_take_id(s);
    w.flags = SONG_SR_UNIQUE;
    w.color = q->ccolor;
    song_sr_put(s, &w);
    for (int t = 0; t < SONG_TRACKS; t++) {
        if (!((q->want >> t) & 1u)) continue;
        if (inst->tracks[t].pad_mode == PAD_MODE_AUDIO) {
            /* the composite, into its row (no sample: its parts play) */
            const int c = CLIP_HID0 + q->row[t];
            hid_row_ensure(inst, q->row[t]);
            au_clip_reset(inst, t, c);
            clip_init(&inst->tracks[t].clips[c]);
            au_clip_t *cl = au_slot(inst, t, c);
            cl->pspan = b - a;
            for (int k = 0; k < s->cnp[t]; k++) {
                cl->prow[k] = s->cprow[t][k]; cl->pst[k] = s->cpst[t][k];
                cl->pln[k] = s->cpln[t][k]; cl->poff[k] = s->cpoff[t][k];
            }
            /* the count last, released: the save worker reads it (acquire)
             * and then the parts, so it never sees a half-written composite */
            __atomic_store_n(&cl->npart, s->cnp[t], __ATOMIC_RELEASE);
        }
        song_pl_t p;
        song_rg_t *r = &p.r;
        memset(&p, 0, sizeof p);
        p.start = a; p.len = b - a; r->off = 0;
        r->row = q->row[t]; r->id = w.id;
        song_edge_keep(&r->e, &edge[t], (q->cbk >> t) & 1u);
        song_rg_insert(s, t, &p);
    }
    song_parts_sync(inst);                           /* (the old rows a composite names stay) */
    /* the rows the old regions played go (the transport is stopped: nothing plays them) */
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int x = 0; x < SONG_ROWS; x++) if ((old[t] >> x) & 1u) song_row_release(inst, t, x);
    return SONG_JOB_OK;
}
