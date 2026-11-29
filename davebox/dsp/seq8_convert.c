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
 * run one clip a block from conv_step (cv[t].run), so no block does more than
 * one clip's worth however long or many the clips; the type flips at the end,
 * when the last clip is done. The transport is stopped (a conversion is
 * refused while it runs: -2), and should it start meanwhile the track is
 * silent until the conversion is done (effective_mute), never heard half
 * converted. tN_convert_ready: 1 ready / done, 0 waiting for memory, 2
 * converting, -1 refused (the song's memory), -2 refused (playing). */
enum { CV_NONE = 0, CV_DRUM, CV_MELODIC, CV_CONDUCT, CV_AUDIO, CV_SLICER,
       CV_PADDRUM };   /* tN_pad_mode 1: a drum track whose clips keep their notes as they are */

/* Melodic -> drum: each pitch of clip c to the lane it goes into (-1 none):
 * its DISTINCT pitches in ascending order; past DRUM_LANES the most used
 * (ascending p with a strict '>' keeps the lower pitch on a tie, so a higher
 * one is dropped first), logged when `say` (the conversion itself). */
static void conv_lane_plan(seq8_instance_t *inst, int t, int c, const clip_t *src, int *lane_of, int say) {
    int p, ni, pcount[128], distinct = 0;
    for (p = 0; p < 128; p++) { pcount[p] = 0; lane_of[p] = -1; }
    for (ni = 0; ni < (int)src->note_count; ni++)
        if (src->notes[ni].active) pcount[src->notes[ni].pitch & 0x7F]++;
    for (p = 0; p < 128; p++) if (pcount[p] > 0) distinct++;
    if (distinct <= DRUM_LANES) {
        int lane = 0;
        for (p = 0; p < 128; p++) if (pcount[p] > 0) lane_of[p] = lane++;
        return;
    }
    uint8_t keep[128];
    int kept = 0, lane = 0;
    for (p = 0; p < 128; p++) keep[p] = 0;
    while (kept < DRUM_LANES) {
        int best = -1, bestcnt = 0;
        for (p = 0; p < 128; p++)
            if (pcount[p] > 0 && !keep[p] && pcount[p] > bestcnt) { bestcnt = pcount[p]; best = p; }
        if (best < 0) break;
        keep[best] = 1; kept++;
    }
    for (p = 0; p < 128; p++) if (keep[p]) lane_of[p] = lane++;
    if (say) {
        char _cl[96];
        snprintf(_cl, sizeof(_cl), "convert M->D t%d c%d: %d distinct, kept %d, dropped %d", t, c, distinct, kept, distinct - kept);
        seq8_ilog(inst, _cl);
    }
}

/* Owned lanes of dc back to their defaults; a lane in `used` already grown to
 * `cap` keeps its block (conv_ready grew it for this conversion). */
static void conv_lanes_reset(seq8_instance_t *inst, drum_clip_t *dc, uint32_t used, uint32_t cap) {
    for (int l = 0; l < DRUM_LANES; l++) {
        if (!((dc->real_mask >> l) & 1u)) continue;
        drum_lane_t *dl = dc->lane_p[l];
        if (!(((used >> l) & 1u) && dl->clip.ext && dl->clip.cap >= cap)) lane_release(inst, dl);
        drum_lane_defaults(dl, l);
    }
    dc->empty_loop_cycle = 0;
}

/* The steps (of `tps`) a melodic clip needs to hold drum clip dc's lanes
 * merged: as far as what they hold reaches (each lane's loop window, and its
 * last note), and room for all their notes. */
static uint32_t conv_merge_cap(const drum_clip_t *dc, uint32_t tps) {
    uint32_t ticks = 0, notes = 0;
    for (int l = 0; l < DRUM_LANES; l++) {
        const clip_t *lc = &dl_r(dc, l)->clip;
        if (!lc->note_count) continue;
        const uint32_t lt = lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP;
        uint32_t reach = ((uint32_t)lc->loop_start + lc->length) * lt;
        for (uint16_t i = 0; i < lc->note_count; i++)
            if (lc->notes[i].active && lc->notes[i].tick + 1u > reach) reach = lc->notes[i].tick + 1u;
        if (reach > ticks) ticks = reach;
        notes += lc->note_count;
    }
    uint32_t cap = tps ? (ticks + tps - 1) / tps : 0;
    {
        const uint32_t by_notes = (notes + MAX_NOTES_PER_CLIP - 1) / MAX_NOTES_PER_CLIP * SEQ_STEPS;
        if (by_notes > cap) cap = by_notes;
    }
    cap = (cap + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
    return cap > CLIP_CAP_MAX ? CLIP_CAP_MAX : cap;
}

/* The lane pool has a spare (dl_w_pool takes it; nothing is allocated). */
static int conv_lane_spare(const seq8_instance_t *inst) {
    return inst->lane_free || inst->lane_ring_tail != __atomic_load_n(&inst->lane_ring_head, __ATOMIC_ACQUIRE);
}

/* Is the memory converting track t to `kind` needs in? 1 yes, 0 not yet (what
 * is missing asked for when `ask`; ask 2, a conversion asked for anew: what
 * was refused before is asked again), -1 refused (the song's memory).
 *   -> drum (from melodic, a Conductor, or Audio / a Slicer): a drum clip for
 *      every clip, from the ring; from notes, every lane a clip's notes go
 *      into owned (from the lane pool), and grown as far as a grown clip.
 *   drum -> melodic (and the Conductor): every clip as far as its lanes reach.
 *   drum -> Audio / a Slicer: the spare drum clips its Undo swaps in.
 * Everything else needs none. */
static int conv_ready(seq8_instance_t *inst, int t, int kind, int ask) {
    seq8_track_t *tr = &inst->tracks[t];
    int c, res = 1;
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
    if (kind == CV_DRUM && tr->pad_mode != PAD_MODE_DRUM && !pad_mode_sampled(tr->pad_mode)) {
        FOR_LIVE_CLIPS(inst, c) {
            const clip_t *src = &tr->clips[c];
            drum_clip_t *dc = tr->drum_clips[c];
            int lane_of[128];
            if (!src->note_count || !dc) continue;
            conv_lane_plan(inst, t, c, src, lane_of, 0);
            for (int p = 0; p < 128; p++) {
                if (lane_of[p] < 0) continue;
                const int l = lane_of[p];
                if (!dl_owned(dc, l)) {
                    /* owned now, from the pool (never allocated here) */
                    if (!ask || !conv_lane_spare(inst) || !dl_w_pool(inst, dc, l)) { res = 0; continue; }
                }
                if (!src->ext) continue;                     /* a 256-step clip's lanes hold it as they are */
                drum_lane_t *dl = dc->lane_p[l];
                if (dl->clip.ext && dl->clip.cap >= src->cap) continue;
                if (dl->cb_refused && ask < 2) return -1;
                res = 0;
                if (ask && (!dl->cb_pending || dl->cb_refused)) (void)lane_grow_request(inst, t, c, l, src->cap);
            }
        }
    } else if ((kind == CV_MELODIC || kind == CV_CONDUCT) && tr->pad_mode == PAD_MODE_DRUM) {
        FOR_LIVE_CLIPS(inst, c) {
            const drum_clip_t *dc = tr->drum_clips[c];
            uint32_t tps = TICKS_PER_STEP;
            if (!dc) continue;
            for (int l = 0; l < DRUM_LANES; l++)
                if (dl_r(dc, l)->clip.note_count) { tps = dl_r(dc, l)->clip.ticks_per_step ? dl_r(dc, l)->clip.ticks_per_step : TICKS_PER_STEP; break; }
            const uint32_t cap = conv_merge_cap(dc, tps);
            if (cap <= tr->clips[c].cap) continue;
            if (inst->cb_refused[t][c] && ask < 2) return -1;
            res = 0;
            if (ask && (!inst->cb_pending[t][c] || inst->cb_refused[t][c])) (void)clip_grow_request(inst, t, c, cap);
        }
    }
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
    inst->cv[t].state = 1;
}

/* "drum" / "melodic" / "conduct" / "audio" / "slicer" -> CV_*, else CV_NONE */
static int conv_kind(const char *v) {
    static const char *const NAME[] = { "", "drum", "melodic", "conduct", "audio", "slicer" };
    for (int k = 1; k < 6; k++) if (v && !strcmp(v, NAME[k])) return k;
    return CV_NONE;
}
/* Does converting track t to `kind` go a clip a block? melodic -> drum and
 * drum -> melodic / the Conductor: the work that grows with the clips. */
static int conv_spread(const seq8_instance_t *inst, int t, int kind) {
    const uint8_t pm = inst->tracks[t].pad_mode;
    if (kind == CV_DRUM) return pm != PAD_MODE_DRUM && !pad_mode_sampled(pm);
    if (kind == CV_MELODIC || kind == CV_CONDUCT) return pm == PAD_MODE_DRUM;
    return 0;
}
static void conv_m2d_clip(seq8_instance_t *inst, int t, int c);
static void conv_d2m_clip(seq8_instance_t *inst, int t, int c);
static void set_param(void *instance, const char *key, const char *val);
static void song_track_converting(seq8_instance_t *inst, int t);

/* The notes a block converts: clips until this many are done (always one
 * clip, however many it holds — a clip is never left half converted). A
 * track holding no more converts at once. */
#define CONV_BLOCK_NOTES MAX_NOTES_PER_CLIP
#ifdef SEQ8_TESTING
static uint32_t g_conv_block_notes_max;          /* the most notes one block converted */
#endif
/* The notes clip c of track t holds: its own, or (a drum track) its lanes'. */
static uint32_t conv_clip_notes(const seq8_instance_t *inst, int t, int c) {
    const seq8_track_t *tr = &inst->tracks[t];
    uint32_t n = 0;
    if (tr->pad_mode != PAD_MODE_DRUM) return tr->clips[c].note_count;
    if (!tr->drum_clips[c]) return 0;
    for (int l = 0; l < DRUM_LANES; l++) n += dl_r(tr->drum_clips[c], l)->clip.note_count;
    return n;
}
static uint32_t conv_track_notes(const seq8_instance_t *inst, int t) {
    uint32_t n = 0;
    int c;
    FOR_LIVE_CLIPS(inst, c) n += conv_clip_notes(inst, t, c);
    return n;
}

/* Run track t's conversion (its memory is in): spread over blocks, or — a
 * light kind — at once through its key. */
static void conv_go(seq8_instance_t *inst, int t) {
    static const char *const NAME[] = { "", "drum", "melodic", "conduct", "audio", "slicer" };
    song_track_converting(inst, t);              /* taken now: a unique copy being built for it ends */
    inst->cv[t].defer = 0;
    if (inst->cv[t].kind != CV_PADDRUM && conv_spread(inst, t, inst->cv[t].kind)
        && conv_track_notes(inst, t) > CONV_BLOCK_NOTES) {
        seq8_track_t *tr = &inst->tracks[t];
        tr->recording = 0;                       /* nothing writes into a clip mid-rewrite */
        tr->record_armed = 0;
        tr->recording_pending_page = 0;
        silence_track_notes_v2(inst, tr);
        inst->cv[t].run = 1;
        inst->cv[t].below = 0;
        inst->cv[t].state = 2;
        return;
    }
    char key[40];
    if (inst->cv[t].kind == CV_PADDRUM) snprintf(key, sizeof key, "t%d_pad_mode", t);
    else snprintf(key, sizeof key, "t%d_convert_to_%s", t, NAME[inst->cv[t].kind]);
    inst->cv_run = 1;
    set_param(inst, key, inst->cv[t].val);
    inst->cv_run = 0;
    conv_forget(inst, t);
}

/* Once a block: each track's conversion — waiting for its memory (asked
 * again: a request the feeder's queue had no room for), run once it is in;
 * or running, one clip further, and at the last its type and the rest. */
static void conv_step(seq8_instance_t *inst) {
    static const char *const NAME[] = { "", "drum", "melodic", "conduct", "audio", "slicer" };
    for (int t = 0; t < NUM_TRACKS; t++) {
        if (inst->cv[t].run) {
            int c, next = -1;
            uint32_t done = 0;
            for (;;) {
                next = -1;
                FOR_LIVE_CLIPS(inst, c) if (c >= inst->cv[t].below) { next = c; break; }
                if (next < 0 || done >= CONV_BLOCK_NOTES) break;
                done += conv_clip_notes(inst, t, next);
                if (inst->cv[t].kind == CV_DRUM) conv_m2d_clip(inst, t, next);
                else conv_d2m_clip(inst, t, next);
                inst->cv[t].below = (uint8_t)(next + 1);
            }
#ifdef SEQ8_TESTING
            if (done > g_conv_block_notes_max) g_conv_block_notes_max = done;
#endif
            if (done) continue;                  /* (the rest, and the type, next block) */
            /* every clip done: the type, and what follows it, through the key */
            char key[40];
            snprintf(key, sizeof key, "t%d_convert_to_%s", t, NAME[inst->cv[t].kind]);
            inst->cv[t].below = (uint8_t)CLIP_SLOTS;
            inst->cv_run = 1;
            set_param(inst, key, inst->cv[t].val);
            inst->cv_run = 0;
            conv_forget(inst, t);
            continue;
        }
        if (!inst->cv[t].kind || inst->cv[t].state != 0) continue;   /* (ready, refused or done: nothing to ask) */
        const int r = conv_ready(inst, t, inst->cv[t].kind, 1);
        inst->cv[t].state = (int8_t)r;
        if (r < 0) { inst->cv[t].defer = 0; conv_release(inst, t); continue; }   /* refused: said by tN_convert_ready */
        if (r == 0 || !inst->cv[t].defer) continue;
        if (inst->playing) { inst->cv[t].defer = 0; inst->cv[t].state = -2; conv_release(inst, t); continue; }
        conv_go(inst, t);
    }
}

/* Melodic -> Drum: per clip, map the clip's DISTINCT pitches to drum lanes,
 * sorted ascending (lowest pitch -> lane 0). Each used pitch becomes one lane
 * with midi_note = that pitch; all notes of that pitch route into the lane,
 * preserving tick/vel/gate. A chord (several pitches at one tick) becomes
 * several lanes firing together. >DRUM_LANES distinct pitches: keep the
 * MOST-USED (tie -> higher pitch dropped first) so the groove survives. The
 * source melodic clip is cleared afterward — the melodic note serialize block
 * is NOT pad_mode-gated, so stale data would otherwise re-serialize and
 * resurrect on a later flip. One clip: conv_m2d_clip (spread over blocks by
 * conv_step; the whole function skips the clips already done, below
 * cv[t].below while it runs). */
static void conv_m2d_clip(seq8_instance_t *inst, int t, int c) {
    seq8_track_t *tr = &inst->tracks[t];
    clip_t *src = &tr->clips[c];
    drum_clip_t *dc = tr->drum_clips[c];
    int l, ni, p;
    if (!dc) return;                     /* (never: conv_ready waited for every one) */
    if (src->note_count == 0) {
        drum_lanes_init(inst, dc);       /* every lane to its defaults */
        clip_init(src);
        if (src->ext) clip_release_request(inst, t, c);
        return;
    }
    int lane_of[128];
    conv_lane_plan(inst, t, c, src, lane_of, 1);
    {   /* clean slate for this clip's lanes; a lane grown for this (conv_ready) keeps its block */
        uint32_t used = 0;
        for (p = 0; p < 128; p++) if (lane_of[p] >= 0) used |= 1u << lane_of[p];
        conv_lanes_reset(inst, dc, used, src->cap);
    }
    /* Lane metadata inherited from the source clip (the lanes owned already:
     * conv_ready took them from the pool; never allocated here) */
    for (p = 0; p < 128; p++) {
        int lane = lane_of[p];
        if (lane < 0) continue;
        drum_lane_t *dl = dl_w_pool(inst, dc, lane);
        if (!dl) continue;
        dl->clip.length         = src->length;
        dl->clip.ticks_per_step = src->ticks_per_step;
        dl->clip.loop_start     = src->loop_start;
        dl->midi_note           = (uint8_t)p;
    }
    /* Route every active note into its pitch's lane. */
    for (ni = 0; ni < (int)src->note_count; ni++) {
        note_t *n = &src->notes[ni];
        if (!n->active) continue;
        int lane = lane_of[n->pitch & 0x7F];
        if (lane < 0) continue;
        drum_lane_t *nl = dl_rt(dc, lane);
        /* (a lane always holds its clip's length once conv_ready said so;
         * a note past what it holds is never written past its grid) */
        if (nl && n->tick < (uint32_t)nl->clip.cap * nl->clip.ticks_per_step)
            clip_insert_note(&nl->clip, n->tick, n->gate, n->pitch, n->vel);
    }
    for (l = 0; l < DRUM_LANES; l++) {
        drum_lane_t *bl = dl_rt(dc, l);
        if (bl && bl->clip.note_count > 0)
            clip_build_steps_from_notes(&bl->clip);
    }
    clip_init(src);   /* clear source (melodic serialize is not pad_mode-gated) */
    if (src->ext) clip_release_request(inst, t, c);   /* a grown clip's block goes back */
}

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

    /* Empty track: skip the per-clip rewrite (nothing to translate or clear). */
    if (!track_is_empty(inst, tr))
        FOR_LIVE_CLIPS(inst, c) if (c >= inst->cv[t].below) conv_m2d_clip(inst, t, c);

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

/* Drum -> Melodic: merge all lanes' notes per clip into the melodic clip.
 * Each note keeps its own pitch (== lane midi_note unless retuned), tick, vel,
 * gate; lanes firing at the same tick naturally become a chord. Clip meta
 * (length/tps/loop_start) is inherited from the first non-empty lane. The
 * clip holds every note (conv_ready grew it). Drum lane data is cleared
 * afterward (keeps a future re-flip clean). Drum-only config (mute/solo,
 * repeat, euclid, per-lane pfx) has no melodic equivalent and is discarded.
 * One clip: conv_d2m_clip (spread as conv_m2d_clip is). A clip slot with no
 * drum clip (a song row this track never had a region on) is skipped. */
static void conv_d2m_clip(seq8_instance_t *inst, int t, int c) {
    seq8_track_t *tr = &inst->tracks[t];
    drum_clip_t *dc = tr->drum_clips[c];
    clip_t *dst = &tr->clips[c];
    int l, ni;
    if (!dc) return;

    /* Meta from the first non-empty lane. */
    uint16_t m_len = (uint16_t)SEQ_STEPS_DEFAULT;
    uint16_t m_tps = (uint16_t)TICKS_PER_STEP;
    uint16_t m_ls  = 0;
    for (l = 0; l < DRUM_LANES; l++) {
        if (dl_r(dc, l)->clip.note_count > 0) {
            m_len = dl_r(dc, l)->clip.length;
            m_tps = dl_r(dc, l)->clip.ticks_per_step;
            m_ls  = dl_r(dc, l)->clip.loop_start;
            break;
        }
    }

    clip_init(dst);
    dst->length         = m_len;
    dst->ticks_per_step = m_tps;
    dst->loop_start     = m_ls;

    /* Merge lane notes (ascending lane, stored order -> deterministic drop). */
    int full = 0;
    for (l = 0; l < DRUM_LANES && !full; l++) {
        const clip_t *lc = &dl_r(dc, l)->clip;
        for (ni = 0; ni < (int)lc->note_count; ni++) {
            const note_t *n = &lc->notes[ni];
            if (!n->active) continue;
            if (n->tick >= (uint32_t)dst->cap * dst->ticks_per_step) continue;   /* (conv_ready grew it to hold them) */
            if (clip_insert_note(dst, n->tick, n->gate, n->pitch, n->vel) < 0) {
                seq8_ilog(inst, "convert D->M: clip full, notes dropped");
                full = 1; break;
            }
        }
    }

    if (dst->note_count > 0) clip_build_steps_from_notes(dst);

    /* Clear drum lanes for a clean future re-flip. */
    drum_lanes_init(inst, dc);   /* every lane to its defaults */
}

static void convert_track_drum_to_melodic_keep(seq8_instance_t *inst, int t, int keep);
static void convert_track_drum_to_melodic(seq8_instance_t *inst, int t) { convert_track_drum_to_melodic_keep(inst, t, 1); }
/* keep 0: the lanes' notes go with them (on to Audio or a Slicer, which clears every clip) */
static void convert_track_drum_to_melodic_keep(seq8_instance_t *inst, int t, int keep) {
    seq8_track_t *tr = &inst->tracks[t];
    int c;

    tr->recording = 0;
    tr->record_armed = 0;
    tr->recording_pending_page = 0;

    if (!keep)
        FOR_LIVE_CLIPS(inst, c) if (tr->drum_clips[c]) drum_lanes_init(inst, tr->drum_clips[c]);
    /* Empty track: skip the per-clip rewrite (nothing to translate or clear). */
    if (keep && !track_is_empty(inst, tr))
        FOR_LIVE_CLIPS(inst, c) if (c >= inst->cv[t].below) conv_d2m_clip(inst, t, c);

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
        clip_wipe_notes(&tr->clips[c]);
        tr->clips[c].length = SEQ_STEPS_DEFAULT;
        tr->clips[c].loop_start = 0;
        clip_build_steps_from_notes(&tr->clips[c]);
        if (tr->clips[c].ext) clip_release_request(inst, t, c);   /* a grown clip's block goes back */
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
    F(drum_lane_mute); F(drum_lane_solo); F(active_drum_lane); F(drum_perform_mode);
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
 * every clip and the rest of the track kept (flat_begin). Not with a grown
 * clip (the step holds 256-step clips, and its blocks go with the last grown
 * one) nor with unique song regions (it holds the 16 Session rows): then no
 * step at all, and none older either (it would restore clips of a track that
 * is something else now). Said by tN_convert_undo; 1 = the step was taken. */
static int track_has_grown(const seq8_instance_t *inst, int t);
static int conv_undo_begin(seq8_instance_t *inst, int t, int to_sampled) {
    int took = 0;
    if (track_has_grown(inst, t) || song_hid_mask(&inst->song)) {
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
    return took;
}

/* ...and what the step left it: Undo swaps only while it still is. Only
 * after a step this conversion took (`took`): an older one keeps the mode
 * it left, so a later conversion makes it refuse (flat_ok). */
static void flat_end(seq8_instance_t *inst, int t, int took) {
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
