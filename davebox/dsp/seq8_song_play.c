/* seq8_song_play.c — playback: what each track plays as the song runs (placed
 * on its region every step, a clip carried on across a region's edge, an
 * Audio track's sample), a take kept inside its region, the song's start,
 * end and count-in, and the region clip editor's focus.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

static void follow_request_start(seq8_instance_t *inst, uint8_t kind);
static void follow_request_stop(seq8_instance_t *inst);
static void transport_restart(seq8_instance_t *inst);
static void track_launch_at(seq8_instance_t *inst, int t, int clip, uint32_t elapsed);

/* ---- a track's song playback state ------------------------------------ */

/* THE stop of what a track plays: no clip running, none waiting to relaunch
 * or queued. */
static void song_trk_stop(seq8_track_t *tr) {
    tr->clip_playing  = 0;
    tr->will_relaunch = 0;
    tr->queued_clip   = -1;
}
/* ...and silent where the song holds nothing for it (a gap, or between a
 * composite's parts): no page stop pending, nothing due to dispatch. */
static void song_trk_halt(seq8_track_t *tr) {
    song_trk_stop(tr);
    tr->pending_page_stop  = 0;
    tr->step_dispatch_mask = 0;
    tr->next_early_mask    = 0;
}
/* Track t no longer on the region it was playing (an edit moved or removed
 * it): placed again on the next step, even into a gap (song_t.replace). */
static void song_cur_lose(song_t *s, int t) {
    s->cur_id[t] = 0;
    s->replace |= (uint8_t)(1u << t);
}
/* What track t now plays: a copy's row (lnk 0) or a link's slot + 1 (row
 * SONG_RG_NONE), from the region starting at `start`; lnk_on says whether
 * the song put it on a Session clip. */
static void song_cur_mark(song_t *s, int t, uint8_t row, uint8_t lnk, uint32_t start) {
    s->cur_row[t] = row;
    s->cur_lnk[t] = lnk;
    s->cur_start[t] = start;
    if (lnk) s->lnk_on |= (uint8_t)(1u << t);
    else s->lnk_on &= (uint8_t)~(1u << t);
}
/* ...on region i, on the place it holds now (song_t.replace cleared). */
static void song_cur_on(song_t *s, int t, int i, uint8_t row, uint8_t lnk, uint32_t start) {
    song_cur_to(s, t, i);
    song_cur_mark(s, t, row, lnk, start);
    s->replace &= (uint8_t)~(1u << t);
}
/* No track's clip launch or page stop waiting (the song places every track
 * itself). */
static void song_unqueue_all(seq8_instance_t *inst) {
    for (int t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].queued_clip = -1;
        inst->tracks[t].pending_page_stop = 0;
    }
}
/* The song running no more: nothing entering, coming back, jumping, taken
 * off or re-placed, and no track on a region. */
static void song_run_clear(song_t *s) {
    s->run = SONG_OFF;
    s->enter = 0;
    s->back = 0;
    s->jump_on = 0;
    s->off = 0;
    s->replace = 0;
    memset(s->cur_id, 0, sizeof s->cur_id);
}

/* ---- playback ---------------------------------------------------------- */

/* Do ticks x and y into slot c's clip land on the same place (step,
 * direction, tick in step), for the clip and each owned drum lane? */
static int song_same_place(const seq8_track_t *tr, int c, uint32_t x, uint32_t y) {
    uint16_t s1, t1, s2, t2; int8_t p1, p2;
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[c]) {
        const drum_clip_t *dc = tr->drum_clips[c];
        for (int l = 0; l < DRUM_LANES; l++) {
            if (!dl_owned(dc, l)) continue;
            clip_anchor_pos(&dl_r(dc, l)->clip, x, &s1, &p1, &t1);
            clip_anchor_pos(&dl_r(dc, l)->clip, y, &s2, &p2, &t2);
            if (s1 != s2 || p1 != p2 || t1 != t2) return 0;
        }
        return 1;
    }
    clip_anchor_pos(&tr->clips[c], x, &s1, &p1, &t1);
    clip_anchor_pos(&tr->clips[c], y, &s2, &p2, &t2);
    return s1 == s2 && p1 == p2 && t1 == t2;
}

/* ...and does track t's clip c, left at tick x of its time, carry straight
 * on at tick y? At the same place — and a Shot, heard once, only at that very
 * time: a split's second half does; the same region placed again is a launch
 * of its own, and plays it again. */
static int song_goes_on(const seq8_instance_t *inst, int t, int c, uint32_t x, uint32_t y) {
    return (x == y || !au_shot(inst, t, c)) && song_same_place(&inst->tracks[t], c, x, y);
}

/* Does region i of track t carry straight on from the one playing? Two
 * adjacent links to the SAME Session slot, the second starting exactly where
 * the first ends, and the second's phase (its offset) landing where the clip
 * already is: the clip plays on through the boundary with no relaunch (a
 * relaunch resends its program change and restarts its Iter and lanes).
 * When the phase would jump (the first region is not a whole number of
 * passes, or the second starts elsewhere in the clip, as a copied piece
 * may), it relaunches at the second's own phase, so playing through and
 * starting inside the second region always sound the same. */
static int song_continues_part(const seq8_instance_t *inst, int t, int i);
static int song_continues(const seq8_instance_t *inst, int t, int i) {
    const song_t *s = &inst->song;
    const int c = song_cur(s, t);
    if (song_continues_part(inst, t, i)) return 1;
    if (i < 0 || c == SONG_RG_NONE || i != c + 1 || i >= s->rg_n[t]) return 0;
    const song_rg_t *a = &s->rg[t][c], *b = &s->rg[t][i];
    const song_span_t ap = song_sp(s, t, c);
    if (!(SONG_RG_LINKED(a) && SONG_RG_LINKED(b) && a->lnk == b->lnk && s->cur_lnk[t] == a->lnk
          && s->cur_start[t] == ap.start && ap.start + ap.len == song_st(s, t, i))) return 0;
    return song_goes_on(inst, t, SONG_RG_SLOT(b), (a->off + ap.len) * (uint32_t)TICKS_PER_STEP,
                        b->off * (uint32_t)TICKS_PER_STEP);
}

/* ...or a composite's part carrying straight on into the next piece of the
 * same part (a combined region split inside one of its parts: both pieces
 * name its row): the same row, end to start, at the same place in it — it
 * plays on, as the part did before the cut. */
static int song_continues_part(const seq8_instance_t *inst, int t, int i) {
    const song_t *s = &inst->song;
    if (i < 0 || i >= s->rg_n[t] || s->cur_lnk[t] || s->cur_row[t] >= SONG_ROWS || song_cur(s, t) == SONG_RG_NONE) return 0;
    const song_rg_t *r = &s->rg[t][i];
    if (!song_comp(inst, t, r) && !(song_cur(s, t) < s->rg_n[t] && song_comp(inst, t, &s->rg[t][song_cur(s, t)]))) return 0;
    song_pl_t b;
    const uint32_t pos = song_st(s, t, i);          /* (only at its start: where the last piece ended) */
    if (song_pos(inst) != pos || !song_view(inst, t, i, pos, &b) || b.r.row != s->cur_row[t] || b.start != pos) return 0;
    if (song_cur(s, t) >= s->rg_n[t] || song_rg_end(s, t, song_cur(s, t)) != pos) return 0;
    song_pl_t a;
    if (!song_view(inst, t, song_cur(s, t), pos - 1, &a) || a.r.row != b.r.row || a.start != s->cur_start[t]) return 0;
    return song_goes_on(inst, t, CLIP_HID0 + b.r.row, (a.r.off + (pos - a.start)) * (uint32_t)TICKS_PER_STEP,
                        b.r.off * (uint32_t)TICKS_PER_STEP);
}

/* Does linked region k of track t carry its clip straight on from region
 * k - 1 (the same Session slot, end to start, its phase where the clip
 * already is)? The song's own rule (song_continues), without asking what
 * plays now: a Combine's walk reads it too. */
static int song_link_cont(const seq8_instance_t *inst, int t, int k) {
    const song_t *s = &inst->song;
    if (t < 0 || t >= SONG_TRACKS || k < 1 || k >= s->rg_n[t]) return 0;
    const song_rg_t *a = &s->rg[t][k - 1], *b = &s->rg[t][k];
    if (!(SONG_RG_LINKED(a) && SONG_RG_LINKED(b) && a->lnk == b->lnk)) return 0;
    const song_span_t ap = song_sp(s, t, k - 1);
    return ap.start + ap.len == song_st(s, t, k)
        && song_goes_on(inst, t, SONG_RG_SLOT(b), (a->off + ap.len) * (uint32_t)TICKS_PER_STEP,
                        b->off * (uint32_t)TICKS_PER_STEP);
}

/* (a combined copy's edges: their own section, below) */
static int song_edge_cont(const seq8_instance_t *inst, int t, int i, uint32_t *el, uint32_t *e0);
static void song_chain_pos(const seq8_instance_t *inst, int t, int k, uint32_t *el, uint32_t *e0);
static int song_au_goes_on(const seq8_instance_t *inst, int t, int k, uint32_t *el, uint32_t *e0);
static void song_au_entry(const seq8_instance_t *inst, int t, int i, uint32_t *off, uint32_t *foff);
static int song_edge_cont_now(const seq8_instance_t *inst, int t, int i);
static void song_edge_go_on(seq8_instance_t *inst, int t, int i);
static void song_at_hold(seq8_instance_t *inst, int t, int c);

/* An Audio track's sample, kept playing over a clip change: the launch
 * marked the clip as just started (its voice would start again), so what the
 * engine knew is put back and every place it keys on the clip names the new
 * one. Only for a clip that holds the same audio, at the same place. */
/* A Shot's time once it is over for good (song_au_origin): */
#define SONG_AU_OVER (1u << 28)              /* ticks: weeks, and within what the state file holds */
/* An Audio track's unique copy, row c just copied from slot src for the
 * span `len` steps long that starts `off` steps into it, made that span: its
 * clip as long (at the coarsest resolution that holds it — grown when none
 * does), its counter from 0, and its ORIGIN (au_clip_t): what the region it
 * came from played over the span, as runs of its Session clip's time — from
 * that clip when src is one (its region entered `foff` steps in), else
 * through src's own runs, round src's own loop as many times as the span
 * goes round it (a copy of a copy made longer). So made longer later it
 * repeats only its span, and each part of an edit only itself (Josh's
 * ruling: as every other track type). 1 done, 0 not yet (its clip growing),
 * -1 refused (the song's memory, or more runs than a copy holds). */
static int song_au_origin(seq8_instance_t *inst, int t, int src, int c, uint32_t off, uint32_t len, uint32_t foff) {
    seq8_track_t *tr = &inst->tracks[t];
    const clip_t *sc = &tr->clips[src];
    clip_t *dc = &tr->clips[c];
    const au_clip_t *sa = au_slot(inst, t, src);
    au_clip_t *da = au_slot(inst, t, c);
    const uint32_t stps = sc->ticks_per_step ? sc->ticks_per_step : TICKS_PER_STEP;
    const uint32_t Ls = (uint32_t)sc->length * stps, span = len * (uint32_t)TICKS_PER_STEP;
    uint32_t tps = 0;
    if (sa->npart && sa->pspan && src != c) {
        /* a composite: the parts its window holds, a composite of its own */
        uint8_t row[AU_PARTS]; uint32_t pst[AU_PARTS], pln[AU_PARTS], poff[AU_PARTS];
        int n = 0;
        if (song_comp_window(sa, off, len, 0, row, pst, pln, poff, &n, AU_PARTS) < 0) return -1;
        da->pspan = len;
        for (int k = 0; k < AU_PARTS; k++) {
            da->prow[k] = k < n ? row[k] : 0; da->pst[k] = k < n ? pst[k] : 0;
            da->pln[k] = k < n ? pln[k] : 0; da->poff[k] = k < n ? poff[k] : 0;
        }
        __atomic_store_n(&da->npart, (uint8_t)n, __ATOMIC_RELEASE);   /* the count last (au_save_state acquires it) */
        return 1;
    }
    if (!da->name[0] || !Ls || !span || src == c) return 1;
    for (int k = 5; k >= 0 && !tps; k--)
        if (span % TPS_VALUES[k] == 0 && span / TPS_VALUES[k] <= dc->cap) tps = TPS_VALUES[k];
    if (!tps) {                                   /* longer than its clip holds: grown first */
        const uint32_t need = (span / (uint32_t)TICKS_PER_STEP + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
        if (need > CLIP_CAP_MAX || inst->cb_refused[t][c]) return -1;
        if (!inst->cb_pending[t][c]) (void)clip_grow_request(inst, t, c, need);
        return 0;
    }
    {
        uint32_t sat[AU_SEGS], slen[AU_SEGS];
        int n = 0;
        if (!au_org_on(sa)) {
            /* a Session clip: its own time, from where the span starts */
            sat[0] = off * (uint32_t)TICKS_PER_STEP; slen[0] = span; n = 1;
            da->olen = Ls; da->ols = (uint32_t)sc->loop_start * stps;
            da->fbase = foff * (uint32_t)TICKS_PER_STEP;
        } else {
            /* a copy: its runs from its counter at the span's start, round
             * its own loop (Ls) as often as the span goes */
            uint32_t x = (uint32_t)(((uint64_t)off * TICKS_PER_STEP) % Ls), left = span;
            while (left) {
                uint32_t rl;
                const uint32_t at = au_seg_at(sa, x, &rl);
                uint32_t part = Ls - x;
                if (rl && rl < part) part = rl;
                if (part > left) part = left;
                if (!part) part = left;
                if (n && sat[n - 1] + slen[n - 1] == at) slen[n - 1] += part;   /* (one run carrying on) */
                else {
                    if (n == AU_SEGS) return -1;
                    sat[n] = at; slen[n] = part; n++;
                }
                left -= part;
                x += part;
                if (x >= Ls) x = 0;
            }
            /* a Shot's span that starts where it was over for good — its
             * source's loop come round, or a run after its first — says so:
             * far past its one pass, a Free one's too, whose sample may be
             * many times its clip's length (the same place in it, an even
             * number of passes on) */
            if (sa->shot && (off * (uint32_t)TICKS_PER_STEP >= Ls || au_seg_of(sa, off * (uint32_t)TICKS_PER_STEP)))
                if (sat[0] < SONG_AU_OVER) sat[0] += SONG_AU_OVER / (2u * sa->olen) * (2u * sa->olen) + 2u * sa->olen;
            da->olen = sa->olen; da->ols = sa->ols; da->fbase = sa->fbase;
        }
        da->nseg = (uint8_t)n;
        for (int k = 0; k < AU_SEGS; k++) { da->osat[k] = k < n ? sat[k] : 0; da->osln[k] = k < n ? slen[k] : 0; }
    }
    dc->ticks_per_step = (uint16_t)tps;
    dc->loop_start = 0;
    dc->length = (uint16_t)(span / tps);
    dc->playback_dir = 0;                         /* (its audio plays forwards in time: Dir is the sample's) */
    return 1;
}

static uint32_t song_au_len(const seq8_track_t *tr, int c);
/* The ticks left of the song region track t plays now, when it is a copy
 * whose end is not its own loop coming round: past it, what its linked
 * region would read — its source playing on — is what the stretcher reads
 * (cend: what a region carrying on plays, what a stretcher's look ahead and
 * the frames held over into another clip's anchor heard from the linked
 * region). -1: none — a link, or this same copy again from its top right
 * there (a region after it, or the song's loop turning back onto it): then
 * it comes round by itself. */
/* The loop playback wraps at: the region clip editor's while it is open,
 * else the song loop while it is on. 0: none. */
static int song_lp(const song_t *s, uint32_t *a, uint32_t *b) {
    if (s->aud) { *a = s->aud_a; *b = s->aud_b; return 1; }
    if (s->loop_set && s->loop_on) { *a = s->loop_a; *b = s->loop_b; return 1; }
    return 0;
}

static double song_au_rest(seq8_instance_t *inst, int t) {
    const song_t *s = &inst->song;
    if (s->run != SONG_RUNNING || song_cur(s, t) == SONG_RG_NONE || song_cur(s, t) >= s->rg_n[t]) return -1.0;
    song_pl_t rv, nv;                            /* (a composite: its parts) */
    if (!song_view(inst, t, song_cur(s, t), song_pos(inst), &rv)) return -1.0;
    if (SONG_RG_LINKED(&rv.r)) return -1.0;
    {
        const uint32_t end = rv.start + rv.len;
        uint32_t la, lb;
        const uint32_t at = song_lp(s, &la, &lb) && lb == end ? la : end;
        const int i = song_rg_at(s, t, at);
        if (i >= 0 && song_view(inst, t, i, at, &nv) && !SONG_RG_LINKED(&nv.r) && nv.r.row == rv.r.row) {
            const uint32_t nl = song_au_len(&inst->tracks[t], CLIP_HID0 + nv.r.row);
            if (!nl || ((uint64_t)(at - nv.start + nv.r.off) * TICKS_PER_STEP) % nl == 0) return -1.0;
        }
    }
    const double now = (double)song_pos(inst) * TICKS_PER_STEP + (double)inst->master_tick_in_step;
    return (double)(rv.start + rv.len) * TICKS_PER_STEP - now;
}

/* Where track t's clip c is in its audio at counter `tick`, `pass` passes
 * since it was launched: the tick of its CYCLE (a ping-pong's two passes; a
 * song copy's through its origin, au_org_map), that cycle's length, and its
 * pass's loop start (*cyc, *ols). */
static uint32_t song_au_at(seq8_instance_t *inst, int t, int c, int64_t tick, uint32_t pass, uint32_t *cyc, uint32_t *ols) {
    const clip_t *lc = &inst->tracks[t].clips[c];
    const au_clip_t *ac = au_slot(inst, t, c);
    const uint32_t tps = lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP, L = (uint32_t)lc->length * tps;
    if (au_org_on(ac)) { *cyc = au_org_cyc(ac); *ols = ac->ols; return au_org_map(ac, tick, L); }
    *cyc = au_pp(ac) ? 2u * L : L; *ols = (uint32_t)lc->loop_start * tps;
    if (!L) return 0;
    {
        const int64_t w = ((tick % (int64_t)L) + L) % L;
        return (uint32_t)(au_pp(ac) && (pass & 1u) ? w + L : w);
    }
}
static uint32_t song_au_len(const seq8_track_t *tr, int c) {
    const clip_t *lc = &tr->clips[c];
    return (uint32_t)lc->length * (lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP);
}
/* Track t's Audio engine goes on from clip oldc in clip c, which plays the
 * same audio from here: its counter was old_now, the new clip's is new_now
 * (a copy's own counter starts at its span, not where its source was), so
 * what it last saw is taken over into the new clip's count, and the Warp
 * clock with it. */
static void song_au_carry(seq8_instance_t *inst, int t, int oldc, int c, int32_t last_tick, uint8_t free_on,
                          int32_t old_now, int32_t new_now) {
    au_track_t *at = &inst->au_trk[t];
    const uint32_t Lo = song_au_len(&inst->tracks[t], oldc), Ln = song_au_len(&inst->tracks[t], c);
    if (last_tick >= 0) {
        const int32_t d = Lo ? (int32_t)((((int64_t)old_now - last_tick) % (int64_t)Lo + Lo) % Lo) : 0;
        last_tick = new_now - d;
        if (last_tick < 0) last_tick = 0;
    }
    at->last_tick = last_tick;
    at->ownwrap = 0;                             /* (entered, not come round) */
    at->free_lt = -1;                            /* (Free: its count starts again in the new clip) */
    at->free_on = free_on;
    if (at->loop_clip == oldc) at->loop_clip = (uint8_t)c;
    if (at->pass_clip == oldc) at->pass_clip = (uint8_t)c;
    if (at->rmx_clip == oldc) at->rmx_clip = (uint8_t)c;
    if (at->w.clip == oldc) {
        at->w.clip = (uint8_t)c;
        au_warp_carry(inst, t, oldc, c, old_now, new_now, Ln);
    }
    for (int i = 0; i < AU_VOICES; i++) if (at->v[i].active && at->v[i].clip == oldc) at->v[i].clip = (uint8_t)c;
}
/* Do two Audio clips play the same audio the same way (a copy and its
 * source, or two copies of one source)? Where in it each starts is the
 * caller's (song_au_at). Gain is not asked: it moves no audio, and a voice
 * follows its clip's (a Gain lane on a copy — written into its own clip —
 * is not a different sound to carry over from). */
static int song_au_same(const seq8_instance_t *inst, int t, int a, int b) {
    const au_clip_t *x = &inst->au_store[t][a], *y = &inst->au_store[t][b];
    return x->name[0] && !strcmp(x->name, y->name) && x->mode == y->mode && x->sync == y->sync
        && x->rstart == y->rstart && x->rend == y->rend && x->rspan == y->rspan && x->pitch == y->pitch
        && x->detune == y->detune && x->dir == y->dir && x->shot == y->shot
        && x->freerun == y->freerun && x->speed_pm == y->speed_pm && x->nudge_ms == y->nudge_ms
        && x->rot == y->rot && x->bpm10 == y->bpm10;
}
/* ...and does clip c at counter new_now carry straight on from clip oldc,
 * whose counter is old_now (one past the tick it just played; old_lt what
 * the engine last saw of it: 0 there, its coming round is counted already)? */
static int song_au_continues(seq8_instance_t *inst, int t, int oldc, int c, int32_t old_now, int32_t old_lt, int32_t new_now) {
    uint32_t lo, so, ln, sn;
    const au_track_t *at = &inst->au_trk[t];
    if (!song_au_same(inst, t, oldc, c)) return 0;
    uint32_t pass = at->pass_clip == (uint8_t)oldc ? at->pass : 0;
    if (pass && old_now == 0 && old_lt == 0) pass--;
    const uint32_t a = song_au_at(inst, t, oldc, (int64_t)old_now - 1, pass, &lo, &so);
    const uint32_t b = song_au_at(inst, t, c, new_now, 0, &ln, &sn);
    /* (Free too: a copy's Free time runs from its linked region's entry, so
     * carrying on there its voice is what the linked region plays on with —
     * through a tempo change as well, which a fresh start would not be) */
    return lo && lo == ln && so == sn && (a + 1) % lo == b;
}
/* A Shot is heard once and a Free clip runs on a clock of its own: where one
 * is in its audio is not told from its place in its clip, only from its time
 * — a Shot's from its top, a Free Loop's from its launch. One of them? */
static int song_au_timed(const seq8_instance_t *inst, int t, int c) {
    return au_shot(inst, t, c) || (c < CLIP_SLOTS && inst->au_store[t][c].freerun);
}
/* ...the loop its audio is laid out on (start and length, ticks): a copy's
 * its source's. */
static uint64_t song_au_loop(const seq8_instance_t *inst, int t, int c) {
    const au_clip_t *cl = &inst->au_store[t][c];
    const clip_t *lc = &inst->tracks[t].clips[c];
    if (au_org_on(cl)) return (uint64_t)cl->ols << 32 | cl->olen;
    return (uint64_t)((uint32_t)lc->loop_start * (lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP)) << 32
         | song_au_len(&inst->tracks[t], c);
}
/* ...a copy's, at tick el of it: its source's, through its runs. */
static int64_t song_au_time(const seq8_instance_t *inst, int t, int c, uint32_t el) {
    const au_clip_t *cl = &inst->au_store[t][c];
    return au_org_on(cl) ? (int64_t)au_seg_at(cl, el, NULL) - (cl->shot ? 0 : (int64_t)cl->fbase) : (int64_t)el;
}
/* ...and where the region track t plays ends, at step pos: what a copy must
 * start at to play on from it (from any other, it is launched). -1: on none. */
static int64_t song_au_time_end(const seq8_instance_t *inst, int t, uint32_t pos) {
    const song_t *s = &inst->song;
    const int i = song_cur(s, t);
    song_pl_t v;
    if (i == SONG_RG_NONE || i >= s->rg_n[t] || !pos || !song_view(inst, t, i, pos - 1, &v) || pos <= v.start) return -1;
    const uint32_t in = (pos - v.start) * (uint32_t)TICKS_PER_STEP;
    if (SONG_RG_LINKED(&v.r)) {
        uint32_t el, e0;
        song_chain_pos(inst, t, i, &el, &e0);
        return (int64_t)el + in - (au_shot(inst, t, SONG_RG_SLOT(&v.r)) ? 0 : (int64_t)e0);
    }
    return song_au_time(inst, t, CLIP_HID0 + v.r.row, v.r.off * (uint32_t)TICKS_PER_STEP + in - 1u) + 1;
}
/* Does copy a, its time now `end` (song_au_time_end), play straight on into
 * linked region i of track t, whose clip starts at el? */
static int song_au_into(const seq8_instance_t *inst, int t, int i, int a, int64_t end, uint32_t el) {
    const int c = SONG_RG_SLOT(&inst->song.rg[t][i]);
    uint32_t x, e0;
    if (au_shot(inst, t, c)) return end == (int64_t)el && song_au_same(inst, t, a, c);
    return song_au_goes_on(inst, t, i, &x, &e0);
}
/* Where track t is in its clip, in ticks from the loop's start (the Audio engine's tick). */
static int32_t song_clip_tick(const seq8_track_t *tr) {
    const clip_t *lc = &tr->clips[tr->active_clip];
    const uint32_t tps = lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP;
    return ((int32_t)tr->current_step - (int32_t)lc->loop_start) * (int32_t)tps + (int32_t)tr->tick_in_step;
}

/* Clip c of track t launched at el, its passes (Iter) counted from e0, where
 * what plays it launched: each lane's own on a drum track, its engine's too
 * on an Audio track (Dir turns round on them; Free runs from the launch). */
static void song_set_passes(seq8_instance_t *inst, int t, int c, uint32_t el, uint32_t e0) {
    seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode == PAD_MODE_AUDIO) {
        const uint32_t L = song_au_len(tr, c);
        if (L) inst->au_trk[t].ent_pass = el / L - e0 / L;
        if (!au_shot(inst, t, c)) inst->au_trk[t].ent_t = el - e0;   /* (a Shot's: from its top, set by the launch) */
    }
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[c]) {
        drum_clip_t *dc = tr->drum_clips[c];
        for (int l = 0; l < DRUM_LANES; l++) {
            if (!dl_owned(dc, l)) continue;
            clip_t *lc = &dl_rt(dc, l)->clip;
            const uint32_t cyc = (uint32_t)playback_cycle_steps(lc->playback_dir, lc->playback_audio_reverse, lc->length)
                                 * (lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP);
            if (cyc) lc->loop_cycle = (uint16_t)(el / cyc - e0 / cyc);
        }
    } else if (tr->pad_mode != PAD_MODE_DRUM) {
        clip_t *nc = &tr->clips[c];
        const uint32_t cyc = (uint32_t)playback_cycle_steps(nc->playback_dir, nc->playback_audio_reverse, nc->length)
                             * (nc->ticks_per_step ? nc->ticks_per_step : TICKS_PER_STEP);
        if (cyc) nc->loop_cycle = (uint16_t)(el / cyc - e0 / cyc);
    }
}

/* Track t crossing on by itself, at pos, out of the region it plays: a
 * written-in copy ending there hands its tail on (song_tail_out). */
static void song_tail_out(seq8_instance_t *inst, int t, const clip_t *cl);
static void song_tail_at_end(seq8_instance_t *inst, int t, uint32_t pos) {
    const song_t *s = &inst->song;
    const seq8_track_t *tr = &inst->tracks[t];
    const int c = song_cur(s, t);
    if (c == SONG_RG_NONE || c >= s->rg_n[t] || !tr->clip_playing) return;
    const song_rg_t *r = &s->rg[t][c];
    if (SONG_RG_LINKED(r) || s->cur_lnk[t] || song_rg_end(s, t, c) != pos || tr->active_clip != CLIP_HID0 + r->row) return;
    /* only where its content ends (a split's first half ends inside it: its
     * tail is the second's) */
    {
        const clip_t *cl = &tr->clips[tr->active_clip];
        if (tr->pad_mode == PAD_MODE_DRUM) {
            const drum_clip_t *dc = tr->drum_clips[tr->active_clip];
            cl = NULL;
            for (int l = 0; dc && l < DRUM_LANES && !cl; l++) if (dl_owned(dc, l)) cl = &dl_r(dc, l)->clip;
            if (!cl) return;
        }
        const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
        const uint32_t ce = (uint32_t)cl->length * tps;
        const uint32_t rem = ce ? ((r->off + song_ln(s, t, c)) * (uint32_t)TICKS_PER_STEP) % ce : 0;
        if (!ce || (rem && ce - rem >= tps)) return;   /* (within its last step: its end, the span rounded up to a step) */
    }
    song_tail_out(inst, t, &tr->clips[tr->active_clip]);
}

/* ---- a take stays inside its region ------------------------------------
 *
 * A take (Record, a punch-in, the editor's overdub) records into the clip the
 * track plays where it was taken: one region's copy, or a link's Session clip
 * where that is allowed (song_rec_arm). The song moving the track anywhere
 * else — the next region (linked or a copy), a gap, a loop wrap or a jump that
 * lands elsewhere, song_back putting a track that was off the song back on it
 * — ends the take there, before the new clip is launched, so not one note of
 * it is written past its region; the take's undo step (its clip) is then
 * exactly the take. A loop wrap or jump back onto the same region carries on
 * (the editor's overdub loops its region). Ended so, rec_err reads
 * SONG_JOB_TAKE_END (rec_seq moves): the UI's Record is off. */
static int song_take_on(const seq8_track_t *tr) {
    return tr->recording || tr->record_armed || tr->recording_pending_page;
}
/* Every master step the song runs, before anything moves: a take not yet
 * seen takes the region its track is on now (at the song's start, the one it
 * starts in). */
static void song_rec_note(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    for (int t = 0; t < SONG_TRACKS; t++) {
        const uint8_t b = (uint8_t)(1u << t);
        if (!song_take_on(&inst->tracks[t])) { s->rec_have &= (uint8_t)~b; continue; }
        if (s->rec_have & b) continue;
        s->rec_have |= b;
        /* (the song starting: the region it starts the track in — a take on
         * as the song starts is taken there) */
        const int c = s->enter ? song_rg_at(s, t, s->from) : song_cur(s, t);
        if (c < 0 || c == SONG_RG_NONE || c >= s->rg_n[t] || ((s->off >> t) & 1u)) s->rec_none |= b;
        else { s->rec_none &= (uint8_t)~b; s->rec_rg[t] = song_pl(s, t, c); }
    }
}
/* The take on track t ends where it is, as Record off ends it. */
static void song_rec_end(seq8_instance_t *inst, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    clip_t *cl = &tr->clips[tr->active_clip];
    if (tr->recording) {
        finalize_pending_notes(cl, tr);
        inst->state_dirty = 1;                   /* (the take: record-time edits defer their mark) */
    }
    tr->fx_pending_count = 0;
    clip_clear_suppress(cl);
    tr->recording              = 0;
    tr->record_armed           = 0;
    tr->recording_pending_page = 0;
    tr->recording_adaptive_arm = 0;
    inst->song.rec_have &= (uint8_t)~(1u << t);
    inst->song.rec_err = SONG_JOB_TAKE_END;
    inst->song.rec_seq++;
}
/* Track t is about to go to region i (-1 none) at pos: its take, if any, ends
 * unless that is the region it was taken in. */
static void song_rec_hold(seq8_instance_t *inst, int t, int i) {
    song_t *s = &inst->song;
    const uint8_t b = (uint8_t)(1u << t);
    if (!song_take_on(&inst->tracks[t]) || !(s->rec_have & b)) return;
    if ((s->rec_none & b) && (i < 0 || i >= s->rg_n[t])) return;   /* (on no region, and still on none) */
    if (i >= 0 && i < s->rg_n[t] && !(s->rec_none & b)) {
        const song_rg_t *r = &s->rg[t][i];
        const song_pl_t *k = &s->rec_rg[t];
        const song_span_t p = song_sp(s, t, i);
        if (p.start == k->start && p.len == k->len && r->id == k->r.id && r->lnk == k->r.lnk
            && (SONG_RG_LINKED(r) || r->row == k->r.row)) return;
    }
    song_rec_end(inst, t);
}

/* Track t to what the song holds at pos, from this tick. ring_over: the song
 * got here by itself, so what is sounding finishes its gate. */
static void song_place_track(seq8_instance_t *inst, int t, uint32_t pos, int ring_over) {
    song_t *s = &inst->song;
    seq8_track_t *tr = &inst->tracks[t];
    const int i = song_rg_at(s, t, pos);
    song_rec_hold(inst, t, i);
    if (tr->recording) {
        clip_clear_suppress(&tr->clips[tr->active_clip]);
        memset(tr->drum_last_rec_step, 0xFF, sizeof(tr->drum_last_rec_step));
    }
    if (ring_over) song_tail_at_end(inst, t, pos);
    song_carry_hand_off(inst, tr);
    if (!ring_over) song_carry_silence(inst, tr);
    /* an Audio track crossing into a part of the same audio (a split's
     * halves): its sample plays on (song_au_carry) */
    const int au_oldc = tr->active_clip, au_on = ring_over && tr->pad_mode == PAD_MODE_AUDIO && tr->clip_playing;
    const int32_t au_tick = au_on ? song_clip_tick(tr) : 0;
    const int64_t au_end = au_on && song_au_timed(inst, t, au_oldc) ? song_au_time_end(inst, t, pos) : -1;
    const int32_t au_lt = inst->au_trk[t].last_tick;
    const uint8_t au_fo = inst->au_trk[t].free_on;
    const int au_was = song_cur(s, t);
    song_cur_to(s, t, i);
    s->replace &= (uint8_t)~(1u << t);
    if (i < 0) {
        song_trk_halt(tr);
        return;
    }
    song_pl_t vv;
    if (!song_view(inst, t, i, pos, &vv)) {
        /* between a composite's parts: silence, as a gap */
        /* (lnk_on left as it was: unlike song_cur_mark, a gap never touched it) */
        s->cur_row[t] = SONG_RG_GAP;
        s->cur_lnk[t] = 0;
        s->cur_start[t] = 0;
        song_trk_halt(tr);
        return;
    }
    if (SONG_RG_LINKED(&s->rg[t][i])) {
        /* a link plays the Session clip itself, looping to fill the region,
         * its phase counted from the region's start (Iter, direction and
         * lanes restart there). Played from inside it (not got to by the
         * song), it is where it would be had the song played to here: its
         * phase and passes from where it launched — the region's start, or
         * the start of the chain carrying the clip straight on into it */
        const song_rg_t *r = &s->rg[t][i];
        const uint32_t S = vv.start;             /* (a link is no composite: its view is itself) */
        uint32_t el = (r->off + (pos - S)) * (uint32_t)TICKS_PER_STEP, e0 = r->off * (uint32_t)TICKS_PER_STEP;
        /* (got to inside it — a start, a loop's wrap, a jump — its passes as
         * playing through to here would have them: only a crossing onto its
         * start launches it fresh — an Audio clip's too, unless the copy
         * before it was playing the same audio on: song_au_goes_on) */
        const int inside = !ring_over || pos != S || tr->pad_mode == PAD_MODE_AUDIO;
        if (inside) { song_chain_pos(inst, t, i, &el, &e0); el += (pos - S) * (uint32_t)TICKS_PER_STEP; }
        song_cur_mark(s, t, SONG_RG_NONE, r->lnk, S);
        track_launch_at(inst, t, SONG_RG_SLOT(r), el);
        if (inside && el != e0) song_set_passes(inst, t, SONG_RG_SLOT(r), el, e0);
        /* (a copy of the same audio leading into it: its sample plays on
         * here as well, on the pass it is on) */
        if (au_on && au_was == i - 1 && pos == S && tr->clip_playing && au_oldc >= CLIP_HID0
            && song_au_into(inst, t, i, au_oldc, au_end, el)) {
            au_track_t *at = &inst->au_trk[t];
            const uint32_t pass = at->ent_pass;
            song_au_carry(inst, t, au_oldc, SONG_RG_SLOT(r), au_lt, au_fo, au_tick, song_clip_tick(tr));
            if (at->pass_clip == SONG_RG_SLOT(r)) { at->pass = pass; at->ent_pass = at->ent_t = 0; }
        }
        song_at_hold(inst, t, SONG_RG_SLOT(r));
        return;
    }
    {
        const song_rg_t *r = &vv.r;                /* (a composite: its part there) */
        const int c = CLIP_HID0 + r->row;
        const uint32_t el = (r->off + (pos - vv.start)) * (uint32_t)TICKS_PER_STEP;
        song_cur_mark(s, t, r->row, 0, vv.start);
        track_launch_at(inst, t, c, el);
        if (au_on && au_oldc != c
            && (song_au_timed(inst, t, c) ? song_au_time(inst, t, c, el) == au_end && song_au_same(inst, t, au_oldc, c)
                                                && song_au_loop(inst, t, au_oldc) == song_au_loop(inst, t, c)
                                          : song_au_continues(inst, t, au_oldc, c, au_tick, au_lt, song_clip_tick(tr))))
            song_au_carry(inst, t, au_oldc, c, au_lt, au_fo, au_tick, song_clip_tick(tr));
    }
}

/* Every track still on the song to pos. */
static void song_place_all(seq8_instance_t *inst, uint32_t pos, int ring_over) {
    for (int t = 0; t < NUM_TRACKS; t++)
        if (!((inst->song.off >> t) & 1u)) song_place_track(inst, t, pos, ring_over);
}

/* After an edit: each track keeps playing the region it was on, found by its
 * row, when that region still starts where it did and still covers the
 * playhead. Anything else is re-placed on the next step. No relaunch for a
 * track the edit did not touch (a relaunch resends its program change). */
static void song_recur(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    const uint32_t pos = song_pos(inst);
    if (s->run != SONG_RUNNING) return;
    for (int t = 0; t < SONG_TRACKS; t++) {
        int found = -1;
        if (!s->cur_id[t]) continue;             /* (on a region before the edit, found or not) */
        for (int i = 0; i < s->rg_n[t] && found < 0; i++) {
            /* a composite by the part it was playing (or its silence) */
            const song_rg_t *r = &s->rg[t][i];
            song_pl_t v;
            if (s->cur_lnk[t] || !song_comp(inst, t, r) || pos < song_st(s, t, i) || pos >= song_rg_end(s, t, i)) continue;
            const int on = song_view(inst, t, i, pos, &v);
            if (on ? (v.r.row == s->cur_row[t] && v.start == s->cur_start[t]) : s->cur_row[t] == SONG_RG_GAP) {
                song_cur_to(s, t, i);
                found = -2;
            }
        }
        if (found == -2) continue;
        for (int i = 0; i < s->rg_n[t]; i++) {
            /* a copy is known by its row, a link by its slot (with its start:
             * one slot may be linked by many regions) */
            const song_rg_t *r = &s->rg[t][i];
            if (s->cur_lnk[t] ? (r->lnk == s->cur_lnk[t] && song_st(s, t, i) == s->cur_start[t])
                              : (!SONG_RG_LINKED(r) && r->row == s->cur_row[t])) { found = i; break; }
        }
        if (found >= 0 && song_st(s, t, found) == s->cur_start[t]
            && pos >= song_st(s, t, found) && pos < song_rg_end(s, t, found))
            song_cur_to(s, t, found);
        else song_cur_lose(s, t);                /* a gap now, maybe: the next step decides */
    }
}

/* The song lets go of the tracks: any still on a region's clip goes back to
 * the Session clip it was on before the song took it, stopped, so Play in the
 * clip world plays clips, not the song's copies. */
static void song_release_tracks(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    s->jump_on = 0;                            /* (a jump still waiting goes with the stop) */
    for (int t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        /* on a region's copy, or on the Session clip a link put it on */
        if (tr->active_clip < CLIP_HID0 && !((s->lnk_on >> t) & 1u)) continue;
        pa_switch_track(inst, t, (int)tr->active_clip, s->prev_clip[t] < NUM_CLIPS ? s->prev_clip[t] : 0);
        tr->active_clip = s->prev_clip[t] < NUM_CLIPS ? s->prev_clip[t] : 0;
        song_trk_stop(tr);
        tr->song_origin = 0;
    }
    s->lnk_on = 0;
    song_ed_focus(inst);                       /* the region clip editor keeps its clip */
    if (!s->ed_id) s->ed_mask = 0;             /* (closed while the song ran: handed back just now) */
}

/* The song stops without running out (a place in one clip is not a place in
 * the song): every track it holds goes back, as at its end. */
static void song_off(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_sq_finish(inst, s->sq.last + 1);        /* (a recording from Session ends with it) */
    if (s->run != SONG_OFF || s->lnk_on) song_release_tracks(inst);
    song_run_clear(s);
}

/* The transport stopped (ext_transport_stop: Stop, Move's stop, a print or a
 * merge ending, the song's own end) or was panicked: the song stops with it,
 * and its record arm goes. The two were written apart and still differ, kept
 * as they were: a Stop hands the tracks back only while the song runs and
 * leaves the rest of its run state (unread while it is off: a start sets it
 * afresh); a panic is song_off. */
static void song_transport_stopped(seq8_instance_t *inst, int panic) {
    song_t *s = &inst->song;
    song_sq_finish(inst, s->sq.last + 1);        /* (a recording from Session ends with it) */
    if (panic) song_off(inst);
    else {
        if (s->run != SONG_OFF) song_release_tracks(inst);
        s->run = SONG_OFF;
        s->off = 0;
    }
    s->rec = 0;
}

/* A launch landed on track t: the end of track_launch_at, every kind (a
 * hand's at its quantized boundary, Now, a page stop's queued clip, a song
 * section's; `how` is the body's elapsed). The one place what must follow
 * any launch goes. Nothing does yet; the tests count the calls. Either
 * thread (Now is the SPI thread's, the rest render's): no I/O, no log. */
static void song_track_launched(seq8_instance_t *inst, int t, int clip, uint32_t how) {
    song_t *s = &inst->song;
    /* a recording from Session: a hand's launch (its track is off the song)
     * starts a new region where it lands, even onto what the track played
     * already (song_sq_step); the song placing its own tracks does not */
    if (t >= 0 && t < SONG_TRACKS && s->sq.st == SONG_SQ_REC && ((s->off >> t) & 1u)) s->sq.lch |= (uint8_t)(1u << t);
#ifdef SEQ8_TESTING
    if (t >= 0 && t < SONG_TRACKS) { s->t_launched[t]++; s->t_launch_how[t] = how; s->t_launch_clip[t] = (uint8_t)clip; }
#else
    (void)clip; (void)how;
#endif
}

/* The end of the song stops the transport. Following Move's clock the stop has
 * to travel through Move, so the tracks go quiet now and the transport edge
 * arrives when Move answers. */
static void song_end(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_sq_finish(inst, s->sq.last + 1);        /* (a recording's loop end has finished it at the loop end) */
    song_run_clear(s);
    if (!inst->clock_follow_on) { ext_transport_stop(inst); song_release_tracks(inst); return; }
    if (inst->ext_transport_running) {
        for (int t = 0; t < NUM_TRACKS; t++) {
            seq8_track_t *tr = &inst->tracks[t];
            silence_track_notes_v2(inst, tr);
            if (tr->clip_playing) { tr->clip_playing = 0; tr->will_relaunch = 1; }
        }
    }
    song_release_tracks(inst);
    follow_request_stop(inst);
}

/* A hand launched or stopped these tracks' clips: they leave the song, the
 * rest play on. */
static void song_take_tracks(seq8_instance_t *inst, uint8_t mask) {
    song_t *s = &inst->song;
    if (s->run == SONG_OFF) return;
    s->off |= mask;
    for (int t = 0; t < NUM_TRACKS; t++)
        if ((mask >> t) & 1u) { s->cur_id[t] = 0; s->replace &= (uint8_t)~(1u << t); s->lnk_on &= (uint8_t)~(1u << t); }
}

/* Should the song run on past its end? While recording, or while a track is
 * off it (Live). */
static int song_runs_on(const seq8_instance_t *inst) {
    if (inst->song.off || inst->song.sq.st == SONG_SQ_REC) return 1;
    for (int t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].recording || inst->tracks[t].record_armed) return 1;
    /* (an input take in the song's last region: its end is this one, heard at
     * the input a moment later) */
    if (inst->ar_rg && (inst->ar_state == AR_RECORDING || inst->ar_state == AR_ENDING)) return 1;
    return 0;
}

/* Does track t, playing on by itself, leave what it plays at step pos (region
 * i there, -1 none)? Another region (or none), an edit took it off its own,
 * or a composite's part changes under it. */
static int song_trk_moves(const seq8_instance_t *inst, int t, int i, uint32_t pos) {
    const song_t *s = &inst->song;
    return (i < 0 ? SONG_RG_NONE : (uint8_t)i) != song_cur(s, t) || ((s->replace >> t) & 1u) || song_part_moved(inst, t, i, pos);
}
/* ...it does: the same clip carrying straight on (no relaunch), a combined
 * copy's edge gone on through unlaunched, or else placed there. */
static void song_trk_cross(seq8_instance_t *inst, int t, int i, uint32_t pos) {
    song_t *s = &inst->song;
    if (song_continues(inst, t, i)) {            /* the same clip plays on: no relaunch */
        song_cur_to(s, t, i);
        s->cur_start[t] = song_st(s, t, i);
    } else if (song_edge_cont_now(inst, t, i))   /* a combined copy's edge: on, unlaunched */
        song_edge_go_on(inst, t, i);
    else
        song_place_track(inst, t, pos, 1);
}

/* Once per master step while the song runs, before the tracks play it. */
static void song_tick(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    uint32_t pos;
    if (s->sq.st == SONG_SQ_WAIT && s->run == SONG_OFF) {   /* a recording waiting for the bar the clips reach */
        if (inst->global_tick % 16u) return;
        song_sq_start(inst);
    }
    if (s->run != SONG_RUNNING) return;
    if (s->sq.st == SONG_SQ_REC && !s->enter && inst->global_tick < s->last_gt)
        song_sq_finish(inst, s->sq.last + 1);              /* (the clock went back: the recording ends) */
    song_rec_note(inst);                                     /* (before anything moves: where each take is) */
    if (s->enter || inst->global_tick < s->last_gt) {       /* a start, or the clock went back */
        s->origin = inst->global_tick - s->from;
        s->enter = 0;
        pos = song_pos(inst);
        s->prev_pos = pos;
        song_place_all(inst, pos, 0);
        song_ms_chase(inst, pos);
    } else {
        pos = song_pos(inst);
        uint32_t la, lb;
        if (s->jump_on && inst->global_tick % QUANT_STEPS[inst->launch_quant] == 0) {
            /* a queued jump, on the launch grid: the song moves under the
             * clock, as the loop turns back (the clock's bars stay put);
             * every track back on the song, as a jump now does */
            s->jump_on = 0;
            s->off = 0;
            s->back = 0;
            song_unqueue_all(inst);
            s->origin = inst->global_tick - s->jump_to;
            pos = song_pos(inst);
            song_place_all(inst, pos, 1);
            song_ms_chase(inst, pos);
        } else if (song_lp(s, &la, &lb) && pos >= lb && s->prev_pos < lb) {
            if (s->sq.st == SONG_SQ_REC) {                  /* a recording: one pass, ending at the loop's end */
                song_sq_finish(inst, lb);
                song_end(inst);
                return;
            }
            for (int t = 0; t < NUM_TRACKS; t++)            /* (a copy ending here: what it rings past its end) */
                if (!((s->off >> t) & 1u)) song_tail_at_end(inst, t, lb);
            s->origin += lb - la;
            pos = song_pos(inst);
            song_place_all(inst, pos, 1);
            song_ms_chase(inst, pos);
        } else if (s->back) {
            s->back = 0;
            s->off = 0;
            song_unqueue_all(inst);
            song_place_all(inst, pos, 0);
        } else {
            for (int t = 0; t < NUM_TRACKS; t++) {
                const int i = song_rg_at(s, t, pos);
                if ((s->off >> t) & 1u) continue;
                if (song_trk_moves(inst, t, i, pos)) {
                    song_rec_hold(inst, t, i);          /* (a take ends at its region's edge, however it is crossed) */
                    song_trk_cross(inst, t, i, pos);
                }
            }
        }
    }
    s->last_gt = inst->global_tick;
    s->prev_pos = pos;
    if (s->sq.st == SONG_SQ_ARM) song_sq_arm(inst, pos);   /* (armed while the song ran: from this step) */
    {   /* the song's end stops it — unless a loop still lies ahead of the
         * playhead (one past the end, or in the empty tail): the silence
         * plays on to its end, and it turns back there */
        uint32_t la, lb;
        const int loop_ahead = song_lp(s, &la, &lb) && pos < lb;
        if (pos >= song_length(s) && !song_runs_on(inst) && !loop_ahead) { song_end(inst); return; }
    }
    song_pa_play(inst, pos);
    song_ms_fire(inst, pos);
}

/* Play from step `from`. Playing already: back to bar 1 of the clock, so bars
 * stay on the master grid. */
/* The song's own start at `from`, the transport left as it is (song_play
 * starts or restarts it; a count-in that has just started it calls this). */
static void song_start_at(seq8_instance_t *inst, uint32_t from) {
    song_t *s = &inst->song;
    s->run = SONG_RUNNING;
    s->from = from;
    s->enter = 1;
    s->back = 0;
    s->jump_on = 0;
    s->off = 0;
    s->origin = 0;
    s->last_gt = 0;
    memset(s->cur_id, 0, sizeof s->cur_id);
    s->replace = 0;
    for (int t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].song_origin = 0;
        /* (a track a link already put on a Session clip keeps the clip it came from) */
        if (inst->tracks[t].active_clip < NUM_CLIPS && !((s->lnk_on >> t) & 1u) && !((s->ed_mask >> t) & 1u))
            s->prev_clip[t] = inst->tracks[t].active_clip;     /* (one the editor moved keeps where it came from) */
    }
}
static void song_play(seq8_instance_t *inst, uint32_t from) {
    song_start_at(inst, from);
    if (!inst->playing) song_unqueue_all(inst);
    if (inst->playing) transport_restart(inst);
    else if (inst->clock_follow_on) follow_request_start(inst, 1);
    else ext_transport_start(inst);
}

/* A count-in has just started the transport: with the region clip editor open
 * (its loop set), the song starts its region now, so the take records into
 * the region's clip while the region loops — never past it (Overdub, Josh
 * 2026-12-01: only inside a region). */
/* Returns 2 when a recording from Session started the song with the
 * transport (its tracks placed; no track arms), 1 when the region clip
 * editor did. 1: the region's tracks are placed already
 * (each sent its program), before the take arms — a note played on the first
 * tick is not struck again by a placement a step later. A Live Merge count-in
 * is not the editor's (it captures clips). */
static int song_count_in_done(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (inst->count_in_song || s->sq.st == SONG_SQ_COUNT) {
        /* a recording from Session: the song starts with the transport —
         * unless a Record or Live Merge count-in took the count-in over
         * (record_count_in clears count_in_song): then it is called off */
        const int ours = inst->count_in_song && !inst->count_in_merge && s->sq.st == SONG_SQ_COUNT;
        inst->count_in_song = 0;
        if (ours) {
            song_sq_start(inst);
            s->origin = inst->global_tick - s->from;
            s->enter = 0;
            const uint32_t pos = song_pos(inst);
            s->prev_pos = pos;
            song_place_all(inst, pos, 0);
            song_ms_chase(inst, pos);
            s->last_gt = inst->global_tick;
            return 2;
        }
        if (s->sq.st == SONG_SQ_COUNT) { s->sq.st = SONG_SQ_IDLE; song_sq_done(s, SONG_JOB_OK); }
    }
    if (!s->ed_id || !s->aud || s->run != SONG_OFF || inst->count_in_merge) return 0;
    song_start_at(inst, s->aud_a);
    s->origin = inst->global_tick - s->from;
    s->enter = 0;
    {
        const uint32_t pos = song_pos(inst);
        s->prev_pos = pos;
        song_place_all(inst, pos, 0);
        song_ms_chase(inst, pos);
    }
    s->last_gt = inst->global_tick;
    return 1;
}
/* May track t record from a count-in? With the region clip editor open, only
 * its own track, only where that track has a clip in the region; into a
 * region's copy an Audio track counts in only for its input take (ar_arm,
 * sent before). Without the editor: as ever. */
static int song_count_in_ok(seq8_instance_t *inst, int t) {
    const song_t *s = &inst->song;
    if (!s->ed_id || !s->aud) return 1;
    if (t != s->ed_t) return 0;
    const int i = song_rg_of(s, t, s->ed_id);
    return i >= 0 && (inst->tracks[t].pad_mode != PAD_MODE_AUDIO || SONG_RG_LINKED(&s->rg[t][i])
                      || (inst->ar_state == AR_ARMED && inst->ar_track == t));
}

/* Record armed while the song plays: the take goes into whatever the track
 * plays (a region's own clip, or its Session clip off the song). Recording
 * INTO the song as new regions comes with the recording slice. */
/* A track on a LINKED region refuses: its take would write through the link
 * into the Session clip every region linking it plays (overdub, which makes
 * the region unique first, comes later). Answered through rec_err / rec_seq
 * (the song_ms readback) as SONG_JOB_LINKED. 0 = refused. */
static int song_rec_arm(seq8_instance_t *inst, int t) {
    song_t *s = &inst->song;
    if (t < 0 || t >= NUM_TRACKS || s->run != SONG_RUNNING || ((s->off >> t) & 1u)) return 1;
    {
        const int i = song_rg_at(s, t, s->enter ? s->from : song_pos(inst));
        const int on_link = s->enter ? (i >= 0 && SONG_RG_LINKED(&s->rg[t][i]))
                                     : (((s->lnk_on >> t) & 1u) && inst->tracks[t].active_clip < NUM_CLIPS
                                        && song_cur(s, t) != SONG_RG_NONE) || (i >= 0 && SONG_RG_LINKED(&s->rg[t][i]));
        if (!on_link) return 1;
        /* the region clip editor on this track, opened on its linked clip
         * (Edit linked clip: the Session clip, every region with it) */
        if (s->ed_id && s->aud && s->ed_t == t) return 1;
    }
    s->rec_err = SONG_JOB_LINKED;
    s->rec_seq++;
    return 0;
}

/* May a Capture on track t land in clip c (tN_capture_commit,
 * tN_pa_capture_commit)? As Record there (song_rec_arm): a region's copy only
 * while the song plays it on that track — the take overdubs the copy, its
 * length kept; a linked region's Session clip, refused as Record is
 * (SONG_JOB_LINKED), never written through the link; a hidden row the song
 * is not playing on the track now, refused (SONG_JOB_COPY_IDLE). Refusals
 * answer through rec_err / rec_seq. 1 = yes. */
static int song_capture_ok(seq8_instance_t *inst, int t, int c) {
    song_t *s = &inst->song;
    if (t < 0 || t >= NUM_TRACKS || c < 0 || c >= CLIP_SLOTS) return 0;
    if (c >= NUM_CLIPS) {
        const int i = song_cur(s, t);
        if (s->run == SONG_RUNNING && inst->playing && !((s->off >> t) & 1u) && i != SONG_RG_NONE && i < s->rg_n[t]
            && !SONG_RG_LINKED(&s->rg[t][i]) && inst->tracks[t].active_clip == c)
            return 1;
        s->rec_err = SONG_JOB_COPY_IDLE;
        s->rec_seq++;
        return 0;
    }
    if (c != inst->tracks[t].active_clip) return 1;   /* (another Session clip: as any edit of it) */
    return song_rec_arm(inst, t);
}

/* The clip a track opens for editing: that region's row. Stopped, it becomes
 * the active clip. */
static void song_focus_now(seq8_instance_t *inst, int t, int i);
static void song_focus(seq8_instance_t *inst, int t, int i) {
    if (inst->playing) return;
    song_focus_now(inst, t, i);
}
/* The region clip editor's track onto its region's clip: when it opens with
 * the song off, and whenever the song lets go of the tracks (every stop and
 * end comes through song_release_tracks, the transport perhaps still winding
 * down — the song no longer plays it either way). */
static void song_ed_focus(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    const int t = s->ed_t;
    if (!s->ed_id || t >= NUM_TRACKS) return;
    const int i = song_rg_of(s, t, s->ed_id);
    if (i < 0) return;
    /* the first time the editor moves this track: the Session clip it
     * was on, to go back to when the editor closes */
    if (!((s->ed_mask >> t) & 1u)) {
        if (inst->tracks[t].active_clip < NUM_CLIPS && !((s->lnk_on >> t) & 1u))
            s->prev_clip[t] = inst->tracks[t].active_clip;
        s->ed_mask |= (uint8_t)(1u << t);
    }
    song_focus_now(inst, t, i);
}
/* The editor closed, the song off: every track it moved goes back to the
 * Session clip it was on, stopped (as song_release_tracks hands back). */
static void song_ed_close(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    s->ed_id = 0;
    /* a take still counting in was the editor's: it ends with it */
    if (inst->count_in_ticks > 0 && !inst->count_in_merge) { inst->count_in_ticks = 0; ar_cancel(inst); }
    /* ...and so does an input take: one waiting for the region goes, one
     * running is as Rec pressed again */
    if (inst->ar_rg) ar_stop(inst);
    if (s->run != SONG_OFF || inst->playing) return;      /* (the song's stop hands them back) */
    for (int t = 0; t < NUM_TRACKS; t++) {
        if (!((s->ed_mask >> t) & 1u)) continue;
        seq8_track_t *tr = &inst->tracks[t];
        const int to = s->prev_clip[t] < NUM_CLIPS ? s->prev_clip[t] : 0;
        if (tr->active_clip != to) {
            pa_switch_request(inst, t, (int)tr->active_clip, to);
            tr->active_clip = (uint8_t)to;
            pfx_sync_from_clip(tr);
        }
        song_trk_stop(tr);
    }
    s->ed_mask = 0;
    rui_touch(inst);
}

/* The clip track t's entry i opens for editing. */
static int song_focus_clip(seq8_instance_t *inst, int t, int i) {
    const song_t *s = &inst->song;
    /* a link opens the Session clip it plays: that IS its content */
    int clip = SONG_RG_LINKED(&s->rg[t][i]) ? SONG_RG_SLOT(&s->rg[t][i]) : CLIP_HID0 + s->rg[t][i].row;
    {   /* a composite (an Audio track's combined region): what plays — its first
         * part's clip, a copy as any unique region's is */
        const au_clip_t *ca = song_comp(inst, t, &s->rg[t][i]);
        if (ca) clip = CLIP_HID0 + ca->prow[0];
    }
    return clip;
}

/* After the song changed (song_changed): the region clip editor stays on
 * its region's clip as the region now is — a Make unique turns its link
 * into a copy, a Split or a cut into a unique region can write its copy
 * into another row and let the old one go. Stopped only, as the editor
 * opens (playing, the song relaunches the tracks that sound it). Its region
 * gone, it closes: there is nothing left to edit. */
static void song_ed_follow(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    const int t = s->ed_t;
    if (!s->ed_id || t >= NUM_TRACKS) return;
    if (song_sr_id(s, s->ed_id) < 0) { song_ed_close(inst); return; }
    if (s->run != SONG_OFF || inst->playing) return;
    const int i = song_rg_of(s, t, s->ed_id);
    if (i < 0 || inst->tracks[t].active_clip == song_focus_clip(inst, t, i)) return;
    song_ed_focus(inst);
}

static void song_focus_now(seq8_instance_t *inst, int t, int i) {
    const song_t *s = &inst->song;
    seq8_track_t *tr;
    int clip;
    if (t < 0 || t >= NUM_TRACKS || i < 0 || i >= s->rg_n[t]) return;
    clip = song_focus_clip(inst, t, i);
    tr = &inst->tracks[t];
    pa_switch_request(inst, t, (int)tr->active_clip, clip);
    tr->active_clip = (uint8_t)clip;
    tr->queued_clip = -1;
    pfx_sync_from_clip(tr);
    rui_touch(inst);
}

/* The last step before this track's region changes: nothing plays ahead of its
 * tick (a note played early could belong to a region about to be replaced). */
static int song_edge(const seq8_instance_t *inst, int t) {
    const song_t *s = &inst->song;
    uint32_t next;
    if (s->run != SONG_RUNNING || s->enter || ((s->off >> t) & 1u)) return 0;
    next = song_pos(inst) + 1;
    {
        uint32_t la, lb;
        if (song_lp(s, &la, &lb) && next >= lb && next - 1 < lb) return 1;
    }
    {
        const int i = song_rg_at(s, t, next);
        return (((i < 0 ? SONG_RG_NONE : (uint8_t)i) != song_cur(s, t) || ((s->replace >> t) & 1u)) && !song_continues(inst, t, i)
                && !song_edge_cont_now(inst, t, i))
               || song_part_moved(inst, t, i, next);
    }
}
