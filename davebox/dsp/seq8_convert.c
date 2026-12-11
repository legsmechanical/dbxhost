/* seq8_convert.c — track-type conversion (melodic <-> drum <-> conduct),
 * preserving note content; includes the track_is_empty fast-path check.
 * #include'd verbatim into seq8.c's single translation unit at the original
 * block position. Not compiled standalone — relies on seq8.c's prior context. */
/* ------------------------------------------------------------------ */
/* Track-type conversion (melodic <-> drum) — preserves note content.   */
/* Whole-track: all NUM_CLIPS clips convert. pad_mode flips INSIDE so    */
/* the type change is atomic with the data move (single set_param).      */
/* ------------------------------------------------------------------ */

/* True if the track has no note data on either representation — used to skip the
 * per-clip rewrite on an empty conversion. note_count is a conservative proxy
 * (counts tombstoned slots too): only an all-zero track is treated as empty, so
 * a track with deleted-but-not-compacted notes still takes the full path. */
static int track_is_empty(seq8_instance_t *inst, seq8_track_t *tr) {
    int c, l;
    FOR_LIVE_CLIPS(inst, c)
        if (tr->clips[c].note_count > 0) return 0;
    FOR_LIVE_CLIPS(inst, c) {
        if (!tr->drum_clips[c]) continue;
        for (l = 0; l < DRUM_LANES; l++)
            if (dl_r(tr->drum_clips[c], l)->clip.note_count > 0) return 0;
    }
    return 1;
}


/* ---- memory a conversion needs, and its work spread over blocks ----------
 * A conversion holds every note wherever it lies in a clip, however long the
 * clip: a lane of a drum clip made from a grown melodic clip is grown as far,
 * and a melodic clip merged from grown lanes holds them all. None of that
 * memory is taken on the SPI thread: conv_ready asks the feeder for every
 * drum clip (the ring), every lane the notes go into (the lane pool) and
 * every grown block, and the conversion waits until all are in — asked ahead
 * (tN_convert_prep, the UI's way, polled with tN_convert_ready) or on its own
 * (conv_step). Memory a conversion empties goes back (clip_release_request,
 * lane_release); memory asked for a conversion that does not happen (refused,
 * cancelled, asked for another kind) goes back too (conv_release).
 *
 * The heavy kinds — melodic -> drum, drum -> melodic (and the Conductor) —
 * are WORK (conv_work): counting what each clip needs, then each clip
 * converted in phases (its lanes reset, its notes routed or merged, placed
 * on their steps) a slice at a time, CONV_BLOCK_WORK units a block (a note
 * or a step a unit) however long or many the clips. The set_param that asks
 * does the first block's worth (a small track converts there and then); the
 * rest runs from conv_step. The type flips at the end, when the last clip is
 * done. The transport is stopped (a conversion is refused while it runs:
 * -2); should it start meanwhile, the track is silent until the conversion
 * is done (note_mute), never heard half converted, and the song holds its
 * jobs (song_job_step), so no edit copies a half-converted clip.
 * tN_convert_ready: 1 ready / done, 0 waiting (counting, or for memory), 2
 * converting, -1 refused (the song's memory), -2 refused (playing). */
enum { CV_NONE = 0, CV_DRUM, CV_MELODIC, CV_CONDUCT, CV_AUDIO, CV_SLICER,
       CV_PADDRUM };   /* tN_pad_mode 1: a drum track whose clips keep their notes as they are */

/* Work a block does: a note routed, merged, placed or counted one unit, 4
 * steps reset one, 32 note slots cleared one (measured on a Mac at -O2: a
 * unit is about 10 ns, so a block's work is some 10-30 us there). */
#define CONV_BLOCK_WORK 1024
#define CONV_SMALL_CLIP (SEQ_STEPS / 4 + MAX_NOTES_PER_CLIP / 32)   /* a 256-step clip's reset */
/* The set_param asking for a conversion does up to two blocks' worth: a
 * track of 16 short clips converts there and then (each clip's reset alone
 * is CONV_SMALL_CLIP); more goes on from conv_step. */
#define CONV_ASK_WORK (2 * CONV_BLOCK_WORK)
#ifdef SEQ8_TESTING
static uint32_t g_conv_block_work_max;           /* the most work one block did */
static double g_conv_epi_us;                     /* the last conversion's flip (timing probes) */
#endif

/* Melodic -> drum: each pitch to the lane it goes into (-1 none), from the
 * TRACK's pitch counts (every clip's, summed: lane notes are per track, so
 * one map serves every clip): its DISTINCT pitches in ascending order; past
 * DRUM_LANES the most used (ascending p with a strict '>' keeps the lower
 * pitch on a tie, so a higher one is dropped first). The lanes used, as a
 * mask. */
static uint32_t conv_lane_plan(const uint32_t *pcount, int8_t *lane_of) {
    int p, distinct = 0, lane = 0;
    uint32_t used = 0;
    for (p = 0; p < 128; p++) { lane_of[p] = -1; if (pcount[p]) distinct++; }
    if (distinct <= DRUM_LANES) {
        for (p = 0; p < 128; p++) if (pcount[p]) { used |= 1u << lane; lane_of[p] = (int8_t)lane++; }
        return used;
    }
    uint8_t keep[128];
    int kept = 0;
    memset(keep, 0, sizeof keep);
    while (kept < DRUM_LANES) {
        int best = -1;
        uint32_t bestcnt = 0;
        for (p = 0; p < 128; p++)
            if (pcount[p] && !keep[p] && pcount[p] > bestcnt) { bestcnt = pcount[p]; best = p; }
        if (best < 0) break;
        keep[best] = 1; kept++;
    }
    for (p = 0; p < 128; p++) if (keep[p]) { used |= 1u << lane; lane_of[p] = (int8_t)lane++; }
    return used;
}

/* The steps (of `tps`) a melodic clip needs to hold `ticks` and `notes`
 * merged from drum lanes. */
static uint32_t conv_merge_steps(uint32_t ticks, uint32_t notes, uint32_t tps) {
    uint32_t cap = tps ? (ticks + tps - 1) / tps : 0;
    const uint32_t by_notes = (notes + MAX_NOTES_PER_CLIP - 1) / MAX_NOTES_PER_CLIP * SEQ_STEPS;
    if (by_notes > cap) cap = by_notes;
    cap = (cap + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
    return cap > CLIP_CAP_MAX ? CLIP_CAP_MAX : cap;
}

/* The lane pool has a spare (dl_w_pool takes it; nothing is allocated). */
static int conv_lane_spare(const seq8_instance_t *inst) {
    return inst->lane_free || inst->lane_ring_tail != __atomic_load_n(&inst->lane_ring_head, __ATOMIC_ACQUIRE);
}

/* Does converting track t to `kind` take work that grows with the clips?
 * melodic -> drum and drum -> melodic / the Conductor. */
static int conv_spread(const seq8_instance_t *inst, int t, int kind) {
    const uint8_t pm = inst->tracks[t].pad_mode;
    if (kind == CV_DRUM) return pm != PAD_MODE_DRUM && !pad_mode_sampled(pm);
    if (kind == CV_MELODIC || kind == CV_CONDUCT) return pm == PAD_MODE_DRUM;
    return 0;
}

/* The first live clip of track t's conversion at or after c (-1 none). */
static int conv_next_clip(const seq8_instance_t *inst, int c) {
    int k;
    FOR_LIVE_CLIPS(inst, k) if (k >= c) return k;
    return -1;
}

/* The lanes clip c's pitches go into under the track's lane map (tlo). */
static uint32_t conv_clip_lanes(const seq8_instance_t *inst, int t, int c) {
    uint32_t m = 0;
    for (int p = 0; p < 128; p++)
        if (((inst->cvw[t].pset[c][p >> 5] >> (p & 31)) & 1u) && inst->cvw[t].tlo[p] >= 0)
            m |= 1u << inst->cvw[t].tlo[p];
    return m;
}

/* A conversion asked anew: what each clip needs is counted again, and a
 * refusal is asked again. */
static void conv_session(seq8_instance_t *inst, int t) {
    inst->cv[t].rcnt = 0;
    inst->cv[t].rc = 0;
    inst->cv[t].rpos = 0;
    inst->cv[t].rfresh = 1;
}

/* Counting, a slice at a time: each clip's need (cvw[t].need[c]). 1 when
 * every clip is counted. */
static int conv_count(seq8_instance_t *inst, int t, int m2d, int32_t *w) {
    seq8_track_t *tr = &inst->tracks[t];
    while (!inst->cv[t].rcnt) {
        const int c = conv_next_clip(inst, inst->cv[t].rc);
        if (c < 0) {
            /* melodic -> drum: every clip counted, the track's one lane map,
             * and each clip's lanes under it */
            if (m2d) {
                int k;
                (void)conv_lane_plan(inst->cvw[t].tpc, inst->cvw[t].tlo);
                FOR_LIVE_CLIPS(inst, k) inst->cvw[t].need[k] = conv_clip_lanes(inst, t, k);
            }
            inst->cv[t].rcnt = 1;
            break;
        }
        if (*w <= 0) return 0;
        if (m2d) {
            const clip_t *src = &tr->clips[c];
            uint32_t *tpc = inst->cvw[t].tpc, *ps = inst->cvw[t].pset[c];
            if (!inst->cv[t].rpos) {
                if (c == conv_next_clip(inst, 0)) memset(tpc, 0, sizeof inst->cvw[t].tpc);   /* (the first clip: a fresh count) */
                memset(ps, 0, sizeof inst->cvw[t].pset[c]);
            }
            uint32_t i = inst->cv[t].rpos, end = src->note_count;
            if (end - i > (uint32_t)*w) end = i + (uint32_t)*w;
            for (; i < end; i++) {
                if (!src->notes[i].active) continue;
                const int p = src->notes[i].pitch & 0x7F;
                if (tpc[p] < 0xFFFFFFFFu) tpc[p]++;
                ps[p >> 5] |= 1u << (p & 31);
            }
            *w -= (int32_t)(end - inst->cv[t].rpos) + 1;
            inst->cv[t].rpos = end;
            if (end < src->note_count) return 0;
        } else {
            /* rpos: started (bit 31) | lane << 16 | note; racc_*: how far its
             * lanes reach, how many notes, the first lane's resolution */
            const drum_clip_t *dc = tr->drum_clips[c];
            if (!(inst->cv[t].rpos & 0x80000000u)) {
                inst->cv[t].racc_ticks = inst->cv[t].racc_notes = 0; inst->cv[t].rtps = 0;
                inst->cv[t].rpos = 0x80000000u;
            }
            int l = (int)((inst->cv[t].rpos >> 16) & 0x7FFF);
            uint32_t i = inst->cv[t].rpos & 0xFFFF;
            for (; dc && l < DRUM_LANES; l++, i = 0) {
                if (*w <= 0) { inst->cv[t].rpos = 0x80000000u | ((uint32_t)l << 16) | i; return 0; }
                const clip_t *lc = &dl_r(dc, l)->clip;
                if (!lc->note_count) continue;
                const uint32_t lt = lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP;
                if (!i) {
                    if (!inst->cv[t].rtps) inst->cv[t].rtps = (uint16_t)lt;
                    const uint32_t r = ((uint32_t)lc->loop_start + lc->length) * lt;
                    if (r > inst->cv[t].racc_ticks) inst->cv[t].racc_ticks = r;
                    inst->cv[t].racc_notes += lc->note_count;
                }
                uint32_t end = lc->note_count;
                if (end - i > (uint32_t)*w) end = i + (uint32_t)*w;
                *w -= (int32_t)(end - i) + 1;
                for (; i < end; i++)
                    if (lc->notes[i].active && lc->notes[i].tick + 1u > inst->cv[t].racc_ticks) inst->cv[t].racc_ticks = lc->notes[i].tick + 1u;
                if (i < lc->note_count) { inst->cv[t].rpos = 0x80000000u | ((uint32_t)l << 16) | i; return 0; }
            }
            inst->cvw[t].need[c] = dc ? conv_merge_steps(inst->cv[t].racc_ticks, inst->cv[t].racc_notes,
                                                         inst->cv[t].rtps ? inst->cv[t].rtps : TICKS_PER_STEP) : 0;
        }
        inst->cv[t].rc = (uint8_t)(c + 1);
        inst->cv[t].rpos = 0;
    }
    return 1;
}

static void pa_long_lanes(const seq8_instance_t *inst, int t, int c, uint32_t *n, uint32_t *most);
static int undo_slots_room(seq8_instance_t *inst, int ns, const uint32_t *need, const uint32_t *lane_n,
                           const uint32_t *lane_cap, int ask, int lslot);
/* Is track t's conversion to `kind` one that takes an undo step (the UI
 * sends "u" for each)? To Audio or a Slicer, or out of either. */
static int conv_undoable(const seq8_instance_t *inst, int t, int kind) {
    return kind == CV_AUDIO || kind == CV_SLICER || pad_mode_sampled(inst->tracks[t].pad_mode);
}
/* ...and is its step's room made: an Undo and a Redo block for each grown
 * clip and each lane past 512 points of the track (the step holds its 16
 * clips, clip c in slot c)? Asked of the feeder when `ask`. 1 yes (or none
 * needed: not undoable, or the song's hidden rows make it not undoable at
 * all), 0 not yet, -1 refused (the song's memory). */
static int conv_undo_room(seq8_instance_t *inst, int t, int kind, int ask) {
    uint32_t need[UNDO_MAX_CLIPS], lane_n[UNDO_MAX_CLIPS], lane_cap[UNDO_MAX_CLIPS];
    if (!conv_undoable(inst, t, kind) || song_hid_mask(&inst->song)) return 1;
    for (int c = 0; c < NUM_CLIPS && c < UNDO_MAX_CLIPS; c++) {
        const clip_t *cl = &inst->tracks[t].clips[c];
        need[c] = cl->ext ? cl->cap : 0;
        pa_long_lanes(inst, t, c, &lane_n[c], &lane_cap[c]);
    }
    return undo_slots_room(inst, NUM_CLIPS < UNDO_MAX_CLIPS ? NUM_CLIPS : UNDO_MAX_CLIPS,
                           need, lane_n, lane_cap, ask, -1);
}
/* Does a conversion still waiting to run hold Undo room it asked for (so it
 * is not let go meanwhile: cp_step)? */
static int conv_holds_undo_room(const seq8_instance_t *inst) {
    for (int t = 0; t < NUM_TRACKS; t++)
        if (inst->cv[t].kind && !inst->cv[t].run && conv_undoable(inst, t, inst->cv[t].kind)) return 1;
    return 0;
}
/* Is the memory converting track t to `kind` needs in? 1 yes, 0 not yet
 * (what is missing asked for when `ask`; what each clip needs still being
 * counted, `*w` work at most), -1 refused (the song's memory; asked anew —
 * conv_session — a refusal is asked again).
 *   -> drum (from melodic, a Conductor, or Audio / a Slicer): a drum clip for
 *      every clip, from the ring; from notes, every lane a clip's notes go
 *      into owned (from the lane pool), and grown as far as a grown clip.
 *   drum -> melodic (and the Conductor): every clip as far as its lanes reach.
 *   drum -> Audio / a Slicer: the spare drum clips its Undo swaps in.
 *   an undoable one (to or out of Audio / a Slicer): its step's room
 *      (conv_undo_room).
 * Everything else needs none. */
static int conv_ready(seq8_instance_t *inst, int t, int kind, int ask, int32_t *w) {
    seq8_track_t *tr = &inst->tracks[t];
    int c, res = 1;
    {
        const int u = conv_undo_room(inst, t, kind, ask);
        if (u < 0) return -1;
        if (!u) res = 0;
    }
    if ((kind == CV_AUDIO || kind == CV_SLICER) && tr->pad_mode == PAD_MODE_DRUM) {
        for (c = 0; c < NUM_CLIPS; c++) {
            if (inst->flat_drum[c]) continue;
            if (!ask || !(inst->flat_drum[c] = dc_ring_take(inst))) return 0;
        }
    }
    if ((kind == CV_DRUM || kind == CV_PADDRUM) && tr->pad_mode != PAD_MODE_DRUM) {
        if (ask) { if (!drum_clips_take(inst, tr)) return 0; }
        else FOR_LIVE_CLIPS(inst, c) if (!tr->drum_clips[c]) return 0;
    }
    if (kind == CV_PADDRUM || !conv_spread(inst, t, kind)) return res;
    const int m2d = kind == CV_DRUM;
    if (!conv_count(inst, t, m2d, w)) return 0;
    const int fresh = inst->cv[t].rfresh;
    FOR_LIVE_CLIPS(inst, c) {
        const uint32_t need = inst->cvw[t].need[c];
        if (!need) continue;
        if (m2d) {
            const clip_t *src = &tr->clips[c];
            drum_clip_t *dc = tr->drum_clips[c];
            if (!dc) { res = 0; continue; }
            for (int l = 0; l < DRUM_LANES; l++) {
                if (!((need >> l) & 1u)) continue;
                if (!dl_owned(dc, l)) {
                    /* owned now, from the pool (never allocated here); a lane
                     * taken is a lane's worth of copying: work, so a pass
                     * takes no more than a block's worth */
                    if (!ask || *w <= 0 || !conv_lane_spare(inst) || !dl_w_pool(inst, dc, l)) { res = 0; continue; }
                    *w -= CONV_SMALL_CLIP;
                }
                if (!src->ext) continue;                     /* a 256-step clip's lanes hold it as they are */
                drum_lane_t *dl = dc->lane_p[l];
                if (dl->clip.ext && dl->clip.cap >= src->cap) continue;
                if (dl->cb_refused && !fresh) return -1;
                res = 0;
                if (ask && (!dl->cb_pending || dl->cb_refused)) (void)lane_grow_request(inst, t, c, l, src->cap);
            }
        } else {
            if (need <= tr->clips[c].cap) continue;
            if (inst->cb_refused[t][c] && !fresh) return -1;
            res = 0;
            if (ask && (!inst->cb_pending[t][c] || inst->cb_refused[t][c])) (void)clip_grow_request(inst, t, c, need);
        }
    }
    if (ask) inst->cv[t].rfresh = 0;
    return res;
}

/* What conv_ready took for a conversion that is not happening goes back: a
 * track not (yet) drum, its drum clips' lanes and their grown blocks (its
 * drum clips hold nothing: the lanes back to the pool, lane_unown); a drum
 * track, its empty melodic clips' grown blocks. The drum clips themselves
 * stay with the track (containers, cleared and kept: drum_clips_reset). */
static void conv_release(seq8_instance_t *inst, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    int c;
    if (tr->pad_mode != PAD_MODE_DRUM) {
        FOR_LIVE_CLIPS(inst, c) {
            drum_clip_t *dc = tr->drum_clips[c];
            if (!dc) continue;
            for (int l = 0; l < DRUM_LANES; l++) lane_unown(inst, dc, l);
        }
    } else {
        FOR_LIVE_CLIPS(inst, c)
            if (!tr->clips[c].note_count && (tr->clips[c].ext || inst->cb_pending[t][c])) clip_release_request(inst, t, c);
    }
}
/* Track t's conversion state cleared: nothing asked, waiting or running. */
static void conv_forget(seq8_instance_t *inst, int t) {
    inst->cv[t].kind = 0;
    inst->cv[t].defer = 0;
    inst->cv[t].run = 0;
    inst->cv[t].below = 0;
    inst->cv[t].phase = 0;
    inst->cv[t].state = 1;
    conv_session(inst, t);
}

/* "drum" / "melodic" / "conduct" / "audio" / "slicer" -> CV_*, else CV_NONE */
static int conv_kind(const char *v) {
    static const char *const NAME[] = { "", "drum", "melodic", "conduct", "audio", "slicer" };
    for (int k = 1; k < 6; k++) if (v && !strcmp(v, NAME[k])) return k;
    return CV_NONE;
}
static void set_param(void *instance, const char *key, const char *val);

/* A clip slice by slice back to a fresh clip (clip_init), `cl->cap` steps
 * and every note slot cleared; *pos carries on from where the last block
 * stopped. 1 when done (the clip then a fresh one: the caller sets the rest). */
static int conv_clip_reset(clip_t *cl, uint32_t *pos, int32_t *w) {
    const uint32_t cap = cl->cap, nslots = cl->note_cap;
    if (!*pos) { cl->note_count = 0; clip_bind(cl); }          /* nothing to walk while it is cleared */
    while (*w > 0 && *pos < cap) {
        uint32_t n = cap - *pos;
        if (n > (uint32_t)*w * 4u) n = (uint32_t)*w * 4u;
        clip_steps_reset(cl, *pos, *pos + n);
        *pos += n; *w -= (int32_t)((n + 3) / 4);
    }
    while (*w > 0 && *pos < cap + nslots) {
        uint32_t i = *pos - cap, n = nslots - i;
        if (n > (uint32_t)*w * 32u) n = (uint32_t)*w * 32u;
        memset(cl->notes + i, 0, (size_t)n * sizeof(note_t));
        *pos += n; *w -= (int32_t)((n + 31) / 32);
    }
    if (*pos < cap + nslots) return 0;
    clip_init_fields(cl);
    return 1;
}

/* Melodic -> drum, clip c of track t, a phase at a time (cv[t].phase; pos,
 * lane: where in it). 1 when the clip is done, 0 when the block's work is
 * spent or it waits for memory (a lane from the pool, a lane's growth). Each
 * pitch goes to the lane the TRACK's map gives it (cvw[t].tlo, planned over
 * every clip: conv_count), its notes keeping tick, velocity and gate; a chord
 * becomes lanes firing together; past DRUM_LANES pitches (over the whole
 * track) the least used go. The melodic clip is cleared afterwards (its notes
 * are saved whatever the track's type). */
enum { CP_COUNT = 0, CP_LANES, CP_ROUTE, CP_PLACE, CP_LAST };
static int conv_m2d_work(seq8_instance_t *inst, int t, int c, int32_t *w) {
    seq8_track_t *tr = &inst->tracks[t];
    clip_t *src = &tr->clips[c];
    drum_clip_t *dc = tr->drum_clips[c];
    uint16_t *pc = inst->cvw[t].pcount;
    int8_t *lo = inst->cvw[t].lane_of;
    if (!dc) return 1;                       /* (never: conv_ready waited for every one) */
    switch (inst->cv[t].phase) {
    case CP_COUNT:
        if (!inst->cv[t].pos) memset(pc, 0, sizeof inst->cvw[t].pcount);
        {
            uint32_t i = inst->cv[t].pos, end = src->note_count;
            if (end - i > (uint32_t)*w) end = i + (uint32_t)*w;
            for (; i < end; i++) if (src->notes[i].active && pc[src->notes[i].pitch & 0x7F] < 0xFFFF) pc[src->notes[i].pitch & 0x7F]++;
            *w -= (int32_t)(end - inst->cv[t].pos) + 1;
            inst->cv[t].pos = end;
            if (end < src->note_count) return 0;
        }
        {   /* this clip's pitches through the track's map (a working copy:
                 * a lane refused below drops its notes from this clip only) */
            uint32_t m = 0;
            for (int p = 0; p < 128; p++) {
                lo[p] = pc[p] ? inst->cvw[t].tlo[p] : -1;
                if (lo[p] >= 0) m |= 1u << lo[p];
            }
            inst->cv[t].umask = m;
        }
        inst->cv[t].phase = CP_LANES; inst->cv[t].lane = 0; inst->cv[t].pos = 0;
        /* fall through */
    case CP_LANES:
        /* each lane: one this clip uses owned (from the pool) and grown as
         * far as the clip; every owned lane cleared to its defaults (a lane
         * not used, or grown short, let go of its block first) */
        while (inst->cv[t].lane < DRUM_LANES) {
            const int l = inst->cv[t].lane;
            const int used = (int)((inst->cv[t].umask >> l) & 1u);
            if (*w <= 0) return 0;
            if (!dl_owned(dc, l) && !used) { inst->cv[t].lane++; continue; }
            drum_lane_t *dl = used ? dl_w_pool(inst, dc, l) : dc->lane_p[l];
            if (!dl) return 0;               /* a lane from the pool next block */
            if (!inst->cv[t].pos) {
                if (used && src->ext && !(dl->clip.ext && dl->clip.cap >= src->cap)) {
                    if (dl->cb_refused) {    /* the song's memory: these notes go */
                        for (int p = 0; p < 128; p++) if (lo[p] == l) lo[p] = -1;
                        inst->cv[t].umask &= ~(1u << l);
                        continue;
                    }
                    if (!dl->cb_pending) (void)lane_grow_request(inst, t, c, l, src->cap);
                    return 0;                /* grown, then */
                }
                if (!used || !(dl->clip.ext && dl->clip.cap >= src->cap)) lane_release(inst, dl);
            }
            if (!conv_clip_reset(&dl->clip, &inst->cv[t].pos, w)) return 0;
            drum_pfx_params_init(&dl->pfx_params);
            if (used) {
                dl->clip.length         = src->length;
                dl->clip.ticks_per_step = src->ticks_per_step;
                dl->clip.loop_start     = src->loop_start;
            }
            inst->cv[t].lane++; inst->cv[t].pos = 0;
        }
        dc->empty_loop_cycle = 0;
        inst->cv[t].phase = CP_ROUTE; inst->cv[t].pos = 0;
        /* fall through */
    case CP_ROUTE: {
        uint32_t i = inst->cv[t].pos, end = src->note_count;
        if (*w <= 0) return 0;
        if (end - i > (uint32_t)*w) end = i + (uint32_t)*w;
        for (; i < end; i++) {
            const note_t *n = &src->notes[i];
            if (!n->active) continue;
            const int lane = lo[n->pitch & 0x7F];
            if (lane < 0) continue;
            drum_lane_t *nl = dl_rt(dc, lane);
            /* (a lane holds its clip's length once ready; a note past what it
             * holds is never written past its grid) */
            if (nl && n->tick < (uint32_t)nl->clip.cap * nl->clip.ticks_per_step)
                clip_insert_note(&nl->clip, n->tick, n->gate, n->pitch, n->vel);
        }
        *w -= (int32_t)(end - inst->cv[t].pos) + 1;
        inst->cv[t].pos = end;
        if (end < src->note_count) return 0;
        inst->cv[t].phase = CP_PLACE; inst->cv[t].lane = 0; inst->cv[t].pos = 0;
    }   /* fall through */
    case CP_PLACE:
        while (inst->cv[t].lane < DRUM_LANES) {
            drum_lane_t *bl = dl_rt(dc, inst->cv[t].lane);
            if (*w <= 0) return 0;
            if (bl && bl->clip.note_count) {
                uint32_t i = inst->cv[t].pos, end = bl->clip.note_count;
                if (end - i > (uint32_t)*w) end = i + (uint32_t)*w;
                clip_place_notes(&bl->clip, i, end);
                *w -= (int32_t)(end - i) + 1;
                inst->cv[t].pos = end;
                if (end < bl->clip.note_count) return 0;
            }
            inst->cv[t].lane++; inst->cv[t].pos = 0;
        }
        inst->cv[t].phase = CP_LAST;
        /* fall through */
    case CP_LAST:
        /* the melodic clip: its block let go first (back on its 256-step grid) */
        if (src->ext) clip_release_request(inst, t, c);
        clip_init(src);
        *w -= CONV_SMALL_CLIP;
        return 1;
    }
    return 1;
}

/* Drum -> melodic, clip c of track t, a phase at a time: every lane's notes
 * merged into the melodic clip, each keeping its pitch (the lane's note
 * unless retuned), tick, velocity and gate; lanes firing together become a
 * chord. Length, resolution and loop start from the first lane with notes.
 * The clip holds every note (conv_ready grew it). The lanes are cleared
 * afterwards. A slot with no drum clip (a song row this track never had a
 * region on) is skipped. */
enum { CQ_DST = 0, CQ_MERGE, CQ_PLACE, CQ_LANES };
static int conv_d2m_work(seq8_instance_t *inst, int t, int c, int32_t *w) {
    seq8_track_t *tr = &inst->tracks[t];
    drum_clip_t *dc = tr->drum_clips[c];
    clip_t *dst = &tr->clips[c];
    if (!dc) return 1;
    switch (inst->cv[t].phase) {
    case CQ_DST:
        if (*w <= 0) return 0;
        if (!conv_clip_reset(dst, &inst->cv[t].pos, w)) return 0;
        for (int l = 0; l < DRUM_LANES; l++) {
            const clip_t *lc = &dl_r(dc, l)->clip;
            if (!lc->note_count) continue;
            dst->length = lc->length; dst->ticks_per_step = lc->ticks_per_step; dst->loop_start = lc->loop_start;
            break;
        }
        inst->cv[t].phase = CQ_MERGE; inst->cv[t].lane = 0; inst->cv[t].pos = 0;
        /* fall through */
    case CQ_MERGE:
        /* ascending lane, stored order: a deterministic drop if it fills */
        while (inst->cv[t].lane < DRUM_LANES) {
            const clip_t *lc = &dl_r(dc, inst->cv[t].lane)->clip;
            if (*w <= 0) return 0;
            uint32_t i = inst->cv[t].pos, end = lc->note_count;
            if (end - i > (uint32_t)*w) end = i + (uint32_t)*w;
            int full = 0;
            for (; i < end; i++) {
                const note_t *n = &lc->notes[i];
                if (!n->active) continue;
                if (n->tick >= (uint32_t)dst->cap * dst->ticks_per_step) continue;   /* (conv_ready grew it to hold them) */
                if (clip_insert_note(dst, n->tick, n->gate, n->pitch, n->vel) < 0) { full = 1; break; }
            }
            *w -= (int32_t)(i - inst->cv[t].pos) + 1;
            if (full) { inst->cv[t].lane = DRUM_LANES; break; }
            inst->cv[t].pos = i;
            if (i < lc->note_count) return 0;
            inst->cv[t].lane++; inst->cv[t].pos = 0;
        }
        inst->cv[t].phase = CQ_PLACE; inst->cv[t].pos = 0;
        /* fall through */
    case CQ_PLACE: {
        if (*w <= 0) return 0;
        uint32_t i = inst->cv[t].pos, end = dst->note_count;
        if (end - i > (uint32_t)*w) end = i + (uint32_t)*w;
        clip_place_notes(dst, i, end);
        *w -= (int32_t)(end - i) + 1;
        inst->cv[t].pos = end;
        if (end < dst->note_count) return 0;
        inst->cv[t].phase = CQ_LANES; inst->cv[t].lane = 0;
    }   /* fall through */
    case CQ_LANES:
        /* each lane back to the pool (lane_unown: its block let go, the
         * shared empty lane in its place), so the track leaving drum has
         * none left to clear */
        while (inst->cv[t].lane < DRUM_LANES) {
            const int l = inst->cv[t].lane;
            if (*w <= 0) return 0;
            if (dl_owned(dc, l)) {
                /* a grown lane leaving its block copies its first 256 steps back */
                *w -= dc->lane_p[l]->clip.ext ? 2 * CONV_SMALL_CLIP : CONV_SMALL_CLIP / 4;
                lane_unown(inst, dc, l);
            }
            inst->cv[t].lane++;
        }
        dc->empty_loop_cycle = 0;
        return 1;
    }
    return 1;
}

/* Track t's conversion: the clips from cv[t].below on, `*w` work at most.
 * 1 when every clip is done. */
static int conv_run_clips(seq8_instance_t *inst, int t, int32_t *w) {
    /* melodic -> drum: the track's lane map, counted afresh as the run
     * starts (conv_advance), before any clip is converted */
    if (inst->cv[t].kind == CV_DRUM && !inst->cv[t].rcnt && !conv_count(inst, t, 1, w)) return 0;
    for (;;) {
        const int c = conv_next_clip(inst, inst->cv[t].below);
        if (c < 0) return 1;
        if (*w <= 0) return 0;
        inst->cv[t].below = (uint8_t)c;
        const int done = inst->cv[t].kind == CV_DRUM ? conv_m2d_work(inst, t, c, w) : conv_d2m_work(inst, t, c, w);
        if (!done) return 0;
        inst->cv[t].below = (uint8_t)(c + 1);
        inst->cv[t].phase = 0; inst->cv[t].pos = 0; inst->cv[t].lane = 0;
    }
}

/* Track t's conversion as far as `*w` work takes it: waiting for what it
 * needs (counted, asked for), then — once asked to convert (defer) — taken:
 * a heavy kind clip by clip, then its type and the rest through its key
 * (cv_run); a light one at once through its key. tN_convert_ready says where
 * it stands. */
static void conv_advance(seq8_instance_t *inst, int t, int32_t *w) {
    static const char *const NAME[] = { "", "drum", "melodic", "conduct", "audio", "slicer" };
    seq8_track_t *tr = &inst->tracks[t];
    if (!inst->cv[t].run) {
        if (!inst->cv[t].kind || inst->cv[t].state != 0) return;   /* (ready, refused or done) */
        const int r = conv_ready(inst, t, inst->cv[t].kind, 1, w);
        inst->cv[t].state = (int8_t)r;
        if (r < 0) { inst->cv[t].defer = 0; conv_release(inst, t); return; }   /* refused: said by tN_convert_ready */
        if (r == 0 || !inst->cv[t].defer) return;
        if (inst->playing) { inst->cv[t].defer = 0; inst->cv[t].state = -2; conv_release(inst, t); return; }
        song_track_converting(inst, t);          /* taken now: a unique copy being built for it ends */
        inst->cv[t].defer = 0;
        if (inst->cv[t].kind == CV_PADDRUM || !conv_spread(inst, t, inst->cv[t].kind)) {
            char key[40];
            if (inst->cv[t].kind == CV_PADDRUM) snprintf(key, sizeof key, "t%d_pad_mode", t);
            else snprintf(key, sizeof key, "t%d_convert_to_%s", t, NAME[inst->cv[t].kind]);
            inst->cv_run = 1;
            set_param(inst, key, inst->cv[t].val);
            inst->cv_run = 0;
            conv_forget(inst, t);
            return;
        }
        tr->recording = 0;                       /* nothing writes into a clip mid-rewrite */
        tr->record_armed = 0;
        tr->recording_pending_page = 0;
        silence_track_notes_v2(inst, tr);
        inst->cv[t].run = 1;
        inst->cv[t].below = 0; inst->cv[t].phase = 0; inst->cv[t].pos = 0; inst->cv[t].lane = 0;
        /* (melodic -> drum: the lane map counted again over the clips as they
         * are now, an edit since the prep counted included: conv_run_clips) */
        if (inst->cv[t].kind == CV_DRUM) { inst->cv[t].rcnt = 0; inst->cv[t].rc = 0; inst->cv[t].rpos = 0; }
        inst->cv[t].state = 2;
    }
    if (!conv_run_clips(inst, t, w)) return;
    /* every clip done: the type, and what follows it, through the key */
    char key[40];
    snprintf(key, sizeof key, "t%d_convert_to_%s", t, NAME[inst->cv[t].kind]);
    inst->cv[t].below = (uint8_t)CLIP_SLOTS;
#ifdef SEQ8_TESTING
    struct timespec e0, e1; clock_gettime(CLOCK_MONOTONIC, &e0);
#endif
    inst->cv_run = 1;
    set_param(inst, key, inst->cv[t].val);
    inst->cv_run = 0;
#ifdef SEQ8_TESTING
    clock_gettime(CLOCK_MONOTONIC, &e1);
    g_conv_epi_us = (e1.tv_sec - e0.tv_sec) * 1e6 + (e1.tv_nsec - e0.tv_nsec) / 1e3;
#endif
    conv_forget(inst, t);
}

/* Once a block: every track's conversion, CONV_BLOCK_WORK work in all. */
#ifdef SEQ8_TESTING
static double g_conv_step_us_max;                /* the longest conv_step (timing probes) */
#endif
static void conv_step(seq8_instance_t *inst) {
    int32_t w = CONV_BLOCK_WORK;
#ifdef SEQ8_TESTING
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
#endif
    for (int t = 0; t < NUM_TRACKS; t++) conv_advance(inst, t, &w);
#ifdef SEQ8_TESTING
    clock_gettime(CLOCK_MONOTONIC, &t1);
    {
        const double us = (t1.tv_sec - t0.tv_sec) * 1e6 + (t1.tv_nsec - t0.tv_nsec) / 1e3;
        if (us > g_conv_step_us_max) g_conv_step_us_max = us;
    }
    if ((uint32_t)(CONV_BLOCK_WORK - w) > g_conv_block_work_max) g_conv_block_work_max = (uint32_t)(CONV_BLOCK_WORK - w);
#endif
}

/* The whole of clip c's conversion at once (a direct call, not through the
 * conversion's own run: none of the callers reach it with content today). */
static void conv_clip_whole(seq8_instance_t *inst, int t, int c, int m2d) {
    int32_t w = INT32_MAX / 2;
    inst->cv[t].phase = 0; inst->cv[t].pos = 0; inst->cv[t].lane = 0;
    for (int guard = 0; guard < 64; guard++)
        if (m2d ? conv_m2d_work(inst, t, c, &w) : conv_d2m_work(inst, t, c, &w)) break;
    inst->cv[t].phase = 0; inst->cv[t].pos = 0; inst->cv[t].lane = 0;
}

/* Melodic -> Drum, the track (the clips themselves: conv_m2d_work; those
 * below cv[t].below already converted by the run). */
static void convert_track_melodic_to_drum(seq8_instance_t *inst, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    int c, l;

    /* Force-disarm recording so nothing writes into a clip mid-rewrite. */
    tr->recording = 0;
    tr->record_armed = 0;
    tr->recording_pending_page = 0;

    /* Its drum clips: taken from the ring before it runs (conv_ready said
     * every clip has one; a clip without one is skipped, never allocated
     * here on the audio thread). */
    (void)drum_clips_take(inst, tr);

    /* Empty track: skip the per-clip rewrite (nothing to translate or clear),
     * and its lanes play the default notes. Else the track's ONE lane map
     * (counted by the run, or here when called on its own) gives each lane
     * its note: lane notes are per track. */
    drum_lane_notes_default(tr);
    if (!track_is_empty(inst, tr)) {
        if (inst->cv[t].kind != CV_DRUM || !inst->cv[t].rcnt) {
            int32_t cw = INT32_MAX / 2;
            inst->cv[t].rcnt = 0; inst->cv[t].rc = 0; inst->cv[t].rpos = 0;
            (void)conv_count(inst, t, 1, &cw);
        }
        for (int p = 0; p < 128; p++)
            if (inst->cvw[t].tlo[p] >= 0) tr->drum_lane_note[inst->cvw[t].tlo[p]] = (uint8_t)p;
        FOR_LIVE_CLIPS(inst, c) if (c >= inst->cv[t].below) conv_clip_whole(inst, t, c, 1);
    }

    /* The melodic clips' AFTERTOUCH automation goes with their notes: the
     * render path evaluates clip_at_auto on drum tracks too, so it would play
     * pressure curves for notes that no longer exist. */
    FOR_LIVE_CLIPS(inst, c) at_clear(tr, c);

    tr->pad_mode = PAD_MODE_DRUM;

    /* Reset playheads for the now-drum track. */
    tr->current_step = 0;
    tr->tick_in_step = 0;
    for (l = 0; l < DRUM_LANES && tr->drum_clips[tr->active_clip]; l++) {
        const clip_t *_dlc = &dl_r(tr->drum_clips[tr->active_clip], l)->clip;
        drum_lane_t *_dlw = dl_rt(tr->drum_clips[tr->active_clip], l);
        tr->drum_current_step[l] = initial_clip_step(_dlc->loop_start, _dlc->length, _dlc->playback_dir);
        if (_dlw) _dlw->clip.pp_dir_state = initial_pp_dir(_dlc->playback_dir);   /* unowned: already +1 */
        tr->drum_tick_in_step[l] = 0;
    }

    silence_track_notes_v2(inst, tr);
    pfx_sync_from_clip(tr);   /* drum branch: reapply per-lane pfx */
    inst->state_dirty = 1;
}

/* Drum -> Melodic, the track (the clips: conv_d2m_work). Drum-only config
 * (mute/solo, repeat, euclid, per-lane pfx) has no melodic equivalent and is
 * discarded. */
static void convert_track_drum_to_melodic_keep(seq8_instance_t *inst, int t, int keep);
static void convert_track_drum_to_melodic(seq8_instance_t *inst, int t) { convert_track_drum_to_melodic_keep(inst, t, 1); }
/* keep 0: the lanes' notes go with them (on to Audio or a Slicer, which clears every clip) */
static void convert_track_drum_to_melodic_keep(seq8_instance_t *inst, int t, int keep) {
    seq8_track_t *tr = &inst->tracks[t];
    int c;

    tr->recording = 0;
    tr->record_armed = 0;
    tr->recording_pending_page = 0;

    if (!keep)   /* every lane back to the pool: nothing left to clear below */
        FOR_LIVE_CLIPS(inst, c) if (tr->drum_clips[c]) for (int l = 0; l < DRUM_LANES; l++) lane_unown(inst, tr->drum_clips[c], l);
    /* Empty track: skip the per-clip rewrite (nothing to translate or clear). */
    if (keep && !track_is_empty(inst, tr))
        FOR_LIVE_CLIPS(inst, c) if (c >= inst->cv[t].below) conv_clip_whole(inst, t, c, 0);

    tr->pad_mode = PAD_MODE_MELODIC_SCALE;

    /* Clear drum clips (leaving drum mode). Clear-and-keep, NOT free: the
     * remote-UI snapshot may be reading them concurrently on a host worker
     * thread (monotonic allocation — see drum_clips_free in seq8.c). */
    drum_clips_reset(inst, tr);

    /* Reset drum-only track state (no melodic equivalent). */
    tr->drum_lane_mute = 0;
    tr->drum_lane_solo = 0;
    tr->active_drum_lane = 0;
    tr->drum_perform_mode = 0;
    /* ...and the repeat groove, which the header above promises is
     * discarded: it is saved whatever the track's type, so left here it came
     * back if the track was ever a drum track again. */
    drum_repeat_init_defaults(tr);

    {
        clip_t *_cl = &tr->clips[tr->active_clip];
        tr->current_step = initial_clip_step(_cl->loop_start, _cl->length, _cl->playback_dir);
        _cl->pp_dir_state = initial_pp_dir(_cl->playback_dir);
    }
    tr->tick_in_step = 0;

    silence_track_notes_v2(inst, tr);
    pfx_sync_from_clip(tr);   /* melodic branch */
    inst->state_dirty = 1;
}

/* Melodic/Drum -> Conductor: PRESERVES each clip's melodic note/step data
 * (notes[], steps[], step_iter, step_random — note + duration + iteration +
 * probability) but CLEARS pfx, TARP (track arp / ARP IN), and CC/AT automation,
 * resetting them to the same defaults a fresh track gets. A drum track is first
 * converted to melodic so its note data survives as melodic notes. The role flag
 * (inst->conductor_track) is set by the set_param handler, NOT here. */
static void convert_track_to_conduct(seq8_instance_t *inst, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    int c;

    /* Force-disarm recording so nothing writes into a clip mid-rewrite. */
    tr->recording = 0;
    tr->record_armed = 0;
    tr->recording_pending_page = 0;

    /* Drum -> melodic first so the note data becomes melodic notes (preserves
     * the music). This also frees drum clips and resets drum-only config. */
    if (tr->pad_mode == PAD_MODE_DRUM)
        convert_track_drum_to_melodic(inst, t);

    /* Clear per-clip pfx + automation to fresh-track defaults. Note/step data
     * (notes[], steps[], step_iter, step_random) is left untouched. */
    FOR_LIVE_CLIPS(inst, c) {
        clip_pfx_params_init(&tr->clips[c].pfx_params);
        at_clear(tr, c);
    }
    memset(tr->at_last_sent, 0xFF, AT_MAX_LANES);
    tr->at_last_clip = 0xFF;

    /* Clear TARP (track arp / ARP IN). Silence any sounding TARP note first,
     * then reset to defaults. (Track routing — channel/route/looper_on — is
     * track config, not pfx, and is intentionally preserved.) */
    tarp_silence(inst, tr);
    tarp_init_defaults(tr);

    tr->pad_mode = PAD_MODE_CONDUCT;

    /* Solo is disabled on the Conductor: clear any pre-existing solo on this
     * track so it can never sit in the soloed set (which would wrongly silence
     * every other track). Mute is intentionally preserved — it stays functional
     * on the Conductor. */
    inst->solo[t] = 0;

    silence_track_notes_v2(inst, tr);
    /* Flush any pending per-lane drum pfx swing-defer queues. silence_track_notes_v2
     * clears play_pending but NOT the drum_lane_pfx[].events[] swing queue, which the
     * unconditional per-track drain (drum_pfx_q_fire) would otherwise still fire as
     * MIDI mid-drain. The drum_pfx_emit guard already blocks the actual send, but
     * zeroing event_count here leaves nothing stranded in the queue. */
    {
        int _fl;
        for (_fl = 0; _fl < DRUM_LANES; _fl++)
            tr->drum_lane_pfx[_fl].event_count = 0;
    }
    /* Playhead/step state (current_step/tick_in_step) is intentionally left as-is:
     * the Conductor emits no MIDI, so there is nothing to re-anchor. (The sibling
     * convert_track_*_to_* functions reset these; this one deliberately does not.) */
    /* Re-pull the now-cleared per-clip pfx into the live track pfx stages
     * (matches the convert_track_*_to_* tails; preserves route/looper_on). */
    pfx_sync_from_clip(tr);
    inst->state_dirty = 1;
}

/* Every clip of track t loses its notes and goes back to a fresh clip's
 * length; resolution and effects are the caller's. */
static void convert_wipe_all_notes(seq8_instance_t *inst, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    int c;
    FOR_LIVE_CLIPS(inst, c) {
        /* a grown clip's block goes back first (what follows walks 256
         * steps, not its length) — unless the undo step holds it (cv_keep):
         * then it is emptied whole and kept, for Undo to fill */
        if (tr->clips[c].ext && !inst->cv_keep) clip_release_request(inst, t, c);
        clip_wipe_notes(&tr->clips[c]);
        tr->clips[c].length = SEQ_STEPS_DEFAULT;
        tr->clips[c].loop_start = 0;
        clip_build_steps_from_notes(&tr->clips[c]);
    }
}

/* -> AUDIO or SLICER (Instmt/Dest, like the Conductor: no track type). The
 * notes go — they were pitches, and on either a pitch would be a chop (Josh,
 * 2026-10-27, Q2: "clear them"; the UI confirms first). Effects, automation
 * and TARP back to a fresh track's; every clip a fresh one (an Audio clip
 * with no sample; a Slicer with none). A drum track is made melodic first;
 * one sampled kind leaves its samples before it becomes the other. */
static void convert_track_from_audio(seq8_instance_t *inst, int t);
static void convert_track_to_sampled(seq8_instance_t *inst, int t, uint8_t pm) {
    seq8_track_t *tr = &inst->tracks[t];
    int c;
    tr->recording = 0;
    tr->record_armed = 0;
    tr->recording_pending_page = 0;
    silence_track_notes_v2(inst, tr);
    if (pad_mode_sampled(tr->pad_mode))
        convert_track_from_audio(inst, t);
    if (tr->pad_mode == PAD_MODE_DRUM)
        convert_track_drum_to_melodic_keep(inst, t, 0);   /* the notes go anyway: nothing merged */
    FOR_LIVE_CLIPS(inst, c) {
        clip_pfx_params_init(&tr->clips[c].pfx_params);
        at_clear(tr, c);
    }
    convert_wipe_all_notes(inst, t);
    memset(tr->at_last_sent, 0xFF, AT_MAX_LANES);
    tr->at_last_clip = 0xFF;
    tarp_silence(inst, tr);
    tarp_init_defaults(tr);
    tr->transpose = 0;
    tr->fx_pre = 0;                /* nothing on an Audio track receives MIDI */
    tr->fx_post = 0;
    /* its audio goes to its own chain slot and nowhere else (au_render feeds
     * only ROUTE_SCHWUNG): routed elsewhere it would play silently. The UI
     * picks the slot as it converts; the engine makes it so whatever asks. */
    if (tr->pfx.route != ROUTE_SCHWUNG) {
        int _l;
        post_release_all(inst, tr);
        tr->pfx.route = ROUTE_SCHWUNG;
        for (_l = 0; _l < DRUM_LANES; _l++) tr->drum_lane_pfx[_l].route = ROUTE_SCHWUNG;
    }
    tr->pad_mode = pm;
    au_track_release(inst, t);
    pfx_sync_from_clip(tr);
    inst->state_dirty = 1;
}

/* Leaving AUDIO or a SLICER for an instrument (or the Conductor, or the
 * other sampled kind): every clip's steps go (Josh, 2026-10-27, Q3: "clear
 * them"; the UI confirms first) and the samples are let go (the files stay
 * in the project until a Purge). The track is left melodic; the caller
 * converts on from there. Undoable when the caller took the step first
 * (sampled_leave_begin). */
static void convert_track_from_audio(seq8_instance_t *inst, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    tr->recording = 0;
    tr->record_armed = 0;
    tr->recording_pending_page = 0;
    silence_track_notes_v2(inst, tr);
    au_track_release(inst, t);
    convert_wipe_all_notes(inst, t);
    tr->pad_mode = PAD_MODE_MELODIC_SCALE;
    /* Audio's arp Step reaches ±15 (a chop per repeat); as octaves that is
     * far past the ±4 a pitched track allows (found by review) */
    tr->tarp.octaves = (int8_t)clamp_i(tr->tarp.octaves, -4, 4);
    pfx_sync_from_clip(tr);
    song_parts_sync(inst);                /* a combined region's composite went with its clips: its parts' rows go */
    inst->state_dirty = 1;
}

/* ---- FLATTEN'S UNDO (Josh, 2026-11-02: "undo") ----
 * A track made Audio loses its notes, its type and (in the UI) its
 * instrument. Its 16 clips go into the ordinary undo slots; the rest of what
 * it was is kept in inst->flat, and Undo SWAPS it with the track's own — so
 * Redo is the same swap back. The UI brings the instrument back itself. */

#define FLAT_SWAP(a, b) do { unsigned char _ft[sizeof(a)];                     \
        memcpy(_ft, &(a), sizeof(a)); memcpy(&(a), &(b), sizeof(a));           \
        memcpy(&(b), _ft, sizeof(a)); } while (0)
#define FLAT_COPY(a, b) memcpy(&(b), &(a), sizeof(a))

/* Track t's fields <-> k: swapped, or (swap 0) copied into k. */
static void flat_xfer(seq8_track_t *tr, flat_keep_t *k, int swap) {
    int l;
#define F(f) do { if (swap) FLAT_SWAP(tr->f, k->f); else FLAT_COPY(tr->f, k->f); } while (0)
    F(pad_mode); F(transpose); F(fx_pre); F(fx_post);
    F(tarp); F(tarp_on); F(tarp_latch); F(tarp_sync);
    F(drum_lane_mute); F(drum_lane_solo); F(drum_lane_note); F(active_drum_lane); F(drum_perform_mode);
    F(drum_repeat_gate); F(drum_repeat_gate_len); F(drum_repeat2_rate_idx);
    F(drum_repeat_vel_scale); F(drum_repeat_nudge);
#undef F
    /* (a Slicer's own two, kept beside the track: flat_au_xfer) */
    if (swap) FLAT_SWAP(tr->pfx.route, k->route); else k->route = tr->pfx.route;
    for (l = 0; l < DRUM_LANES; l++) {
        if (swap) FLAT_SWAP(tr->drum_lane_pfx[l].route, k->lane_route[l]);
        else k->lane_route[l] = tr->drum_lane_pfx[l].route;
    }
}

/* A Slicer's PAD MODE Layout and Conductor switch, and an Audio track's
 * INPUT Length / Overdub, live beside the track (au_track_t): into / out of k
 * as flat_xfer does the track's. */
static void flat_au_xfer(seq8_instance_t *inst, int t, flat_keep_t *k, int swap) {
    au_track_t *at = &inst->au_trk[t];
    if (swap) {
        FLAT_SWAP(at->layout, k->au_layout); FLAT_SWAP(at->cond_on, k->au_cond);
        FLAT_SWAP(at->in_len, k->au_in_len); FLAT_SWAP(at->in_ovr, k->au_in_ovr);
    } else {
        k->au_layout = at->layout; k->au_cond = at->cond_on;
        k->au_in_len = at->in_len; k->au_in_ovr = at->in_ovr;
    }
}

/* Before track t converts (to Audio or a Slicer, or out of either), with its
 * clips' undo step just taken. A drum track hands its clips over and takes a
 * fresh set. The caller says what it became (flat_mode) once it has. */
static void flat_begin(seq8_instance_t *inst, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    int c;
    if (!inst->undo_valid) return;            /* no step was taken (undo_locked) */
    /* The undo step holds the 16 Session rows. A track the song also owns
     * hidden rows on would come back half converted: not undoable. */
    if (song_hid_mask(&inst->song)) {
        inst->undo_valid = 0;
        flat_drop(inst);
        return;
    }
    flat_xfer(tr, &inst->flat, 0);
    flat_au_xfer(inst, t, &inst->flat, 0);
    inst->flat_has_drum = 0;
    if (tr->pad_mode == PAD_MODE_DRUM) {
        for (c = 0; c < NUM_CLIPS; c++) {
            /* (from the ring: conv_ready took them ahead; the audio thread allocates none) */
            if (!inst->flat_drum[c]) inst->flat_drum[c] = dc_ring_take(inst);
            if (!inst->flat_drum[c] || !tr->drum_clips[c]) {
                /* notes back on an Audio track would be worse than no Undo */
                seq8_ilog(inst, "flatten undo: no drum clips - not undoable");
                inst->undo_valid = 0;
                return;
            }
        }
        silence_track_notes_v2(inst, tr);
        for (c = 0; c < NUM_CLIPS; c++) {
            drum_clip_t *keep = tr->drum_clips[c];
            drum_lanes_init(inst, inst->flat_drum[c]);
            tr->drum_clips[c] = inst->flat_drum[c];
            inst->flat_drum[c] = keep;
        }
        inst->flat_has_drum = 1;
    }
    inst->flat_track = (uint8_t)t;
    inst->flat_mode  = PAD_MODE_AUDIO;
    inst->flat_state = 1;
}

/* Leaving Audio or a Slicer, undoably (Josh, 2026-11-02, R7: "Yes"): every
 * clip — with its sample side, or the Slicer's slot — into one undo step,
 * and the rest of the track kept, as Flatten's is. The caller converts, then
 * flat_end. A track that is neither takes nothing. 1 = the step was taken. */
static int sampled_leave_begin(seq8_instance_t *inst, int t) {
    uint8_t pm = inst->tracks[t].pad_mode;
    if (!pad_mode_sampled(pm)) return 0;
    if (pm == PAD_MODE_SLICER) undo_begin_slicer(inst, t);
    else {
        uint8_t cs[NUM_CLIPS];
        int c;
        for (c = 0; c < NUM_CLIPS; c++) cs[c] = (uint8_t)c;
        undo_begin_track_clips(inst, t, cs, NUM_CLIPS);
    }
    flat_begin(inst, t);
    return inst->flat_state == 1 && inst->flat_track == (uint8_t)t;
}
/* Track t's conversion asked to be undoable ("u"): its undo step — leaving
 * Audio or a Slicer (sampled_leave_begin), or (`to_sampled`) becoming one,
 * every clip and the rest of the track kept (flat_begin). A grown clip or a
 * long lane goes into the step whole, on the room its conversion waited for
 * (conv_ready -> conv_undo_room: the convert keys run only once it is in),
 * and keeps its block, emptied, while the track converts (cv_keep), so Undo
 * puts it back. Not with unique song regions (the step holds the 16 Session
 * rows): then no step at all, and none older either (it would restore clips
 * of a track that is something else now). Said by tN_convert_undo; 1 = the
 * step was taken. */
static int conv_undo_begin(seq8_instance_t *inst, int t, int to_sampled) {
    int took = 0;
    if (song_hid_mask(&inst->song)) {
        inst->undo_valid = 0;
        inst->redo_valid = 0;
        if (inst->flat_state) flat_drop(inst);
    } else if (pad_mode_sampled(inst->tracks[t].pad_mode)) {
        took = sampled_leave_begin(inst, t);
    } else if (to_sampled) {
        uint8_t cs[NUM_CLIPS];
        for (int c = 0; c < NUM_CLIPS; c++) cs[c] = (uint8_t)c;
        undo_begin_track_clips(inst, t, cs, NUM_CLIPS);
        flat_begin(inst, t);
        took = inst->flat_state == 1 && inst->flat_track == (uint8_t)t;
    }
    inst->cv[t].undo = (uint8_t)took;
    inst->cv_keep = (uint8_t)took;
    return took;
}

/* ...and what the step left it: Undo swaps only while it still is. Only
 * after a step this conversion took (`took`): an older one keeps the mode
 * it left, so a later conversion makes it refuse (flat_ok). */
static void flat_end(seq8_instance_t *inst, int t, int took) {
    inst->cv_keep = 0;
    if (took && inst->flat_state == 1 && inst->flat_track == (uint8_t)t) inst->flat_mode = inst->tracks[t].pad_mode;
}

/* May Undo (or Redo) swap now? Only while the track is still what the step
 * left it, and the Conductor role it would take back is free. */
static int flat_ok(seq8_instance_t *inst) {
    int t = inst->flat_track;
    if (inst->tracks[t].pad_mode != inst->flat_mode) return 0;
    if (inst->flat.pad_mode == PAD_MODE_CONDUCT && inst->conductor_track >= 0 && inst->conductor_track != t)
        return 0;
    return 1;
}

/* The swap. Called before the clips are restored (an Audio clip's sample
 * side restores only onto an Audio track). */
static void flat_swap(seq8_instance_t *inst) {
    int t = inst->flat_track, c;
    seq8_track_t *tr = &inst->tracks[t];
    tr->recording = 0;
    tr->record_armed = 0;
    tr->recording_pending_page = 0;
    silence_track_notes_v2(inst, tr);
    tarp_silence(inst, tr);
    if (pad_mode_sampled(tr->pad_mode)) au_track_release(inst, t);
    if (tr->pfx.route != inst->flat.route) post_release_all(inst, tr);
    flat_xfer(tr, &inst->flat, 1);
    flat_au_xfer(inst, t, &inst->flat, 1);
    if (inst->flat_has_drum)
        for (c = 0; c < NUM_CLIPS; c++) {
            drum_clip_t *d = tr->drum_clips[c];
            tr->drum_clips[c] = inst->flat_drum[c];
            inst->flat_drum[c] = d;
        }
    inst->flat_mode = tr->pad_mode;
    if (tr->pad_mode == PAD_MODE_CONDUCT) inst->conductor_track = (int8_t)t;
    else if (inst->conductor_track == t) { inst->conductor_track = -1; conductor_clear_offset(inst); }
    memset(tr->at_last_sent, 0xFF, AT_MAX_LANES);
    tr->at_last_clip = 0xFF;
    inst->state_dirty = 1;
}
