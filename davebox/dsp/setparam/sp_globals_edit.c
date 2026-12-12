/* FILE-SCOPE GLOBALS HANDLER for set_param()'s clip/row edit + undo/redo keys --
 * part of the seq8.c single translation unit; #included at FILE scope by
 * seq8_set_param.c (before set_param), NOT a standalone TU; never compile or
 * lint this file on its own. Globals handler (phase 4B group 12): dispatched
 * BEFORE the tN_ block, so it uses only inst/key/val (never tidx/tr/sub --
 * they aren't in scope at the globals dispatch point).
 * Covers GLOBAL-key branches: clip_copy, row_copy, clip_cut, row_cut,
 * drum_clip_copy, drum_clip_cut, row_clear, undo_restore, redo_restore. Each
 * is a top-level `strcmp(key,...)` branch. Returns 1 when it handled the key
 * (caller returns from set_param), 0 to fall through to the remaining globals
 * segment (transport) / the tN_ block. undo_restore/redo_restore build
 * inst->last_restore_info (char[64], read by JS); that string-build -- incl.
 * the deliberate `_off < _cap` snprintf-underflow clamp -- moves verbatim. */
/* ---- Session copies of grown clips: room made first (copy_prep) ----
 *
 * A clip grown past 256 steps copies only into a clip grown as far, and an
 * Undo step holds a grown clip only in a block made for its slot. The SPI
 * thread never allocates, so a copy / cut (a clip or a row) that involves a
 * grown clip is asked ahead: copy_prep "<seq> <op> <cut> <a> <b> [<c> <d>]"
 * names it, each block the feeder is asked for what it needs (cp_room), and
 * copy_ready answers "<seq> <state>" (1 ready, 0 waiting, -1 refused: the
 * song's memory). The UI then sends the edit as ever; one sent without the
 * room it needs is refused, nothing changed. copy_need_<op>_<cut>_<a>_<b>_<c>_<d>
 * says whether an edit needs asking ahead at all (1), so an edit of 256-step
 * clips goes straight through. copy_cancel gives back what a prep took. */
/* (the request, cp_req_t and its CP_* ops: seq8_set_param.c) */
typedef struct { uint8_t st, sc, dt, dc; } cp_pair_t;

/* The (source, destination) clips of an edit. */
static int cp_pairs(const cp_req_t *r, cp_pair_t *p) {
    if (r->op == CP_CLIP || r->op == CP_DCLIP) {
        /* a copy (never a cut) may read a region's copy: a hidden row */
        const int src_ok = r->b < NUM_CLIPS || (!r->cut && r->b >= CLIP_HID0 && r->b < CLIP_SLOTS);
        if (r->a >= NUM_TRACKS || r->c >= NUM_TRACKS || !src_ok || r->d >= NUM_CLIPS) return 0;
        if (r->a == r->c && r->b == r->d) return 0;
        p[0].st = r->a; p[0].sc = r->b; p[0].dt = r->c; p[0].dc = r->d;
        return 1;
    }
    if (r->op == CP_ROW) {
        if (r->a >= NUM_CLIPS || r->b >= NUM_CLIPS || r->a == r->b) return 0;
        for (int t = 0; t < NUM_TRACKS; t++) { p[t].st = p[t].dt = (uint8_t)t; p[t].sc = r->a; p[t].dc = r->b; }
        return NUM_TRACKS;
    }
    if (r->op == CP_CAP) {            /* each track's clip into the row; a track that keeps its own, onto itself */
        if (r->cut || r->a >= NUM_CLIPS) return 0;
        for (int t = 0; t < NUM_TRACKS; t++) {
            const uint8_t sc = r->src[t];
            if (!(sc < NUM_CLIPS || (sc >= CLIP_HID0 && sc < CLIP_SLOTS))) return 0;
            p[t].st = p[t].dt = (uint8_t)t; p[t].sc = sc; p[t].dc = r->a;
        }
        return NUM_TRACKS;
    }
    if (r->op == CP_LANE) {           /* the clip onto itself: its Undo room */
        if (r->a >= NUM_TRACKS || r->b >= NUM_CLIPS || r->c >= DRUM_LANES || r->d >= DRUM_LANES || r->c == r->d) return 0;
        p[0].st = p[0].dt = r->a; p[0].sc = p[0].dc = r->b;
        return 1;
    }
    if (r->op == CP_CLEAR) {          /* each clip of the row onto itself: its Undo room */
        if (r->a >= NUM_CLIPS) return 0;
        for (int t = 0; t < NUM_TRACKS; t++) { p[t].st = p[t].dt = (uint8_t)t; p[t].sc = p[t].dc = r->a; }
        return NUM_TRACKS;
    }
    return 0;
}

/* Drum clip dc's grown lanes: a mask, and the longest. */
static uint32_t cp_dlanes(const drum_clip_t *dc, uint32_t *most) {
    uint32_t m = 0;
    if (!dc) return 0;
    for (int l = 0; l < DRUM_LANES; l++)
        if (dl_owned(dc, l) && dc->lane_p[l]->clip.ext) {
            m |= 1u << l;
            if (most && dc->lane_p[l]->clip.cap > *most) *most = dc->lane_p[l]->clip.cap;
        }
    return m;
}
static int cp_popc(uint32_t m) { int n = 0; while (m) { m &= m - 1; n++; } return n; }

/* The drum side of an edit's room: the destination lanes grown as far as
 * the source's, and the Undo room for the drum clips' grown lanes — a
 * drum clip copy's image (dub, sized ahead), the row images' pool (rub)
 * for a cut, a row or a clear. 1 / 0 / -1 as cp_room. */
static int cp_room_drum(seq8_instance_t *inst, const cp_req_t *r, const cp_pair_t *p, int n, int ask, int fresh) {
    int res = 1;
    uint32_t cnt = 0, cap = 0, imgn = 0;
    if (r->op == CP_LANE) {          /* the destination lane grown as far; the clip's image */
        drum_clip_t *dc = inst->tracks[r->a].drum_clips[r->b];
        uint32_t m = cp_dlanes(dc, &cap);
        if ((m >> r->c) & 1u) {
            const uint32_t want = dc->lane_p[r->c]->clip.cap;
            drum_lane_t *dl = dl_owned(dc, r->d) ? dc->lane_p[r->d] : NULL;
            if (!(dl && dl->clip.ext && dl->clip.cap >= want)) {
                if (dl && dl->cb_refused && !fresh) return -1;
                res = 0;
                if (ask && (dl || (dl = dl_w(inst, dc, r->d))) && (!dl->cb_pending || dl->cb_refused)) {
                    if (!dl->clip.ext) inst->cp.lgrew[0] |= 1u << r->d;
                    (void)lane_grow_request(inst, r->a, r->b, r->d, want);
                }
            }
            m |= 1u << r->d;
        }
        cnt = imgn = (uint32_t)cp_popc(m);
    } else
    for (int i = 0; i < n; i++) {
        seq8_track_t *dtr = &inst->tracks[p[i].dt];
        const drum_clip_t *sdc = inst->tracks[p[i].st].drum_clips[p[i].sc];
        uint32_t sm = cp_dlanes(sdc, &cap);
        uint32_t dm = cp_dlanes(dtr->drum_clips[p[i].dc], &cap);
        if (r->cut) cnt += (uint32_t)cp_popc(sm);
        cnt += (uint32_t)cp_popc(sm | dm);
        if ((uint32_t)cp_popc(sm | dm) > imgn) imgn = (uint32_t)cp_popc(sm | dm);
        if (r->op == CP_CLEAR || !sm) continue;
        /* the destination's lanes grown as far as the source's */
        drum_clip_t *ddc = dtr->drum_clips[p[i].dc];
        if (!ddc) {
            if (!ask) return 0;
            if (!drum_clip_ensure(inst, dtr, p[i].dc)) { res = 0; continue; }
            ddc = dtr->drum_clips[p[i].dc];
            drum_lanes_init(inst, ddc);
        }
        for (int l = 0; l < DRUM_LANES; l++) {
            if (!((sm >> l) & 1u)) continue;
            const uint32_t want = sdc->lane_p[l]->clip.cap;
            drum_lane_t *dl = dl_owned(ddc, l) ? ddc->lane_p[l] : NULL;
            if (dl && dl->clip.ext && dl->clip.cap >= want) continue;
            if (dl && dl->cb_refused && !fresh) return -1;
            res = 0;
            if (!ask) continue;
            if (!dl && !(dl = dl_w(inst, ddc, l))) continue;      /* the ring short: next block */
            if (!dl->cb_pending || dl->cb_refused) {
                if (!dl->clip.ext) inst->cp.lgrew[i] |= 1u << l;
                (void)lane_grow_request(inst, p[i].dt, p[i].dc, l, want);
            }
        }
    }
    if (!cnt || cap <= SEQ_STEPS) return res;
    const int drop = __atomic_load_n(&inst->ub_drop, __ATOMIC_ACQUIRE);
    if ((r->op == CP_DCLIP && !r->cut) || r->op == CP_LANE) {   /* the drum clip image: sized ahead */
        for (int i = 0; i < 2; i++)
            for (uint32_t k = 0; k < imgn && k < DRUM_LANES; k++)
                if (drop || __atomic_load_n(&inst->dub_cap[i][k], __ATOMIC_ACQUIRE) < cap) {
                    if (!cb_retry_ok(&g_memo_ub)) return -1;
                    res = 0;
                }
        return res;
    }
    if (cnt > RUB_MAX) return -1;
    if (ask) {
        if (inst->rub_want_n < cnt) inst->rub_want_n = (uint16_t)cnt;
        if (inst->rub_want_cap < cap) inst->rub_want_cap = cap;
    }
    for (int i = 0; i < 2; i++)
        for (uint32_t k = 0; k < cnt; k++)
            if (drop || __atomic_load_n(&inst->rub_cap[i][k], __ATOMIC_ACQUIRE) < cap) {
                if (!cb_retry_ok(&g_memo_ub)) return -1;
                res = 0;
            }
    return res;
}

/* How far a destination is grown once the copy is in: its own size, or the
 * source's (0: on its grid). */
static uint32_t cp_dst_cap(const clip_t *s, const clip_t *d) {
    uint32_t n = d->ext ? d->cap : 0;
    if (s->ext && s->cap > n) n = s->cap;
    return n;
}

/* What each slot of the edit's Undo step holds, in the slots the edit's
 * undo_begin_* takes them in (a copy, its destination(s); a cut, its
 * source(s) then its destination(s)): the steps of a grown clip (need, 0:
 * none), and its lanes past 512 points (lane_n of them, lane_cap points at
 * most) — a destination's before the edit or after it, whichever is more. */
static int cp_slots(const seq8_instance_t *inst, const cp_req_t *r, const cp_pair_t *p, int n,
                    uint32_t *need, uint32_t *lane_n, uint32_t *lane_cap) {
    int k = 0;
    if (r->cut && r->op != CP_LANE)
        for (int i = 0; i < n; i++, k++) {
            const clip_t *s = &inst->tracks[p[i].st].clips[p[i].sc];
            need[k] = s->ext ? s->cap : 0;
            pa_long_lanes(inst, p[i].st, p[i].sc, &lane_n[k], &lane_cap[k]);
        }
    for (int i = 0; i < n; i++, k++) {
        uint32_t sn, sm;
        need[k] = cp_dst_cap(&inst->tracks[p[i].st].clips[p[i].sc], &inst->tracks[p[i].dt].clips[p[i].dc]);
        pa_long_lanes(inst, p[i].dt, p[i].dc, &lane_n[k], &lane_cap[k]);
        pa_long_lanes(inst, p[i].st, p[i].sc, &sn, &sm);
        if (sn > lane_n[k]) lane_n[k] = sn;
        if (sm > lane_cap[k]) lane_cap[k] = sm;
    }
    return k;
}

/* Does the edit involve a grown clip, a grown drum lane or a lane past 512
 * points, on either side? (0: it needs nothing made) */
static int cp_need(const seq8_instance_t *inst, const cp_req_t *r) {
    cp_pair_t p[NUM_TRACKS];
    const int n = cp_pairs(r, p);
    if (r->op == CP_LANE && n) {       /* only its two lanes (the clip's image is sized ahead) */
        const uint32_t m = cp_dlanes(inst->tracks[r->a].drum_clips[r->b], NULL);
        return (int)(((m >> r->c) | (m >> r->d)) & 1u);
    }
    for (int i = 0; i < n; i++)
        if (slot_grown(inst, p[i].st, p[i].sc) || slot_grown(inst, p[i].dt, p[i].dc)
            || !pa_clip_fits(inst, p[i].st, p[i].sc) || !pa_clip_fits(inst, p[i].dt, p[i].dc)) return 1;
    return 0;
}

/* Is the room the edit needs made? 1 yes, 0 not yet (asked of the feeder
 * when `ask`), -1 refused (the song's memory). SPI thread. */
static int cp_room(seq8_instance_t *inst, const cp_req_t *r, int ask) {
    cp_pair_t p[NUM_TRACKS];
    uint32_t need[UNDO_MAX_CLIPS], lane_n[UNDO_MAX_CLIPS], lane_cap[UNDO_MAX_CLIPS];
    const int n = cp_pairs(r, p);
    const int fresh = ask && inst->cp.fresh;
    int res = 1;
    {
        const int dr = cp_room_drum(inst, r, p, n, ask, fresh);
        if (dr < 0) return -1;
        if (!dr) res = 0;
    }
    for (int i = 0; i < n; i++) {
        /* a lane past 512 points: its destination lane grown as far */
        if (!pa_clip_fits(inst, p[i].st, p[i].sc)) {
            const int pr = ask ? pa_copy_ready(inst, p[i].st, p[i].sc, p[i].dt, p[i].dc)
                               : pa_copy_fits(inst, p[i].st, p[i].sc, p[i].dt, p[i].dc);
            if (pr < 0) return -1;
            if (!pr) res = 0;
        }
        const clip_t *s = &inst->tracks[p[i].st].clips[p[i].sc];
        const clip_t *d = &inst->tracks[p[i].dt].clips[p[i].dc];
        if (!s->ext || (d->ext && d->cap >= s->cap)) continue;
        if (inst->cb_refused[p[i].dt][p[i].dc] && !fresh) return -1;
        res = 0;
        if (ask && (!inst->cb_pending[p[i].dt][p[i].dc] || inst->cb_refused[p[i].dt][p[i].dc])) {
            if (!d->ext) inst->cp.grew[i] = 1;
            (void)clip_grow_request(inst, p[i].dt, p[i].dc, s->cap);
        }
    }
    const int ns = cp_slots(inst, r, p, n, need, lane_n, lane_cap);
    const int lslot = (r->op == CP_DCLIP && !r->cut) || r->op == CP_LANE ? LUB_DRUM : -1;   /* a drum clip's own step: the drum slot */
    const int u = undo_slots_room(inst, ns, need, lane_n, lane_cap, ask, lslot);
    if (u < 0) return -1;
    if (!u) res = 0;
    if (ask) inst->cp.fresh = 0;
    return res;
}

/* The request a prep is for. */
static cp_req_t cp_cur(const seq8_instance_t *inst) {
    cp_req_t r = { inst->cp.op, inst->cp.cut, inst->cp.a, inst->cp.b, inst->cp.c, inst->cp.d, {0} };
    memcpy(r.src, inst->cp.src, sizeof r.src);
    return r;
}
static int cp_same(const cp_req_t *x, const cp_req_t *y) {
    return x->op == y->op && x->cut == y->cut && x->a == y->a && x->b == y->b && x->c == y->c && x->d == y->d
        && !memcmp(x->src, y->src, sizeof x->src);
}

/* A prep whose edit is not made: the destinations it grew go back to their
 * grids (they held 256-step clips: nothing is lost). */
static void cp_giveback(seq8_instance_t *inst) {
    if (!inst->cp.busy) return;
    const cp_req_t r = cp_cur(inst);
    cp_pair_t p[NUM_TRACKS];
    const int n = cp_pairs(&r, p);
    for (int i = 0; i < n; i++) {
        if (inst->cp.grew[i]) clip_release_request(inst, p[i].dt, p[i].dc);
        drum_clip_t *ddc = inst->tracks[p[i].dt].drum_clips[p[i].dc];
        for (int l = 0; l < DRUM_LANES && ddc; l++)          /* ...and the drum lanes */
            if (((inst->cp.lgrew[i] >> l) & 1u) && dl_owned(ddc, l)) lane_release(inst, ddc->lane_p[l]);
    }
    memset(inst->cp.grew, 0, sizeof inst->cp.grew);
    memset(inst->cp.lgrew, 0, sizeof inst->cp.lgrew);
    /* ...and the empty lanes it made to be grown (pa_copy_ready) */
    pa_lock(inst);
    pa_write_begin(inst);
    for (int k = 0; k < PA_MAX_ENTRIES; k++) {
        pa_entry_t *e = &inst->pa_entries[k];
        if (!e->used || e->count || !inst->pg_want[k]) continue;
        for (int i = 0; i < n; i++)
            if (e->track == p[i].dt && e->clip == p[i].dc) { pa_entry_free(inst, e); break; }
    }
    pa_targets_gc(inst);
    pa_write_end(inst);
    pa_unlock(inst);
    inst->cp.busy = 0;
}

/* May this edit run now? Yes when it needs nothing made, or its room is
 * made; else it is refused, nothing changed. The prep it was asked by is
 * done either way. */
static int cp_ok(seq8_instance_t *inst, const cp_req_t *r) {
    const int ok = !cp_need(inst, r) || cp_room(inst, r, 0) == 1;
    if (inst->cp.busy) {
        const cp_req_t c = cp_cur(inst);
        if (cp_same(&c, r)) {
            if (ok) { memset(inst->cp.grew, 0, sizeof inst->cp.grew); memset(inst->cp.lgrew, 0, sizeof inst->cp.lgrew); inst->cp.busy = 0; }
            else cp_giveback(inst);
        }
    }
    return ok;
}

/* "<op>_<cut>_<a>_<b>_<c>_<d>" or the same with spaces: the request; a
 * Capture's "6_0_<row>_<src 0>_..._<src 7>". */
static int cp_parse(const char *v, cp_req_t *r) {
    int x[3 + NUM_TRACKS] = {0}, i;
    memset(r, 0, sizeof *r);
    for (i = 0; i < 3 + NUM_TRACKS && *v; i++) {
        while (*v == ' ' || *v == '_') v++;
        if (*v < '0' || *v > '9') break;
        while (*v >= '0' && *v <= '9') x[i] = x[i] * 10 + (*v++ - '0');
        if (x[i] > 255) return 0;
    }
    if (i < 3) return 0;                 /* (a row clear: op, cut, row) */
    r->op = (uint8_t)x[0]; r->cut = (uint8_t)(x[1] != 0);
    r->a = (uint8_t)x[2];
    if (r->op == CP_CAP) {
        if (i < 3 + NUM_TRACKS) return 0;
        for (int t = 0; t < NUM_TRACKS; t++) r->src[t] = (uint8_t)x[3 + t];
    } else {
        r->b = (uint8_t)x[3]; r->c = (uint8_t)x[4]; r->d = (uint8_t)x[5];
    }
    cp_pair_t p[NUM_TRACKS];
    return cp_pairs(r, p) > 0;
}
static int cp_need_key(const seq8_instance_t *inst, const char *v) {
    cp_req_t r;
    return cp_parse(v, &r) ? cp_need(inst, &r) : 0;
}

/* SPI thread, each block: a prep goes on asking (and is answered by
 * copy_ready); with none (nor a conversion waiting with its own), Undo slot
 * blocks no step holds are let go. */
static void cp_step(seq8_instance_t *inst) {
    pa_undo_restore_end(inst);
    lub_check(inst);
    if (inst->cp.busy) {
        if (inst->cp.state >= 0) {
            const cp_req_t r = cp_cur(inst);
            inst->cp.state = (int8_t)cp_room(inst, &r, 1);
            if (inst->cp.state < 0) { cp_giveback(inst); inst->cp.busy = 1; inst->cp.state = -1; }
        }
        return;
    }
    if (conv_holds_undo_room(inst)) return;   /* a conversion's, asked and not yet taken */
    if (bk_holds_undo_room(inst)) return;     /* a scene bake's, while it runs */
    if (inst->rub_want_n && !rub_held(inst)) { inst->rub_want_n = 0; inst->rub_want_cap = 0; inst->ub_check = 1; }
    for (int k = 1; k < UNDO_MAX_CLIPS; k++) {
        if (inst->ub_want[k] && !ub_slot_held(inst, k)) { inst->ub_want[k] = 0; inst->ub_check = 1; }
        if (inst->lub_want_n[k] && !lub_slot_held(inst, k)) { inst->lub_want_n[k] = 0; inst->lub_want_cap[k] = 0; }
    }
}

/* A clip's steps and notes onto dst: as the Session copy has always written
 * them for 256-step clips (the steps, the notes rebuilt from them); a grown
 * clip, or one copied into a grown clip, whole — every step it holds, and its
 * notes as they are (the room for them made first: cp_ok). */
static void cp_clip_steps(clip_t *dst, const clip_t *src) {
    if (!src->ext && !dst->ext) {
        memcpy(dst->steps,            src->steps,            SEQ_STEPS);
        memcpy(dst->step_notes,       src->step_notes,       SEQ_STEPS * 8);
        memcpy(dst->step_note_count,  src->step_note_count,  SEQ_STEPS);
        memcpy(dst->step_vel,         src->step_vel,         SEQ_STEPS);
        memcpy(dst->step_gate,        src->step_gate,        SEQ_STEPS * sizeof(uint16_t));
        memcpy(dst->note_tick_offset, src->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
        memcpy(dst->step_iter,    src->step_iter,    SEQ_STEPS);
        memcpy(dst->step_random,  src->step_random,  SEQ_STEPS);
        memcpy(dst->step_ratchet, src->step_ratchet, SEQ_STEPS);
        memcpy(dst->step_xrev, src->step_xrev, SEQ_STEPS);
        memcpy(dst->step_xsemi, src->step_xsemi, SEQ_STEPS);
        memcpy(dst->step_xstart, src->step_xstart, SEQ_STEPS);
        memcpy(dst->step_xlen, src->step_xlen, SEQ_STEPS);
        clip_migrate_to_notes(dst);
        return;
    }
    const size_t n = src->cap < dst->cap ? src->cap : dst->cap;   /* (cp_ok: dst holds src) */
    clip_steps_copy(dst, src, n);
    clip_steps_reset(dst, n, dst->cap);
    const uint32_t nc = src->note_count < dst->note_cap ? src->note_count : dst->note_cap;
    memcpy(dst->notes, src->notes, (size_t)nc * sizeof(note_t));
    if (dst->note_cap > nc) memset(dst->notes + nc, 0, (size_t)(dst->note_cap - nc) * sizeof(note_t));
    dst->note_count = (uint16_t)nc;
    dst->xs_n = src->xs_n;
    memcpy(dst->xs, src->xs, sizeof dst->xs);
    dst->occ_dirty = 1;
}

static int sp_globals_edit(sp_ctx_t *cx) {
    seq8_instance_t *inst = cx->inst;
    const char *key = cx->key;
    const char *val = cx->val;

    if (!strcmp(key, "copy_prep")) {     /* "<seq> <op> <cut> <a> <b> [<c> <d>]" */
        const char *p = val;
        uint32_t seq = 0;
        cp_req_t r;
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') seq = seq * 10 + (uint32_t)(*p++ - '0');
        if (inst->cp.busy) {                 /* another prep's: given back */
            const cp_req_t c = cp_cur(inst);
            if (!cp_parse(p, &r) || !cp_same(&c, &r)) cp_giveback(inst);
        }
        inst->cp.seq = seq;
        if (!cp_parse(p, &r)) { inst->cp.busy = 0; return 1; }
        if (!inst->cp.busy) { memset(inst->cp.grew, 0, sizeof inst->cp.grew); memset(inst->cp.lgrew, 0, sizeof inst->cp.lgrew); inst->cp.fresh = 1; }
        inst->cp.op = r.op; inst->cp.cut = r.cut;
        inst->cp.a = r.a; inst->cp.b = r.b; inst->cp.c = r.c; inst->cp.d = r.d;
        memcpy(inst->cp.src, r.src, sizeof inst->cp.src);
        inst->cp.busy = 1;
        inst->cp.state = (int8_t)cp_room(inst, &r, 1);
        if (inst->cp.state < 0) { cp_giveback(inst); inst->cp.busy = 1; inst->cp.state = -1; }
        return 1;
    }
    if (!strcmp(key, "copy_cancel")) {
        cp_giveback(inst);
        inst->cp.busy = 0;
        return 1;
    }

    if (!strcmp(key, "clip_copy")) {
        const char *p = val;
        int nums[4], i;
        for (i = 0; i < 4; i++) {
            while (*p == ' ') p++;
            nums[i] = 0;
            while (*p >= '0' && *p <= '9') nums[i] = nums[i]*10 + (*p++ - '0');
        }
        {
            int srcT = clamp_i(nums[0], 0, NUM_TRACKS-1);
            /* the source may be a region's copy (an owned hidden row):
             * Capture copies what a track plays */
            int srcC = clip_row_live(nums[1], song_hid_mask(&inst->song)) ? nums[1] : clamp_i(nums[1], 0, NUM_CLIPS-1);
            int dstT = clamp_i(nums[2], 0, NUM_TRACKS-1);
            int dstC = clamp_i(nums[3], 0, NUM_CLIPS-1);
            clip_t *src = &inst->tracks[srcT].clips[srcC];
            clip_t *dst = &inst->tracks[dstT].clips[dstC];
            if (srcT == dstT && srcC == dstC) return 1;
            /* Audio and Slicer clips paste onto their own kind (an Audio
             * clip with its sample, a Slicer's as steps playing the
             * destination's chops); between the two the sample crosses
             * (au_paste_to_slicer / _to_audio); nothing else crosses into or
             * out of either (their notes are chops, not pitches). */
            {
                int sk = au_kind(inst->tracks[srcT].pad_mode), dk = au_kind(inst->tracks[dstT].pad_mode);
                if (sk != dk) {
                    if (sk == 1 && dk == 2) au_paste_to_slicer(inst, srcT, srcC, dstT, dstC);
                    else if (sk == 2 && dk == 1) au_paste_to_audio(inst, srcT, dstT, dstC);
                    return 1;
                }
            }
            {   /* a grown clip: only with its room made (copy_prep), else refused */
                const cp_req_t r = { CP_CLIP, 0, (uint8_t)srcT, (uint8_t)srcC, (uint8_t)dstT, (uint8_t)dstC, {0} };
                if (!inst->cp.inside && !cp_ok(inst, &r)) return 1;
            }
            undo_begin_single(inst, dstT, dstC);
            dst->length        = src->length;
            dst->loop_start    = src->loop_start;
            dst->ticks_per_step = src->ticks_per_step;
            dst->playback_dir   = src->playback_dir;
            dst->playback_audio_reverse = src->playback_audio_reverse;
            dst->pp_dir_state   = initial_pp_dir(dst->playback_dir);
            dst->pfx_params    = src->pfx_params;
            dst->active = src->active;
            cp_clip_steps(dst, src);
            clip_copy_cond_fields(dst, src);
            clip_copy_program(dst, src);
            at_put(inst, &inst->tracks[dstT], dstC, at_r(&inst->tracks[srcT], srcC));
            pa_copy_clip(inst, srcT, srcC, dstT, dstC);
            if (inst->tracks[srcT].pad_mode == PAD_MODE_AUDIO) au_copy_clip(inst, srcT, srcC, dstT, dstC, 0);
            if ((int)inst->tracks[dstT].active_clip == dstC)
                pfx_sync_from_clip(&inst->tracks[dstT]);
            rui_mark(inst, dstT, dstC);   /* only the destination clip changed */
            /* pa_copy_clip above already marks it (pa_mark_dirty, always);
             * said here too so the save does not hang off the automation
             * copy — row_copy / clip_cut / drum_clip_copy mark it directly. */
            inst->state_dirty = 1;
        }
        return 1;
    }

    /* Capture + a scene button: each track's clip that plays (a region's copy
     * included) into one row, "<row> <src 0> ... <src 7>" (a track's own row
     * number: it keeps its clip), as ONE Undo step — the row's, as a row copy
     * takes — with every copy's own step held off (undo_locked), as a scene
     * bake does. Its room (grown clips) asked ahead as one: CP_CAP. */
    if (!strcmp(key, "row_capture")) {
        cp_req_t r;
        char v[48];
        int t;
        memset(&r, 0, sizeof r);
        r.op = CP_CAP;
        {
            const char *p = val;
            int x[1 + NUM_TRACKS], i;
            for (i = 0; i < 1 + NUM_TRACKS; i++) {
                while (*p == ' ') p++;
                if (*p < '0' || *p > '9') return 1;
                x[i] = 0;
                while (*p >= '0' && *p <= '9') { x[i] = x[i] * 10 + (*p++ - '0'); if (x[i] > 255) return 1; }
            }
            r.a = (uint8_t)x[0];
            for (t = 0; t < NUM_TRACKS; t++) r.src[t] = (uint8_t)x[1 + t];
        }
        {
            cp_pair_t pp[NUM_TRACKS];
            if (cp_pairs(&r, pp) != NUM_TRACKS) return 1;
        }
        if (!cp_ok(inst, &r)) return 1;
        undo_begin_row(inst, r.a);
        inst->undo_locked = 1;
        inst->cp.inside = 1;     /* each copy's own room check (its own Undo step's) does not apply */
        for (t = 0; t < NUM_TRACKS; t++) {      /* (a track's own row: the copy returns at once) */
            snprintf(v, sizeof v, "%d %d %d %d", t, (int)r.src[t], t, (int)r.a);
            set_param(inst, inst->tracks[t].pad_mode == PAD_MODE_DRUM ? "drum_clip_copy" : "clip_copy", v);
        }
        inst->cp.inside = 0;
        inst->undo_locked = 0;
        return 1;
    }

    if (!strcmp(key, "row_copy")) {
        const char *p = val;
        int srcRow = 0, dstRow = 0, t;
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') srcRow = srcRow*10 + (*p++ - '0');
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') dstRow = dstRow*10 + (*p++ - '0');
        srcRow = clamp_i(srcRow, 0, NUM_CLIPS-1);
        dstRow = clamp_i(dstRow, 0, NUM_CLIPS-1);
        if (srcRow == dstRow) return 1;
        {   /* a grown clip in either row: only with its room made (copy_prep), else refused */
            const cp_req_t r = { CP_ROW, 0, (uint8_t)srcRow, (uint8_t)dstRow, 0, 0 };
            if (!cp_ok(inst, &r)) return 1;
        }
        undo_begin_row(inst, dstRow);
        for (t = 0; t < NUM_TRACKS; t++) {
            clip_t *src = &inst->tracks[t].clips[srcRow];
            clip_t *dst = &inst->tracks[t].clips[dstRow];
            dst->length         = src->length;
            dst->loop_start     = src->loop_start;
            dst->ticks_per_step = src->ticks_per_step;
            dst->playback_dir   = src->playback_dir;
            dst->playback_audio_reverse = src->playback_audio_reverse;
            dst->pp_dir_state   = initial_pp_dir(dst->playback_dir);
            dst->pfx_params     = src->pfx_params;
            dst->active = src->active;
            cp_clip_steps(dst, src);
            clip_copy_cond_fields(dst, src);
            clip_copy_program(dst, src);
            pa_copy_clip(inst, t, srcRow, t, dstRow);
            if (inst->tracks[t].pad_mode == PAD_MODE_AUDIO) au_copy_clip(inst, t, srcRow, t, dstRow, 0);
            at_put(inst, &inst->tracks[t], dstRow, at_r(&inst->tracks[t], srcRow));
            if ((int)inst->tracks[t].active_clip == dstRow)
                pfx_sync_from_clip(&inst->tracks[t]);
        }
        /* Copy drum clips for all tracks */
        for (t = 0; t < NUM_TRACKS; t++) {
            drum_clip_t *dsrc = inst->tracks[t].drum_clips[srcRow];
            drum_clip_t *ddst = inst->tracks[t].drum_clips[dstRow];
            int l;
            if (!dsrc) { /* nothing to copy; re-init dst lanes (keep allocated)
                            rather than freeing to NULL — a drum track's active
                            clip must never go NULL (crash invariant; mirrors
                            row_cut's empty-source handling). */
                if (ddst) {
                    for (l = 0; l < DRUM_LANES; l++)
                        pfx_note_off_imm(inst, &inst->tracks[t], inst->tracks[t].drum_lane_note[l]);
                    drum_clip_clips_init(inst, ddst);
                }
                continue;
            }
            if (!ddst) { /* dst's drum clip: from the ring (never allocated here) */
                if (!drum_clip_ensure(inst, &inst->tracks[t], dstRow)) continue;
                ddst = inst->tracks[t].drum_clips[dstRow];
                drum_lanes_init(inst, ddst);   /* every lane to its defaults */
            }
            for (l = 0; l < DRUM_LANES; l++)
                drum_lane_copy_into(inst, ddst, l, dsrc, l, 0);
        }
        rui_touch(inst);   /* row copy spans all tracks — full re-sync */
        inst->state_dirty = 1;
        return 1;
    }

    if (!strcmp(key, "clip_cut")) {
        /* clip_cut "srcT srcC dstT dstC" — copy src→dst then hard-reset src; atomic undo */
        const char *p = val;
        int nums[4], i;
        for (i = 0; i < 4; i++) {
            while (*p == ' ') p++;
            nums[i] = 0;
            while (*p >= '0' && *p <= '9') nums[i] = nums[i]*10 + (*p++ - '0');
        }
        {
            int srcT = clamp_i(nums[0], 0, NUM_TRACKS-1);
            int srcC = clamp_i(nums[1], 0, NUM_CLIPS-1);
            int dstT = clamp_i(nums[2], 0, NUM_TRACKS-1);
            int dstC = clamp_i(nums[3], 0, NUM_CLIPS-1);
            if (srcT == dstT && srcC == dstC) return 1;
            seq8_track_t *srcTr = &inst->tracks[srcT];
            seq8_track_t *dstTr = &inst->tracks[dstT];
            clip_t *src = &srcTr->clips[srcC];
            clip_t *dst = &dstTr->clips[dstC];
            if (au_kind(srcTr->pad_mode) != au_kind(dstTr->pad_mode)) return 1;   /* a cut stays in its kind */
            {   /* a grown clip: only with its room made (copy_prep), else refused */
                const cp_req_t r = { CP_CLIP, 1, (uint8_t)srcT, (uint8_t)srcC, (uint8_t)dstT, (uint8_t)dstC };
                if (!cp_ok(inst, &r)) return 1;
            }
            undo_begin_clip_pair(inst, srcT, srcC, dstT, dstC);
            dst->length         = src->length;
            dst->loop_start     = src->loop_start;
            dst->ticks_per_step = src->ticks_per_step;
            dst->playback_dir   = src->playback_dir;
            dst->playback_audio_reverse = src->playback_audio_reverse;
            dst->pp_dir_state   = initial_pp_dir(dst->playback_dir);
            dst->pfx_params     = src->pfx_params;
            dst->active = src->active;
            cp_clip_steps(dst, src);
            clip_copy_cond_fields(dst, src);
            clip_copy_program(dst, src);
            pa_move_clip(inst, srcT, srcC, dstT, dstC);
            if (srcTr->pad_mode == PAD_MODE_AUDIO) au_copy_clip(inst, srcT, srcC, dstT, dstC, 1);
            at_put(inst, dstTr, dstC, at_r(srcTr, srcC));
            if ((int)dstTr->active_clip == dstC) pfx_sync_from_clip(dstTr);
            silence_track_notes_v2(inst, srcTr);
            clip_init(src);
            at_clear(srcTr, srcC);
            if ((int)srcTr->active_clip == srcC) pfx_sync_from_clip(srcTr);
            srcTr->rec_pending_count = 0;
            srcTr->recording = 0;
            if (srcTr->queued_clip == srcC) srcTr->queued_clip = -1;
            if (srcT == dstT) song_lmv_cut(inst, srcT, srcC, dstC);   /* the song's links follow */
            rui_mark(inst, dstT, dstC);   /* dest filled + src cleared */
            rui_mark(inst, srcT, srcC);
            inst->state_dirty = 1;
        }
        return 1;
    }

    if (!strcmp(key, "row_cut")) {
        /* row_cut "srcRow dstRow" — copy all tracks src→dst then hard-reset src; atomic undo */
        const char *p = val;
        int srcRow = 0, dstRow = 0, t;
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') srcRow = srcRow*10 + (*p++ - '0');
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') dstRow = dstRow*10 + (*p++ - '0');
        srcRow = clamp_i(srcRow, 0, NUM_CLIPS-1);
        dstRow = clamp_i(dstRow, 0, NUM_CLIPS-1);
        if (srcRow == dstRow) return 1;
        {   /* a grown clip in either row: only with its room made (copy_prep), else refused */
            const cp_req_t r = { CP_ROW, 1, (uint8_t)srcRow, (uint8_t)dstRow, 0, 0 };
            if (!cp_ok(inst, &r)) return 1;
        }
        undo_begin_row_pair(inst, srcRow, dstRow);
        for (t = 0; t < NUM_TRACKS; t++) {
            seq8_track_t *tr = &inst->tracks[t];
            clip_t *src = &tr->clips[srcRow];
            clip_t *dst = &tr->clips[dstRow];
            dst->length         = src->length;
            dst->loop_start     = src->loop_start;
            dst->ticks_per_step = src->ticks_per_step;
            dst->pfx_params     = src->pfx_params;
            dst->playback_dir   = src->playback_dir;
            dst->playback_audio_reverse = src->playback_audio_reverse;
            dst->pp_dir_state   = initial_pp_dir(dst->playback_dir);
            dst->active = src->active;
            cp_clip_steps(dst, src);
            clip_copy_cond_fields(dst, src);
            clip_copy_program(dst, src);
            pa_move_clip(inst, t, srcRow, t, dstRow);
            if (tr->pad_mode == PAD_MODE_AUDIO) au_copy_clip(inst, t, srcRow, t, dstRow, 1);
            at_put(inst, tr, dstRow, at_r(tr, srcRow));
            if ((int)tr->active_clip == dstRow) pfx_sync_from_clip(tr);
            silence_track_notes_v2(inst, tr);
            clip_init(src);
            at_clear(tr, srcRow);
            if ((int)tr->active_clip == srcRow) pfx_sync_from_clip(tr);
            tr->rec_pending_count = 0;
            tr->recording = 0;
            if (tr->queued_clip == srcRow) tr->queued_clip = -1;
        }
        /* Copy drum clips src→dst then clear src for all tracks */
        for (t = 0; t < NUM_TRACKS; t++) {
            seq8_track_t *tr = &inst->tracks[t];
            drum_clip_t *dsrc = tr->drum_clips[srcRow];
            drum_clip_t *ddst = tr->drum_clips[dstRow];
            int l;
            if (!dsrc && !ddst) continue;
            if (!dsrc) {
                /* Nothing to copy; re-init dst lanes (still drum mode) */
                for (l = 0; l < DRUM_LANES; l++)
                    pfx_note_off_imm(inst, tr, tr->drum_lane_note[l]);
                drum_clip_clips_init(inst, ddst);
                continue;
            }
            if (!ddst) {   /* from the ring (never allocated here) */
                if (!drum_clip_ensure(inst, tr, dstRow)) continue;
                ddst = tr->drum_clips[dstRow];
                drum_lanes_init(inst, ddst);   /* every lane to its defaults */
            }
            for (l = 0; l < DRUM_LANES; l++) {
                drum_lane_copy_into(inst, ddst, l, dsrc, l, 0);
                pfx_note_off_imm(inst, tr, tr->drum_lane_note[l]);
            }
            inst->lane_keep = 1;                 /* (a grown lane keeps its block, emptied: the Undo fits) */
            drum_clip_clips_init(inst, dsrc);   /* the source's clips cleared, effects and pitch kept */
            inst->lane_keep = 0;
        }
        for (t = 0; t < NUM_TRACKS; t++) song_lmv_cut(inst, t, srcRow, dstRow);   /* the song's links follow */
        rui_touch(inst);   /* row cut spans all tracks (copy + clear) — full re-sync */
        inst->state_dirty = 1;
        return 1;
    }

    if (!strcmp(key, "drum_clip_copy")) {
        /* drum_clip_copy "srcT srcC dstT dstC" — copy all 32 lanes; they play on the
         * destination TRACK's lane notes (lane notes are per track) */
        const char *p = val;
        int nums[4], i;
        for (i = 0; i < 4; i++) {
            while (*p == ' ') p++;
            nums[i] = 0;
            while (*p >= '0' && *p <= '9') nums[i] = nums[i]*10 + (*p++ - '0');
        }
        {
            int srcT = clamp_i(nums[0], 0, NUM_TRACKS-1);
            int srcC = clip_row_live(nums[1], song_hid_mask(&inst->song)) ? nums[1] : clamp_i(nums[1], 0, NUM_CLIPS-1);   /* a region's copy too */
            int dstT = clamp_i(nums[2], 0, NUM_TRACKS-1);
            int dstC = clamp_i(nums[3], 0, NUM_CLIPS-1);
            if (srcT == dstT && srcC == dstC) return 1;
            drum_clip_t *src = inst->tracks[srcT].drum_clips[srcC];
            drum_clip_t *dst = inst->tracks[dstT].drum_clips[dstC];
            {   /* a grown lane (notes or automation), either side: only with
                 * its room made (copy_prep), else refused */
                const cp_req_t rq = { CP_DCLIP, 0, (uint8_t)srcT, (uint8_t)srcC, (uint8_t)dstT, (uint8_t)dstC, {0} };
                if (!inst->cp.inside && !cp_ok(inst, &rq)) return 1;
            }
            dst = inst->tracks[dstT].drum_clips[dstC];        /* (a prep may have made it) */
            if (!src || !dst) return 1;
            int l;
            undo_begin_drum_clip(inst, dstT, dstC);
            clip_copy_program(&inst->tracks[dstT].clips[dstC], &inst->tracks[srcT].clips[srcC]);
            for (l = 0; l < DRUM_LANES; l++)
                drum_lane_copy_into(inst, dst, l, src, l, 1);
            /* The clip's automation goes with it, each lane with its cycle,
             * replacing whatever the destination had (it used to keep its OLD
             * lanes under the new notes). The pads' aftertouch too. A lane on
             * another track's module parameter the destination cannot play is
             * cleared by the UI afterwards (automationCarryFilter). */
            at_put(inst, &inst->tracks[dstT], dstC, at_r(&inst->tracks[srcT], srcC));
            pa_copy_clip(inst, srcT, srcC, dstT, dstC);
            if (dstC == (int)inst->tracks[dstT].active_clip)
                pfx_sync_from_clip(&inst->tracks[dstT]);
            rui_mark(inst, dstT, dstC);   /* only the destination clip changed */
            inst->state_dirty = 1;
        }
        return 1;
    }

    if (!strcmp(key, "drum_clip_cut")) {
        /* drum_clip_cut "srcT srcC dstT dstC" — copy all 32 lanes then clear src; one Undo puts both back */
        const char *p = val;
        int nums[4], i;
        for (i = 0; i < 4; i++) {
            while (*p == ' ') p++;
            nums[i] = 0;
            while (*p >= '0' && *p <= '9') nums[i] = nums[i]*10 + (*p++ - '0');
        }
        {
            int srcT = clamp_i(nums[0], 0, NUM_TRACKS-1);
            int srcC = clamp_i(nums[1], 0, NUM_CLIPS-1);
            int dstT = clamp_i(nums[2], 0, NUM_TRACKS-1);
            int dstC = clamp_i(nums[3], 0, NUM_CLIPS-1);
            if (srcT == dstT && srcC == dstC) return 1;
            seq8_track_t *srcTr = &inst->tracks[srcT];
            seq8_track_t *dstTr = &inst->tracks[dstT];
            drum_clip_t *src = srcTr->drum_clips[srcC];
            {   /* a grown lane (notes or automation), either side: only with
                 * its room made (copy_prep), else refused */
                const cp_req_t rq = { CP_DCLIP, 1, (uint8_t)srcT, (uint8_t)srcC, (uint8_t)dstT, (uint8_t)dstC };
                if (!cp_ok(inst, &rq)) return 1;
            }
            drum_clip_t *dst = dstTr->drum_clips[dstC];       /* (a prep may have made it) */
            if (!src || !dst) return 1;
            int l;
            undo_begin_drum_clip_pair(inst, srcT, srcC, dstT, dstC);
            clip_copy_program(&inst->tracks[dstT].clips[dstC], &inst->tracks[srcT].clips[srcC]);
            { clip_t *_sc = &inst->tracks[srcT].clips[srcC];   /* a cut moves it */
              _sc->program = _sc->bank_msb = _sc->bank_lsb = -1; }
            for (l = 0; l < DRUM_LANES; l++) {
                drum_lane_copy_into(inst, dst, l, src, l, 1);
                pfx_note_off_imm(inst, srcTr, srcTr->drum_lane_note[l]);
            }
            /* the source: every lane's clip and effects cleared, pitch kept
             * (a grown lane keeps its block, emptied: the Undo fits) */
            inst->lane_keep = 1;
            drum_clip_reset_to_grid(inst, src, TICKS_PER_STEP, SEQ_STEPS_DEFAULT);
            inst->lane_keep = 0;
            /* The automation MOVES with the notes: onto the destination, off the
             * emptied source (it used to stay there, playing on no notes). */
            at_put(inst, dstTr, dstC, at_r(srcTr, srcC));
            at_clear(srcTr, srcC);
            pa_move_clip(inst, srcT, srcC, dstT, dstC);
            if (dstC == (int)dstTr->active_clip)
                pfx_sync_from_clip(dstTr);
            if (srcC == (int)srcTr->active_clip)
                pfx_sync_from_clip(srcTr);
            if (srcT == dstT) song_lmv_cut(inst, srcT, srcC, dstC);   /* the song's links follow */
            /* Both dst (new content) and src (cleared) changed. */
            rui_mark(inst, dstT, dstC);
            rui_mark(inst, srcT, srcC);
            inst->state_dirty = 1;
        }
        return 1;
    }

    if (!strcmp(key, "row_clear")) {
        int rowIdx = clamp_i(my_atoi(val), 0, NUM_CLIPS-1);
        int t, i;
        {   /* a grown clip, lane or long automation lane in the row: only with
             * its Undo room made (copy_prep), else refused */
            const cp_req_t rq = { CP_CLEAR, 0, (uint8_t)rowIdx, 0, 0, 0 };
            if (!cp_ok(inst, &rq)) return 1;
        }
        undo_begin_row(inst, rowIdx);
        for (t = 0; t < NUM_TRACKS; t++) {
            seq8_track_t *tr = &inst->tracks[t];
            clip_t *cl = &tr->clips[rowIdx];
            undo_note_stopped(inst, t, rowIdx);
            for (i = 0; i < SEQ_STEPS; i++) {
                cl->steps[i] = 0;
                memset(cl->step_notes[i], 0, 8);
                cl->step_note_count[i] = 0;
                cl->step_vel[i]  = (uint8_t)SEQ_VEL;
                cl->step_gate[i] = (uint16_t)GATE_TICKS;
                memset(cl->note_tick_offset[i], 0, 8 * sizeof(int16_t));
            }
            if (cl->cap > SEQ_STEPS) clip_steps_reset(cl, SEQ_STEPS, cl->cap);   /* a grown clip: all of it (its block kept) */
            cl->active          = 0;
            cl->stretch_exp     = 0;
            cl->clock_shift_pos = 0;
            cl->nudge_pos       = 0;
            /* an Audio clip's length and resolution are its sample's: the
             * sample stays, only the sequence goes */
            if (tr->pad_mode != PAD_MODE_AUDIO) {
                cl->ticks_per_step  = TICKS_PER_STEP;
                cl->loop_start      = 0;
            }
            clip_pfx_params_init(&cl->pfx_params);
            cl->note_count = 0;
            memset(cl->notes, 0, (size_t)cl->note_cap * sizeof(note_t));
            cl->occ_dirty  = 1;
            if ((int)tr->active_clip == rowIdx) {
                silence_track_notes_v2(inst, tr);
                pfx_sync_from_clip(tr);
                tr->clip_playing      = 0;
                tr->will_relaunch     = 0;
                tr->queued_clip       = -1;
                tr->pending_page_stop = 0;
                tr->record_armed      = 0;
                tr->recording         = 0;
            } else if (tr->queued_clip == rowIdx) {
                tr->queued_clip = -1;
            }
        }
        /* Clear drum clips at rowIdx for all tracks */
        for (t = 0; t < NUM_TRACKS; t++) {
            seq8_track_t *tr = &inst->tracks[t];
            drum_clip_t *dc = tr->drum_clips[rowIdx];
            int l;
            if (!dc) continue;
            for (l = 0; l < DRUM_LANES; l++)
                pfx_note_off_imm(inst, tr, tr->drum_lane_note[l]);
            inst->lane_keep = 1;              /* (a grown lane keeps its block, emptied: the Undo fits) */
            drum_clip_clips_init(inst, dc);   /* clips cleared; effects and pitch kept */
            inst->lane_keep = 0;
        }
        /* Clears rowIdx across ALL NUM_TRACKS tracks unconditionally --
         * spans every track, so a full re-sync is simplest/correct here. */
        rui_touch(inst);
        inst->state_dirty = 1;
        return 1;
    }

    /* undo_checkpoint_clips "<t> <c> [<t> <c> ...]" - tN_cC_undo_checkpoint
     * over several tracks' clips: one undo step holding them all. A pair that
     * names no clip is skipped, a repeated one taken once. */
    if (!strcmp(key, "undo_checkpoint_clips")) {
        uint8_t ts[UNDO_MAX_CLIPS], cs[UNDO_MAX_CLIPS];
        int n = 0;
        const char *s = val ? val : "";
        while (*s && n < UNDO_MAX_CLIPS) {
            int v[2], k, dup = 0;
            for (k = 0; k < 2; k++) {
                while (*s == ' ') s++;
                if (*s < '0' || *s > '9') { s = ""; break; }
                v[k] = my_atoi(s);
                while (*s >= '0' && *s <= '9') s++;
            }
            if (k < 2) break;
            if (v[0] >= NUM_TRACKS || v[1] >= CLIP_SLOTS) continue;
            for (k = 0; k < n; k++) if (ts[k] == v[0] && cs[k] == v[1]) dup = 1;
            if (dup) continue;
            if (v[1] >= CLIP_HID0) hid_row_ensure(inst, v[1] - CLIP_HID0);
            ts[n] = (uint8_t)v[0]; cs[n++] = (uint8_t)v[1];
        }
        undo_begin_clips(inst, ts, cs, n);
        return 1;
    }

    if (!strcmp(key, "undo_restore")) {
        int i;
        if (inst->drum_undo_valid && !pa_undo_long_ok(inst, inst->dundo_pa_long, inst->dundo_pa_seq, &inst->drum_undo_track, &inst->drum_undo_clip, 1)) {
            inst->drum_undo_valid = 0;           /* a long lane changed since: refused whole */
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        if (inst->drum_undo_valid) {
            /* Drum recording undo */
            int t = (int)inst->drum_undo_track, c = (int)inst->drum_undo_clip;
            drum_clip_t *dc = inst->tracks[t].drum_clips[c];
            if (!dc) {   /* from the ring (never allocated here); empty, not taken */
                if (!drum_clip_ensure(inst, &inst->tracks[t], c)) return 1;
                dc = inst->tracks[t].drum_clips[c];
                drum_lanes_init(inst, dc);   /* every lane to its defaults */
            }
            /* a grown lane the image could not hold, or no longer fits: refused whole */
            if (!drum_image_ok(inst, 0, dc)) {
                inst->drum_undo_valid = 0;
                snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
                return 1;
            }
            /* Capture redo */
            drum_image_capture(inst, 1, dc);
            inst->dredo_pa_long = 0; inst->dredo_pa_seq = 0;
            pa_undo_capture(inst, inst->drum_redo_pa, &inst->drum_redo_pa_count,
                            &inst->drum_redo_pa_partial, t, c);
            inst->drum_redo_track = (uint8_t)t;
            inst->drum_redo_clip  = (uint8_t)c;
            inst->drum_redo_valid = 1;
            /* Restore */
            drum_image_restore(inst, 0, dc);
            pa_undo_restore(inst, inst->drum_undo_pa, inst->drum_undo_pa_count,
                            inst->drum_undo_pa_partial, t, c);
            if ((int)inst->tracks[t].active_clip == c)
                pfx_sync_from_clip(&inst->tracks[t]);
            inst->drum_redo_stopped = (uint8_t)(inst->drum_undo_stopped && clip_rearm(inst, t, c));
            inst->drum_undo_valid = 0;
            song_lmv_turn(inst, 0);               /* a cut's links back with it */
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "d %d %d", t, c);
            rui_touch(inst);
            return 1;
        }
        if (!inst->undo_valid) return 1;
        /* A grown clip in the step: Undo could not hold it — no half restore */
        if (undo_step_unrestorable(inst, inst->undo_bad, inst->undo_clips, inst->undo_clip_tracks,
                                   inst->undo_clip_indices, inst->undo_clip_count)
            || !pa_undo_long_ok(inst, inst->undo_pa_long, inst->undo_pa_seq, inst->undo_clip_tracks, inst->undo_clip_indices, inst->undo_clip_count)
            || (inst->undo_slc_t >= 0 && !shu_ok(inst, 0, inst->undo_slc_t))
            || !drum_rows_ok(inst, 0)) {
            inst->undo_valid = 0;
            if (inst->flat_state == 1) flat_drop(inst);
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        /* Flatten's: the track was converted again since — no half restore */
        if (inst->flat_state == 1 && !flat_ok(inst)) {
            inst->undo_valid = 0; flat_drop(inst);
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        inst->redo_clip_count = inst->undo_clip_count;
        memcpy(inst->redo_clip_tracks,  inst->undo_clip_tracks,  inst->undo_clip_count);
        memcpy(inst->redo_clip_indices, inst->undo_clip_indices, inst->undo_clip_count);
        inst->redo_bad = 0;                     /* the Redo step's snapshots, fresh */
        inst->redo_pa_long = 0; inst->redo_pa_seq = 0;
        for (i = 0; i < (int)inst->undo_clip_count; i++) {
            int t = (int)inst->undo_clip_tracks[i], c = (int)inst->undo_clip_indices[i];
            undo_snap(inst, &inst->redo_clips[i], &inst->tracks[t].clips[c]);
            pa_undo_capture(inst, inst->redo_pa[i], &inst->redo_pa_count[i],
                            &inst->redo_pa_partial[i], t, c);
            memcpy(&inst->redo_auto_at[i], at_r(&inst->tracks[t], c), sizeof(at_auto_t));
            au_undo_snap(inst, &inst->redo_au[i], &inst->redo_au_on[i], t, c);
        }
        inst->redo_slc_t = -1;
        if (inst->undo_slc_t >= 0) {
            au_slc_snap(inst, &inst->redo_slc, &inst->redo_slc_t, inst->undo_slc_t);
            if (!shu_snap(inst, 1, inst->undo_slc_t)) inst->redo_bad = 1;   /* (its region copies) */
        }
        inst->redo_valid = !inst->redo_bad;    /* a refused snapshot: no Redo */
        int _flat = inst->flat_state == 1;
        if (_flat) { flat_swap(inst); inst->flat_state = 2; }
        apply_clip_restore(inst, inst->undo_clips,
                           inst->undo_clip_tracks, inst->undo_clip_indices,
                           inst->undo_clip_count);
        pa_undo_restore_begin(inst, inst->undo_clip_tracks, inst->undo_clip_indices, inst->undo_clip_count,
                              pa_undo_any_partial(inst->undo_pa_partial, (int)inst->undo_clip_count));
        for (i = 0; i < (int)inst->undo_clip_count; i++) {
            int t = (int)inst->undo_clip_tracks[i], c = (int)inst->undo_clip_indices[i];
            /* ⚠ One clip too big to capture disables the automation restore for
             * the WHOLE operation — see pa_undo_restore's note. Restoring some
             * clips of a cut and not others destroys what it was protecting. */
            pa_undo_restore(inst, inst->undo_pa[i], inst->undo_pa_count[i],
                            (uint8_t)(inst->undo_pa_partial[i] ||
                                      pa_undo_any_partial(inst->undo_pa_partial,
                                                          (int)inst->undo_clip_count)), t, c);
            at_put(inst, &inst->tracks[t], c, &inst->undo_auto_at[i]);
            au_undo_restore(inst, &inst->undo_au[i], inst->undo_au_on[i], t, c);
            if ((int)inst->tracks[t].active_clip == c)
                memset(inst->tracks[t].at_last_sent, 0xFF, AT_MAX_LANES);
            inst->redo_stopped[i] = (uint8_t)(inst->undo_stopped[i] && clip_rearm(inst, t, c));
        }
        if (inst->undo_slc_t >= 0) {
            au_undo_restore(inst, &inst->undo_slc, 1, inst->undo_slc_t, AU_SLC);
            shu_restore(inst, 0, inst->undo_slc_t);
        }
        inst->undo_valid = 0;
        song_lmv_turn(inst, 0);                   /* a cut's links back with it */
        /* Also restore drum rows if snapshotted alongside melodic row undo */
        if (inst->drum_row_undo_valid) {
            int _s;
            /* Capture redo */
            for (_s = 0; _s < (int)inst->drum_row_undo_valid; _s++)
                drum_row_snap_tracks(inst, (int)inst->drum_row_undo_clips[_s], &inst->drum_row_redo_lanes[_s],
                                     inst->drum_row_undo_lanes[_s].only);
            memcpy(inst->drum_row_redo_clips, inst->drum_row_undo_clips, inst->drum_row_undo_valid);
            inst->drum_row_redo_valid = inst->drum_row_undo_valid;
            /* Restore */
            for (_s = 0; _s < (int)inst->drum_row_undo_valid; _s++)
                drum_row_restore(inst, (int)inst->drum_row_undo_clips[_s], &inst->drum_row_undo_lanes[_s]);
            inst->drum_row_undo_valid = 0;
        }
        {
            /* snprintf returns the INTENDED length — clamp _off or the size
             * argument underflows once the buffer fills (16-clip row ops). */
            const int _cap = (int)sizeof(inst->last_restore_info) - 1;
            int _i, _off = snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "m");
            for (_i = 0; _i < (int)inst->redo_clip_count && _off < _cap; _i++)
                _off += snprintf(inst->last_restore_info + _off, sizeof(inst->last_restore_info) - (size_t)_off,
                                 " %d %d", (int)inst->redo_clip_tracks[_i], (int)inst->redo_clip_indices[_i]);
            if (inst->drum_row_redo_valid) {
                int _s;
                for (_s = 0; _s < (int)inst->drum_row_redo_valid && _off < _cap; _s++)
                    _off += snprintf(inst->last_restore_info + _off, sizeof(inst->last_restore_info) - (size_t)_off,
                                     " DR %d", (int)inst->drum_row_redo_clips[_s]);
            }
        }
        /* Flatten's: the track changed type — the UI re-reads everything */
        if (_flat) {
            pfx_sync_from_clip(&inst->tracks[inst->flat_track]);
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "f %d", (int)inst->flat_track);
        }
        rui_touch(inst);
        return 1;
    }

    if (!strcmp(key, "redo_restore")) {
        int i;
        if (inst->drum_redo_valid && !pa_undo_long_ok(inst, inst->dredo_pa_long, inst->dredo_pa_seq, &inst->drum_redo_track, &inst->drum_redo_clip, 1)) {
            inst->drum_redo_valid = 0;
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        if (inst->drum_redo_valid) {
            /* Drum recording redo */
            int t = (int)inst->drum_redo_track, c = (int)inst->drum_redo_clip;
            drum_clip_t *dc = inst->tracks[t].drum_clips[c];
            if (!dc) {   /* from the ring (never allocated here); empty, not taken */
                if (!drum_clip_ensure(inst, &inst->tracks[t], c)) return 1;
                dc = inst->tracks[t].drum_clips[c];
                drum_lanes_init(inst, dc);   /* every lane to its defaults */
            }
            /* a grown lane the image could not hold, or no longer fits: refused whole */
            if (!drum_image_ok(inst, 1, dc)) {
                inst->drum_redo_valid = 0;
                snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
                return 1;
            }
            /* Capture new undo */
            drum_image_capture(inst, 0, dc);
            inst->dundo_pa_long = 0; inst->dundo_pa_seq = 0;
            pa_undo_capture(inst, inst->drum_undo_pa, &inst->drum_undo_pa_count,
                            &inst->drum_undo_pa_partial, t, c);
            inst->drum_undo_track = (uint8_t)t;
            inst->drum_undo_clip  = (uint8_t)c;
            inst->drum_undo_valid = 1;
            /* Restore redo */
            drum_image_restore(inst, 1, dc);
            pa_undo_restore(inst, inst->drum_redo_pa, inst->drum_redo_pa_count,
                            inst->drum_redo_pa_partial, t, c);
            if ((int)inst->tracks[t].active_clip == c)
                pfx_sync_from_clip(&inst->tracks[t]);
            inst->drum_undo_stopped = (uint8_t)(inst->drum_redo_stopped && clip_restop(inst, t, c));
            inst->drum_redo_valid = 0;
            song_lmv_turn(inst, 1);               /* ...and on again */
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "d %d %d", t, c);
            rui_touch(inst);
            return 1;
        }
        if (!inst->redo_valid) return 1;
        if (undo_step_unrestorable(inst, inst->redo_bad, inst->redo_clips, inst->redo_clip_tracks,
                                   inst->redo_clip_indices, inst->redo_clip_count)
            || !pa_undo_long_ok(inst, inst->redo_pa_long, inst->redo_pa_seq, inst->redo_clip_tracks, inst->redo_clip_indices, inst->redo_clip_count)
            || (inst->redo_slc_t >= 0 && !shu_ok(inst, 1, inst->redo_slc_t))
            || !drum_rows_ok(inst, 1)) {
            inst->redo_valid = 0;
            if (inst->flat_state == 2) flat_drop(inst);
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        if (inst->flat_state == 2 && !flat_ok(inst)) {
            inst->redo_valid = 0; flat_drop(inst);
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        inst->undo_clip_count = inst->redo_clip_count;
        memcpy(inst->undo_clip_tracks,  inst->redo_clip_tracks,  inst->redo_clip_count);
        memcpy(inst->undo_clip_indices, inst->redo_clip_indices, inst->redo_clip_count);
        inst->undo_bad = 0;                     /* the Undo step's snapshots, fresh */
        inst->undo_pa_long = 0; inst->undo_pa_seq = 0;
        for (i = 0; i < (int)inst->redo_clip_count; i++) {
            int t = (int)inst->redo_clip_tracks[i], c = (int)inst->redo_clip_indices[i];
            undo_snap(inst, &inst->undo_clips[i], &inst->tracks[t].clips[c]);
            pa_undo_capture(inst, inst->undo_pa[i], &inst->undo_pa_count[i],
                            &inst->undo_pa_partial[i], t, c);
            memcpy(&inst->undo_auto_at[i], at_r(&inst->tracks[t], c), sizeof(at_auto_t));
            au_undo_snap(inst, &inst->undo_au[i], &inst->undo_au_on[i], t, c);
        }
        inst->undo_slc_t = -1;
        if (inst->redo_slc_t >= 0) {
            au_slc_snap(inst, &inst->undo_slc, &inst->undo_slc_t, inst->redo_slc_t);
            if (!shu_snap(inst, 0, inst->redo_slc_t)) inst->undo_bad = 1;   /* (its region copies) */
        }
        inst->undo_valid = !inst->undo_bad;    /* a refused snapshot: no Undo */
        int _flat = inst->flat_state == 2;
        if (_flat) { flat_swap(inst); inst->flat_state = 1; }
        apply_clip_restore(inst, inst->redo_clips,
                           inst->redo_clip_tracks, inst->redo_clip_indices,
                           inst->redo_clip_count);
        pa_undo_restore_begin(inst, inst->redo_clip_tracks, inst->redo_clip_indices, inst->redo_clip_count,
                              pa_undo_any_partial(inst->redo_pa_partial, (int)inst->redo_clip_count));
        for (i = 0; i < (int)inst->redo_clip_count; i++) {
            int t = (int)inst->redo_clip_tracks[i], c = (int)inst->redo_clip_indices[i];
            pa_undo_restore(inst, inst->redo_pa[i], inst->redo_pa_count[i],
                            (uint8_t)(inst->redo_pa_partial[i] ||
                                      pa_undo_any_partial(inst->redo_pa_partial,
                                                          (int)inst->redo_clip_count)), t, c);
            at_put(inst, &inst->tracks[t], c, &inst->redo_auto_at[i]);
            au_undo_restore(inst, &inst->redo_au[i], inst->redo_au_on[i], t, c);
            if ((int)inst->tracks[t].active_clip == c)
                memset(inst->tracks[t].at_last_sent, 0xFF, AT_MAX_LANES);
            inst->undo_stopped[i] = (uint8_t)(inst->redo_stopped[i] && clip_restop(inst, t, c));
        }
        if (inst->redo_slc_t >= 0) {
            au_undo_restore(inst, &inst->redo_slc, 1, inst->redo_slc_t, AU_SLC);
            shu_restore(inst, 1, inst->redo_slc_t);
        }
        inst->redo_valid = 0;
        song_lmv_turn(inst, 1);                   /* ...and on again */
        /* Also restore drum rows if snapshotted alongside melodic row redo */
        if (inst->drum_row_redo_valid) {
            int _s;
            /* Capture new undo */
            for (_s = 0; _s < (int)inst->drum_row_redo_valid; _s++)
                drum_row_snap_tracks(inst, (int)inst->drum_row_redo_clips[_s], &inst->drum_row_undo_lanes[_s],
                                     inst->drum_row_redo_lanes[_s].only);
            memcpy(inst->drum_row_undo_clips, inst->drum_row_redo_clips, inst->drum_row_redo_valid);
            inst->drum_row_undo_valid = inst->drum_row_redo_valid;
            /* Restore */
            for (_s = 0; _s < (int)inst->drum_row_redo_valid; _s++)
                drum_row_restore(inst, (int)inst->drum_row_redo_clips[_s], &inst->drum_row_redo_lanes[_s]);
            inst->drum_row_redo_valid = 0;
        }
        {
            /* snprintf returns the INTENDED length — clamp _off or the size
             * argument underflows once the buffer fills (16-clip row ops). */
            const int _cap = (int)sizeof(inst->last_restore_info) - 1;
            int _i, _off = snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "m");
            for (_i = 0; _i < (int)inst->undo_clip_count && _off < _cap; _i++)
                _off += snprintf(inst->last_restore_info + _off, sizeof(inst->last_restore_info) - (size_t)_off,
                                 " %d %d", (int)inst->undo_clip_tracks[_i], (int)inst->undo_clip_indices[_i]);
            if (inst->drum_row_undo_valid) {
                int _s;
                for (_s = 0; _s < (int)inst->drum_row_undo_valid && _off < _cap; _s++)
                    _off += snprintf(inst->last_restore_info + _off, sizeof(inst->last_restore_info) - (size_t)_off,
                                     " DR %d", (int)inst->drum_row_undo_clips[_s]);
            }
        }
        /* Flatten's: the track changed type — the UI re-reads everything */
        if (_flat) {
            pfx_sync_from_clip(&inst->tracks[inst->flat_track]);
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "f %d", (int)inst->flat_track);
        }
        rui_touch(inst);
        return 1;
    }

    return 0;
}
