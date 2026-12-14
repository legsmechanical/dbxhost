/* seq8_song_edges.c — a combined copy's edges: a linked clip that carried
 * straight on across the edge of a Combine's span, kept on the copy
 * (song_edge_t), and everything about it, in one section.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

/* ---- combined copies' edges ---------------------------------------------
 *
 * A Combine walks its span as the song played it, so a linked clip that
 * carried straight on across one of the span's edges, never launched there,
 * is kept on the copy (song_edge_t, song_rg_t.e): the copy goes on from that
 * clip at its start (cin), and the clip from the copy at its end (cout), with
 * no launch between them, as they did. Everything about those edges is here:
 *   whether a track goes on across one (song_edge_cont, song_edge_cont_now)
 *   and where a link's chain is (song_chain_pos), crossing one playing
 *   through (song_edge_go_on, song_edge_hits), the pad pressure held into the
 *   clip the span's last launch put on (cat: song_at_hold, song_at_onto),
 *   what a Combine keeps (song_comb_edge, song_edge_keep), a Session cut
 *   moving the clip an edge names (song_edge_moved), and the save's edge
 *   suffix (song_edge_save, song_edge_load). */

/* A combined copy's edge (song_edge_t.cin / cout): before the Combine, a
 * linked region's clip carried straight on across it, never launched there.
 * Does region i of track t go on so from region i - 1? The copy at i from the
 * Session clip the link before it plays (cin: the link still that slot, its
 * clip still where the span began, the copy still from its start), or the
 * link at i from the copy before it (cout: the copy still ending where the
 * span did, the clip at the place the chain had reached). A cout edge gives
 * *el and *e0 (ticks): where the chain is in the clip there, and where it was
 * launched — its Iter counts from that launch. Not an Audio track (its
 * sample carries itself: song_au_continues). */
static int song_edge_cont(const seq8_instance_t *inst, int t, int i, uint32_t *el, uint32_t *e0) {
    const song_t *s = &inst->song;
    if (t < 0 || t >= SONG_TRACKS || i < 1 || i >= s->rg_n[t]) return 0;
    const seq8_track_t *tr = &inst->tracks[t];
    const song_rg_t *a = &s->rg[t][i - 1], *b = &s->rg[t][i];
    if (tr->pad_mode == PAD_MODE_AUDIO) return 0;
    const song_span_t ap = song_sp(s, t, i - 1);
    if (ap.start + ap.len != song_st(s, t, i)) return 0;
    if (!SONG_RG_LINKED(b) && b->e.cin && SONG_RG_LINKED(a) && a->lnk == b->e.cin && b->off == b->e.ca)
        return song_same_place(tr, SONG_RG_SLOT(a), (a->off + ap.len) * (uint32_t)TICKS_PER_STEP,
                               b->e.cq * (uint32_t)TICKS_PER_STEP);
    if (SONG_RG_LINKED(b) && !SONG_RG_LINKED(a) && a->e.cout && a->e.cout == b->lnk && a->off + ap.len == a->e.cb
        && song_same_place(tr, SONG_RG_SLOT(b), a->e.ce * (uint32_t)TICKS_PER_STEP, b->off * (uint32_t)TICKS_PER_STEP)) {
        if (el) *el = a->e.ce * (uint32_t)TICKS_PER_STEP;
        if (e0) *e0 = a->e.c0 * (uint32_t)TICKS_PER_STEP;
        return 1;
    }
    return 0;
}

/* An Audio track's linked region k after a copy that plays the same audio,
 * ending at the place in it where k starts (a split's halves, the first made
 * unique or combined with what is before it): as between two links, the clip
 * is the same one going on — on the pass the copy leaves it on (Dir turns
 * round on them; Free is as far from its launch). *el, *e0: where it is
 * there and where it was launched, the copy's own (its origin's). A Shot
 * needs none of it: its time is its region's offset, whatever is before. */
static int song_au_goes_on(const seq8_instance_t *inst, int t, int k, uint32_t *el, uint32_t *e0) {
    const song_t *s = &inst->song;
    const seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode != PAD_MODE_AUDIO || k < 1 || k >= s->rg_n[t]) return 0;
    const song_rg_t *b = &s->rg[t][k];
    const uint32_t S = song_st(s, t, k);
    song_pl_t v;
    if (!SONG_RG_LINKED(b) || SONG_RG_LINKED(&s->rg[t][k - 1]) || song_rg_end(s, t, k - 1) != S
        || !song_view(inst, t, k - 1, S - 1, &v) || S <= v.start) return 0;
    const int a = CLIP_HID0 + v.r.row, c = SONG_RG_SLOT(b);
    const au_clip_t *ac = &inst->au_store[t][a];
    const clip_t *lc = &tr->clips[c];
    const uint32_t L = song_au_len(tr, c), La = song_au_len(tr, a);
    if (!L || !La || au_shot(inst, t, c) || !au_org_on(ac) || ac->olen != L
        || ac->ols != (uint32_t)lc->loop_start * (lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP)
        || !song_au_same(inst, t, a, c)) return 0;
    const uint32_t x = au_seg_at(ac, ((v.r.off + (S - v.start)) * (uint32_t)TICKS_PER_STEP - 1u) % La, NULL) + 1u;
    if (x < ac->fbase || x % L != (b->off * (uint32_t)TICKS_PER_STEP) % L) return 0;
    *el = x;
    *e0 = ac->fbase;
    return 1;
}

/* Where linked region k of track t's clip is at the region's start, and
 * where the chain it is part of launched it (ticks): its own offset when it
 * launches, else counted on from the chain's launch — through links carrying
 * on, and through a combined copy's edge (an Audio track's: any copy of the
 * same audio leading into it). Its passes (Iter) count from the launch. */
static void song_chain_pos(const seq8_instance_t *inst, int t, int k, uint32_t *el, uint32_t *e0) {
    const song_t *s = &inst->song;
    uint32_t acc = 0, cel, c0;
    for (;;) {
        if (song_link_cont(inst, t, k)) { acc += song_ln(s, t, k - 1) * (uint32_t)TICKS_PER_STEP; k--; continue; }
        if (SONG_RG_LINKED(&s->rg[t][k]) && song_edge_cont(inst, t, k, &cel, &c0)) { *el = cel + acc; *e0 = c0; return; }
        if (song_au_goes_on(inst, t, k, &cel, &c0)) { *el = cel + acc; *e0 = c0; return; }
        *e0 = s->rg[t][k].off * (uint32_t)TICKS_PER_STEP;
        *el = *e0 + acc;
        return;
    }
}

/* Where an Audio copy of linked region i starts in its clip (steps), and
 * where the clip was launched: its chain's, so a clip carried straight on
 * into the region is on the pass it plays there (Dir turns round on them). */
static void song_au_entry(const seq8_instance_t *inst, int t, int i, uint32_t *off, uint32_t *foff) {
    uint32_t el, e0;
    song_chain_pos(inst, t, i, &el, &e0);
    *off = el / TICKS_PER_STEP;
    *foff = e0 / TICKS_PER_STEP;
}

/* ...and is track t, playing region i - 1 through to region i, on such an
 * edge now? */
static int song_edge_cont_now(const seq8_instance_t *inst, int t, int i) {
    const song_t *s = &inst->song;
    if (i < 1 || i >= s->rg_n[t] || song_cur(s, t) != (uint8_t)(i - 1) || ((s->replace >> t) & 1u)
        || !inst->tracks[t].clip_playing) return 0;
    const song_rg_t *a = &s->rg[t][i - 1];
    if (s->cur_start[t] != song_st(s, t, i - 1) || (SONG_RG_LINKED(a) ? s->cur_lnk[t] != a->lnk : (s->cur_lnk[t] || s->cur_row[t] != a->row)))
        return 0;
    return song_edge_cont(inst, t, i, NULL, NULL);
}

/* The pad pressure track t last sent is not given back at a launch of clip
 * c (at_auto_release): each of c's lanes takes what the lane of its key
 * last sent, as if c had been on all along. */
static void song_at_onto(seq8_track_t *tr, int c) {
    uint8_t ls[AT_MAX_LANES];
    memset(ls, 0xFF, sizeof ls);
    if (tr->at_last_clip < CLIP_SLOTS) {
        const at_auto_t *oa = at_r(tr, tr->at_last_clip), *na = at_r(tr, c);
        for (int l = 0; l < AT_MAX_LANES; l++) {
            if (na->pitch[l] == AT_LANE_FREE) continue;
            for (int m = 0; m < AT_MAX_LANES; m++)
                if (oa->pitch[m] == na->pitch[l]) { ls[l] = tr->at_last_sent[m]; break; }
        }
    }
    memcpy(tr->at_last_sent, ls, sizeof ls);
    tr->at_last_clip = (uint8_t)c;
}

/* Track t's pressure was last sent by a combined copy whose span's last
 * launch put Session clip c on (song_edge_t.cat), and c launches again: live
 * the same clip launched again held its pressure, so the copy's goes on. */
static void song_at_hold(seq8_instance_t *inst, int t, int c) {
    const song_t *s = &inst->song;
    seq8_track_t *tr = &inst->tracks[t];
    if (t >= SONG_TRACKS || tr->at_last_clip < CLIP_HID0 || tr->at_last_clip >= CLIP_SLOTS || c >= NUM_CLIPS) return;
    const int i = song_rg_on_clip(s, t, tr->at_last_clip);
    if (i < 0) return;
    const song_rg_t *r = &s->rg[t][i];
    if (r->e.cat == c + 1 && r->off + song_ln(s, t, i) == r->e.cb) song_at_onto(tr, c);
}

/* The ratchet hits clip cl (a drum lane's: lane l, else 0xFF) still had to
 * play when the chain reached el (ticks from its top; e0 its launch's): the
 * notes it fired in the step before, as playback fires them, each hit due
 * from here queued (ratchet_pending) — a BAKED copy before could not hold
 * them past its end. pp is put back. */
static void song_edge_hits(seq8_instance_t *inst, seq8_track_t *tr, clip_t *cl, uint8_t l, int q, uint32_t el, uint32_t e0) {
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t cyc = (uint32_t)playback_cycle_steps(cl->playback_dir, cl->playback_audio_reverse, cl->length) * tps;
    const int8_t keep_pp = cl->pp_dir_state;
    for (uint32_t d = tps; d >= 1; d--) {
        if (d > el - e0) continue;                /* (before the chain's launch: nothing fired) */
        uint16_t st, tis; int8_t pp;
        clip_anchor_pos(cl, el - d, &st, &pp, &tis);
        cl->pp_dir_state = pp;
        const uint32_t cct = playback_audible_cct(cl, st, tis);
        const uint32_t cycle = cyc ? (el - d) / cyc - e0 / cyc : 0;
        for (uint16_t ni = 0; ni < cl->note_count; ni++) {
            const note_t *n = &cl->notes[ni];
            if (!n->active || note_audio_reverse_cmp_tick(n, cl, q) != cct) continue;
            const uint16_t sidx = note_step(n->tick, cl->cap, (uint16_t)tps);
            const uint32_t r = cl->step_ratchet[sidx];
            if (r < 2) continue;
            uint32_t rng = 0;
            if (cl->step_iter[sidx] && !step_trig_pass(cl, sidx, cycle, &rng)) continue;
            const uint32_t sub = tps / r ? tps / r : 1;
            for (uint32_t k = 1; k < r && tr->ratchet_pending_count < 24; k++) {
                if (k * sub < d) continue;        /* (played before the edge) */
                const int ri = (int)tr->ratchet_pending_count++;
                memset(&tr->ratchet_pending[ri], 0, sizeof tr->ratchet_pending[ri]);
                tr->ratchet_pending[ri].pitch = n->pitch;
                tr->ratchet_pending[ri].vel = n->vel;
                tr->ratchet_pending[ri].ticks_until_fire = (uint16_t)(k * sub - d + 1u);   /* (counted down from the next tick) */
                tr->ratchet_pending[ri].gate = (uint16_t)sub;
                tr->ratchet_pending[ri].lane_idx = l;
                tr->ratchet_pending[ri].wri = (uint8_t)(n->pad[1] != 0);
                tr->ratchet_pending[ri].xvg = 100;
                if (tr->pad_mode == PAD_MODE_SLICER && n->pitch >= AU_NOTE_BASE && n->pitch - AU_NOTE_BASE < AU_MAX_SLICES) {
                    tr->ratchet_pending[ri].xon = 1;
                    tr->ratchet_pending[ri].xrev = (uint8_t)(cl->step_xrev[sidx] <= AU_SDIR_REV ? cl->step_xrev[sidx] : AU_SDIR_SLICE);
                    tr->ratchet_pending[ri].xsemi = (int8_t)cl->step_xsemi[sidx];
                    tr->ratchet_pending[ri].xstart = cl->step_xstart[sidx]; tr->ratchet_pending[ri].xlen = cl->step_xlen[sidx];
                }
            }
        }
    }
    cl->pp_dir_state = keep_pp;
}

/* Track t crosses a combined copy's edge (song_edge_cont) playing through:
 * it goes on into region i's clip as the clip carried on before the
 * Combine — a live copy: nothing the track has under way is touched (it
 * plays the regions' effects live); a BAKED copy (song_edge_t.bk) hands over
 * as any written-in copy does, what sounds ringing on and the ratchet hits
 * the copy before could not hold queued. A table groove's early claims hold,
 * its Program is not sent, the pressure it holds is not sent back to 0, and
 * a link's Iter counts from the chain's launch. */
static void song_edge_go_on(seq8_instance_t *inst, int t, int i) {
    song_t *s = &inst->song;
    seq8_track_t *tr = &inst->tracks[t];
    const song_rg_t *r = &s->rg[t][i];
    const int was = song_cur(s, t);
    const int baked = r->e.bk || (was != SONG_RG_NONE && was < s->rg_n[t] && s->rg[t][was].e.bk);
    uint32_t el, e0;
    int c;
    song_tail_at_end(inst, t, song_st(s, t, i));  /* (a live copy's too: one its clip's Bake wrote; none, nothing) */
    if (SONG_RG_LINKED(r)) { song_chain_pos(inst, t, i, &el, &e0); c = SONG_RG_SLOT(r); }
    else { c = CLIP_HID0 + r->row; el = e0 = r->off * (uint32_t)TICKS_PER_STEP; }
    clip_t *nc = &tr->clips[c];
    const int16_t p = nc->program, bm = nc->bank_msb, bl = nc->bank_lsb;
    const int oldc = tr->active_clip;
    const uint8_t ntok = tr->early_tok_n;
    memcpy(inst->song_tok_keep, tr->early_tok, sizeof inst->song_tok_keep);
    /* a live copy hands nothing off: it holds what the regions played, so
     * what the track has under way — notes, ratchet hits, echoes, what an
     * arpeggiator holds — goes on as it did across the span's edge */
    /* a drum copy baked only in some lanes: the lanes kept live go on as
     * live, their ratchet hits still due kept (the hand-off would drop them) */
    uint64_t bkn[2] = { 0, 0 };                   /* the notes whose lanes were baked (a drum copy) */
    int nkeep = 0;
    __typeof__(tr->ratchet_pending[0]) *const keep = inst->song_rp_keep;
    if (baked && tr->pad_mode == PAD_MODE_DRUM) {
        const song_rg_t *cp = !SONG_RG_LINKED(r) ? r : (was != SONG_RG_NONE && was < s->rg_n[t]) ? &s->rg[t][was] : NULL;
        const drum_clip_t *cd = cp && !SONG_RG_LINKED(cp) ? tr->drum_clips[CLIP_HID0 + cp->row] : NULL;
        for (int l = 0; cd && l < DRUM_LANES; l++) {
            if (!dl_owned(cd, l)) continue;
            const clip_t *lc = &dl_r(cd, l)->clip;
            for (uint16_t k = 0; k < lc->note_count; k++)
                if (lc->notes[k].active && (lc->notes[k].pad[1] & (FL_PAD_KEY | FL_PAD_OWN))) {
                    const uint8_t mn = tr->drum_lane_note[l] & 0x7F;
                    bkn[mn >> 6] |= 1ull << (mn & 63);
                    break;
                }
        }
        for (int k = 0; k < (int)tr->ratchet_pending_count; k++) {
            const uint8_t pn = tr->ratchet_pending[k].pitch & 0x7F;
            if (!((bkn[pn >> 6] >> (pn & 63)) & 1u)) keep[nkeep++] = tr->ratchet_pending[k];
        }
    }
    if (baked) song_carry_hand_off(inst, tr);    /* (a baked one: what sounds rings on, as at any edge) */
    nc->program = nc->bank_msb = nc->bank_lsb = -1;
    track_launch_at(inst, t, c, el);
    nc->program = p; nc->bank_msb = bm; nc->bank_lsb = bl;
    song_uq_claims(inst, t, oldc, c, el, ntok);
    song_at_onto(tr, c);
    if (el != e0) song_set_passes(inst, t, c, el, e0);   /* its passes since the chain launched it */
    if (baked && SONG_RG_LINKED(r) && el > e0) { /* the hits the baked copy before could not hold */
        if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[c]) {
            drum_clip_t *dc = tr->drum_clips[c];
            for (int l = 0; l < DRUM_LANES; l++)
                if (dl_owned(dc, l)) song_edge_hits(inst, tr, &dl_rt(dc, l)->clip, (uint8_t)l, dl_r(dc, l)->pfx_params.quantize, el, e0);
        } else if (tr->pad_mode != PAD_MODE_DRUM && !(tr->pad_mode == PAD_MODE_SLICER && nc->pfx_params.rmx_on))
            song_edge_hits(inst, tr, nc, 0xFF, tr->pfx.quantize, el, e0);
    }
    if (baked && tr->pad_mode == PAD_MODE_DRUM) {
        /* a lane kept live: its own hits still due, not those worked out for
         * a baked one */
        int n = 0;
        for (int k = 0; k < (int)tr->ratchet_pending_count; k++) {
            const uint8_t pn = tr->ratchet_pending[k].pitch & 0x7F;
            if ((bkn[pn >> 6] >> (pn & 63)) & 1u) tr->ratchet_pending[n++] = tr->ratchet_pending[k];
        }
        for (int k = 0; k < nkeep && n < 24; k++) tr->ratchet_pending[n++] = keep[k];
        tr->ratchet_pending_count = (uint8_t)n;
    }
    song_cur_on(s, t, i, SONG_RG_LINKED(r) ? SONG_RG_NONE : r->row, r->lnk, song_st(s, t, i));
}


/* The edges a Combine of [a, b) keeps on track t's copy (song_comb_apply,
 * before the regions go): where the region at a carried on from a link
 * before it (cin), the clip the span's last launch put on (cat), and where
 * the last region's clip carried on into a link after b (cout) — each
 * through a combined copy's own edge, combined again, too. *e all zero when
 * none; cb is the span either way. */
static void song_comb_edge(const seq8_instance_t *inst, int t, uint32_t a, uint32_t b, song_edge_t *e) {
    const song_t *s = &inst->song;
    int f = -1, l = -1;
    memset(e, 0, sizeof *e);
    for (int i = 0; i < s->rg_n[t]; i++) {
        if (song_rg_end(s, t, i) <= a || song_st(s, t, i) >= b) continue;
        if (f < 0) f = i;
        l = i;
    }
    if (f < 0) return;
    e->cb = b - a;
    if (song_st(s, t, f) == a && song_link_cont(inst, t, f)) {
        e->cin = s->rg[t][f].lnk;
        e->cq = s->rg[t][f].off;
    } else if (song_st(s, t, f) == a && !SONG_RG_LINKED(&s->rg[t][f]) && song_edge_cont(inst, t, f, NULL, NULL)) {
        e->cin = s->rg[t][f].e.cin;                /* a combined copy's own edge, combined again */
        e->cq = s->rg[t][f].e.cq;
    }
    /* the clip the span's last launch put on */
    if (SONG_RG_LINKED(&s->rg[t][l])) e->cat = s->rg[t][l].lnk;
    if (song_rg_end(s, t, l) == b && SONG_RG_LINKED(&s->rg[t][l]) && song_link_cont(inst, t, l + 1)) {
        uint32_t el, e0;
        song_chain_pos(inst, t, l, &el, &e0);
        e->cout = s->rg[t][l].lnk;
        e->ce = el / (uint32_t)TICKS_PER_STEP + song_ln(s, t, l);
        e->c0 = e0 / (uint32_t)TICKS_PER_STEP;
    } else if (song_rg_end(s, t, l) == b && !SONG_RG_LINKED(&s->rg[t][l]) && song_edge_cont(inst, t, l + 1, NULL, NULL)) {
        e->cout = s->rg[t][l].e.cout;              /* a combined copy's own edge, combined again */
        e->ce = s->rg[t][l].e.ce;
        e->c0 = s->rg[t][l].e.c0;
    }
}

/* The combined copy's edges: those song_comb_edge kept (only when it kept
 * one — else none, not even the span), and whether it was baked. */
static void song_edge_keep(song_edge_t *e, const song_edge_t *kept, int baked) {
    if (kept->cin || kept->cout || kept->cat) {
        e->cin = kept->cin; e->cq = kept->cq; e->ca = 0; e->cb = kept->cb;
        e->cout = kept->cout; e->ce = kept->ce; e->c0 = kept->c0; e->cat = kept->cat;
    }
    e->bk = (uint8_t)baked;
}

/* A Session cut from slot `from` to `to` (song_lnk_move): an edge into or
 * out of that clip follows it. Did one? (cat stays: it names the clip as
 * the span's last launch put it on.) */
static int song_edge_moved(song_edge_t *e, int from, int to) {
    int hit = 0;
    if (e->cin == from + 1)  { e->cin = (uint8_t)(to + 1); hit = 1; }
    if (e->cout == from + 1) { e->cout = (uint8_t)(to + 1); hit = 1; }
    return hit;
}

/* The save: an entry's edge suffix, ":cin:cq:ca:cb:cout:ce:c0:cat" (cat's
 * top bit: baked), written only for a combined copy with an edge, pressure
 * held past its end, or baked (song_serialize). */
static void song_edge_save(FILE *fp, const song_edge_t *e) {
    if (e->cin || e->cout || e->cat || e->bk)
        fprintf(fp, ":%d:%u:%u:%u:%d:%u:%u:%d", e->cin, (unsigned)e->cq, (unsigned)e->ca, (unsigned)e->cb,
                e->cout, (unsigned)e->ce, (unsigned)e->c0, e->cat | (e->bk ? 0x80 : 0));   /* (baked: cat's top bit) */
}

/* ...and loaded (song_parse: a copy's, the suffix's eight fields, zero when
 * absent): kept only when the slots it names can be (a build before baking
 * keeps the region, not its edges). */
static void song_edge_load(song_edge_t *e, const int ce[8]) {
    const int bk = (ce[7] & 0x80) != 0, cat = ce[7] & 0x7F;
    if (ce[0] <= NUM_CLIPS && ce[4] <= NUM_CLIPS && cat <= NUM_CLIPS) {
        e->cin = (uint8_t)ce[0]; e->cq = (uint32_t)ce[1]; e->ca = (uint32_t)ce[2]; e->cb = (uint32_t)ce[3];
        e->cout = (uint8_t)ce[4]; e->ce = (uint32_t)ce[5]; e->c0 = (uint32_t)ce[6]; e->cat = (uint8_t)cat;
        e->bk = bk != 0;
    }
}

/* ---- (end of combined copies' edges) ------------------------------------ */
