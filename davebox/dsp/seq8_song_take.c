/* seq8_song_take.c — the song's own take: a combined Audio region played as
 * the song plays it and recorded as one file (faster than real time where
 * the host can), then loaded as the region's own sample.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

/* ---- the song's own take: a combined Audio region as ONE file ----------
 *
 * (Josh, 2026-12-02: a region clip that points at several samples cannot be
 * edited as one clip — "yes" to rendering it; "Real time, with progress"
 * where the fast render cannot run.) A composite (song_comp) is played as the
 * song plays it and recorded, then loaded as the region's own sample at its
 * exact length; its parts' rows then go (song_parts_sync).
 *
 * song_take "T a b |path": track T over steps [a, b), the song looping that
 * span in place of its loop (or the editor's), no other track placed, the
 * track's slot before its effects (Pre: they stay on the track and go on
 * sounding), muted or not. Refusals as resample_clip's (resample_err); faster
 * than real time where the host can (rs_offline_try_ex: the copy runs this
 * same key), else as it plays — the UI reads the same states either way.
 *
 * "T a b warm tail src |path": Resample clip on a unique region's own copy
 * (resample_clip sends it) — any track with an instrument, refused when it is
 * muted, from `src` (RS_SRC_*), after a pass of the region with `warm` (what
 * rings past its end then sounds at the take's start), `tail` bars of
 * ring-out after it. */
#define SONG_TAKE_MAX_STEPS ((uint32_t)RS_EXPORT_CAP_BARS * 16u)
/* The resolution a clip exactly `span` steps long plays at (the finest that
 * holds it), 0 = none can. */
static uint16_t song_bake_tps(uint32_t span) {
    const uint32_t ticks = span * (uint32_t)TICKS_PER_STEP;
    for (int k = 0; k < 6; k++)
        if (TPS_VALUES[k] >= TICKS_PER_STEP && ticks % TPS_VALUES[k] == 0 && ticks / TPS_VALUES[k] <= SEQ_STEPS)
            return TPS_VALUES[k];
    return 0;
}
/* Has every sample track t plays over [a, b) loaded? A clip still loading, or
 * whose file failed, would render as silence. */
static int song_span_loaded(const seq8_instance_t *inst, int t, uint32_t a, uint32_t b) {
    const song_t *s = &inst->song;
    for (int i = 0; i < s->rg_n[t]; i++) {
        const song_rg_t *r = &s->rg[t][i];
        if (song_rg_end(s, t, i) <= a || song_st(s, t, i) >= b) continue;
        const au_clip_t *ca = song_comp(inst, t, r);
        int cs[AU_PARTS], n = 0;
        if (ca) for (int k = 0; k < ca->npart; k++) cs[n++] = CLIP_HID0 + ca->prow[k];
        else cs[n++] = SONG_RG_LINKED(r) ? SONG_RG_SLOT(r) : CLIP_HID0 + r->row;
        for (int k = 0; k < n; k++) {
            const au_clip_t *x = &inst->au_store[t][cs[k]];
            if (x->name[0] && x->state != 2) return 0;
        }
    }
    return 1;
}
static void song_take_launch(seq8_instance_t *inst, const char *val, int offline_ok) {
    song_t *s = &inst->song;
    int tr_i = -1, t, warm = 0, tail = 0, src = RS_SRC_PRE;
    unsigned a = 0, b = 0;
    const char *path = strchr(val, '|');
    midi_dest_t dst;
    const int clip = sscanf(val, "%d %u %u %d %d %d", &tr_i, &a, &b, &warm, &tail, &src) == 6;
    if (tr_i < 0 || tr_i >= NUM_TRACKS || b <= a || b - a > SONG_TAKE_MAX_STEPS || b > song_length(s)) {
        inst->resample_err = RS_ERR_ARGS; inst->resample_state = RS_FAILED; return;
    }
    if (rs_refuse(inst, 0, 1, tail, path)) return;
    if (s->run != SONG_OFF || s->uq.op || s->job_head != s->job_tail) {
        inst->resample_err = RS_ERR_BUSY; inst->resample_state = RS_FAILED; return;
    }
    if (clip) {
        if (!rs_clip_dest(inst, tr_i, &src, &dst)) return;
    } else {
        const play_fx_t *fx = &inst->tracks[tr_i].pfx;
        dst = midi_dest_resolve(fx->route, fx->slot, fx->midi_to);
        if (inst->tracks[tr_i].pad_mode != PAD_MODE_AUDIO || !dst.emit || dst.route != ROUTE_SCHWUNG
                || !g_ext->capture_start_src) {
            inst->resample_err = RS_ERR_ROUTE; inst->resample_state = RS_FAILED; return;
        }
    }
    /* (one to be loaded back into the region: a clip can be as long) */
    if (src == RS_SRC_PRE && inst->tracks[tr_i].pad_mode == PAD_MODE_AUDIO && !song_bake_tps(b - a)) { inst->resample_err = RS_ERR_SPAN; inst->resample_state = RS_FAILED; return; }
    /* (the host's copy loads its samples by hand before its first tick:
     * au_offline_pump; the live engine is the one that knows) */
    if (!inst->offline && inst->tracks[tr_i].pad_mode == PAD_MODE_AUDIO && !song_span_loaded(inst, tr_i, a, b)) { inst->resample_err = RS_ERR_LOADING; inst->resample_state = RS_FAILED; return; }
    const uint32_t ticks = (b - a) * (uint32_t)TICKS_PER_STEP;
    inst->resample_rt_why = dst.route == ROUTE_SCHWUNG ? RS_RT_NONE : RS_RT_MOVE;
    if (offline_ok && dst.route == ROUTE_SCHWUNG
        && rs_offline_try_ex(inst, rs_ticks_to_frames(inst, ticks + (uint32_t)tail * RS_BAR_TICKS), src, tr_i, dst.slot,
                             "song_take", val, path))
        return;
    rs_remember_armed(inst);
    rs_clip_source(inst, tr_i, src, &dst);
    for (t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].queued_clip       = -1;
        inst->tracks[t].will_relaunch     = 0;
        inst->tracks[t].pending_page_stop = 0;
    }
    inst->resample_hear   = (uint8_t)(tr_i + 1);
    inst->resample_tracks = (uint16_t)(1u << tr_i);
    /* the span loops (never the song's end, which would stop the transport
     * and cancel the take before its last block is captured) */
    if (!s->tk) { s->tk_aud = s->aud; s->tk_a = s->aud_a; s->tk_b = s->aud_b; }
    s->tk = 1;
    s->aud = 1; s->aud_a = a; s->aud_b = b;
    song_start_at(inst, a);
    s->off = (uint8_t)(((1u << NUM_TRACKS) - 1) & ~(1u << tr_i));
    rs_launch_ticks(inst, ticks, warm, tail, path);
}
/* The take's pass is over, before any track plays the tick: its track stops
 * here, whatever its place in the bar — what its copy rings past its end
 * handed on, as into a gap — and the song plays on with nothing in it. */
static void song_take_over(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    for (int t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        if (!((inst->resample_tracks >> t) & 1u) || ((s->off >> t) & 1u)) continue;
        song_tail_at_end(inst, t, s->aud_b);
        song_carry_hand_off(inst, tr);
        song_trk_halt(tr);
        song_take_tracks(inst, (uint8_t)(1u << t));
    }
}
/* The song steps [*a, *b) of the region that plays hidden row c of track t.
 * 0 = none does. */
static int song_copy_at(const seq8_instance_t *inst, int t, int c, uint32_t *a, uint32_t *b) {
    const song_t *s = &inst->song;
    *a = *b = 0;
    if (t < 0 || t >= SONG_TRACKS || c < CLIP_HID0 || c >= CLIP_SLOTS) return 0;
    const int i = song_rg_on_clip(s, t, c);
    if (i < 0) return 0;
    *a = song_st(s, t, i); *b = song_rg_end(s, t, i);
    return *b > *a;
}
/* At the transport's stop (after a take's clips come back): the loop the
 * take replaced is back. */
static void song_take_end(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (!s->tk) return;
    s->tk = 0;
    s->aud = s->tk_aud; s->aud_a = s->tk_a; s->aud_b = s->tk_b;
}

/* song_au_bake "T id span |path": track T's composite in region id — its span
 * `span` steps, played from its start (the take song_take made of it) —
 * becomes ONE clip: path (in the project's samples folder) as a Loop clip
 * exactly `span` steps long at the tempo it was taken at, its other settings
 * at their defaults. The file is loaded first; the composite (and its parts'
 * rows) goes only once it is in (song_bake_land), so a file that does not
 * load leaves the region as it was. A region with one clip of its own (Bake
 * clip and Resample clip In place, in the region clip editor) takes the file
 * the same way, as one clip undo step. Refused (nothing changes) unless that
 * region is still that composite, or that long, and the transport is
 * stopped. 1 = asked. */
static int song_au_bake(seq8_instance_t *inst, const char *val) {
    song_t *s = &inst->song;
    int t = -1, id = -1;
    unsigned span = 0;
    const char *path = strchr(val, '|');
    s->bk_on = 0;
    sscanf(val, "%d %d %u", &t, &id, &span);
    if (t < 0 || t >= NUM_TRACKS || id <= 0 || !span || !path || path[1] != '/') return 0;
    if (inst->playing || s->run != SONG_OFF || inst->tracks[t].pad_mode != PAD_MODE_AUDIO) return 0;
    int i = -1;
    for (int k = 0; k < s->rg_n[t]; k++) if (s->rg[t][k].id == id && !SONG_RG_LINKED(&s->rg[t][k])) i = k;
    if (i < 0) return 0;
    const song_rg_t *r = &s->rg[t][i];
    const au_clip_t *ca = song_comp(inst, t, r);
    if (r->off || (ca ? ca->pspan != span || song_ln(s, t, i) < span : song_ln(s, t, i) != span)) return 0;
    s->bk_comp = ca != NULL;
    const uint16_t tps = song_bake_tps(span);
    if (!tps) return 0;
    char dir[256];
    au_samples_dir(inst, dir, sizeof dir);
    if (!dir[0]) return 0;
    const int c = CLIP_HID0 + r->row;
    au_clip_t *ac = au_slot(inst, t, c);
    au_req_t q;
    memset(&q, 0, sizeof q);
    q.kind = AU_REQ_PICK;
    q.track = (uint8_t)t; q.clip = (uint8_t)c;
    q.keep = 1;                                    /* its length as set here, not the sample's in bars */
    {
        const double bpm = inst->tracks[t].pfx.cached_bpm > 0 ? inst->tracks[t].pfx.cached_bpm : 120.0;
        q.bpm10 = (uint16_t)(bpm * 10.0 + 0.5);
    }
    snprintf(q.path, sizeof q.path, "%s", path + 1);
    snprintf(q.dir, sizeof q.dir, "%s", dir);
    q.gen = ++ac->gen;
    if (!au_req_push(inst, &q)) return 0;
    s->bk_on = 1; s->bk_t = (uint8_t)t; s->bk_c = (uint8_t)c; s->bk_gen = q.gen;
    s->bk_tps = tps; s->bk_len = (uint16_t)(span * (uint32_t)TICKS_PER_STEP / tps);
    return 1;
}
/* The loader's answer for a bake (au_apply_results, before it applies it):
 * the file is in — the composite goes, the clip is the span's length, and the
 * result is applied to it as a pick (returns 1); or it did not load, or the
 * region is no longer the composite — nothing changes (returns 0, the result
 * dropped). */
static int song_bake_land(seq8_instance_t *inst, const au_res_t *r) {
    song_t *s = &inst->song;
    const int t = r->track, c = r->clip;
    au_clip_t *ac = au_slot(inst, t, c);
    s->bk_on = 0;
    s->bake_seq++;
    if (!r->smp || (ac->npart != 0) != (s->bk_comp != 0)) { s->bake_ok = 3; return 0; }
    const uint32_t gen = ac->gen;
    if (!s->bk_comp) {
        /* its clip as it was, one Undo step; then the clip starts over, as a
         * Session clip's does (its effects' lanes stay: the take is from
         * before them) */
        undo_begin_single(inst, t, c);
        silence_track_notes_v2(inst, &inst->tracks[t]);
        clip_init(&inst->tracks[t].clips[c]);
        at_clear(&inst->tracks[t], c);
        bkr_lanes_clear(inst, t, c);
    }
    /* the count first, released: the save worker reads it (acquire) before the parts */
    __atomic_store_n(&ac->npart, 0, __ATOMIC_RELEASE);
    au_clip_reset(inst, t, c);
    ac->gen = gen;                                 /* (the result is this gen's) */
    clip_t *cl = &inst->tracks[t].clips[c];
    inst->note_epoch_t[t]++;
    cl->loop_start = 0;
    cl->ticks_per_step = s->bk_tps;
    cl->length = s->bk_len;
    s->bake_ok = 2;
    song_changed(inst);                            /* its parts' rows go */
    return 1;
}
