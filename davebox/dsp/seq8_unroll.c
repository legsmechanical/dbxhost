/* seq8_unroll.c — a unique edit's copy written out as it plays. Part of the
 * seq8.c single translation unit (included after seq8_song.c); never
 * compiled on its own. Runs on the SPI thread as a song job, a bounded amount
 * per audio block: no allocation, no file I/O, no logging.
 *
 * Make unique gives each track of a linked region a copy of its own: a
 * clip's copy (SONG_JOB_UQB, song_uq_unrolls) is the span written out
 * start to end — passes, Iter, direction, the offset, automation lanes — into
 * the row the edit holds for it (song_t.ur, set up from its job when it gets
 * to the head of the queue). Combine (seq8_flatten.c) walks each of its
 * regions with the same engine. The copy starts at the region's offset, so
 * the written clip's passes count from where the region launched, as
 * playback's do.
 *
 * What plays (song_place_track → track_launch_at): a region launches its
 * row's clip `off` steps into its content; the playhead is placed by
 * clip_anchor_pos, the Iter count (loop_cycle) starts at 0 and counts each
 * wrap of the playback cycle (playback_cycle_steps: L, or 2L-2 / 2L under
 * pingpong). So at region tick x the content time is T = off*TPS + x, the
 * pass is floor(T / cyc) - floor(off*TPS / cyc), and the place in the cycle
 * is T mod cyc. Playback fires a note when the audible clip tick equals its
 * quantized tick (or, in Audio style moving backwards, its quantized END), and
 * the audible tick walks each step forward (backward in Audio style moving
 * backwards). So the engine maps one playback cycle — where each step plays
 * and which way it is moving (ur_occ) — and finds where playback fires every
 * note, for every pass whose Iter count lets its step play. Quantize stays
 * LIVE: each note is written with its own micro-timing, relative to the
 * written step it plays from, so the written clip's quantize (the clip's)
 * fires it on that tick (ur_place). Where the audible tick runs backwards
 * (Audio style moving backwards) quantize snaps a note's end, which a forward
 * clip cannot: a clip that plays so is written with quantize in the positions
 * and none of its own. Random, ratchet and a Slicer step's own sound stay
 * step settings, read (as playback does) from the step the note rounds to;
 * where two notes with different settings land on one written step, the
 * note on or after the step's start keeps its settings (an early note takes
 * them). Recorded pad pressure is written out over one cycle and given that
 * cycle as its window. The written clip is forward, from its top, at the
 * clip's own step size.
 *
 * Automation lanes that follow the clip are written out the same way: the
 * playhead is walked a step at a time, each step reading its slice of the
 * lane exactly as pa_playback_scan would (pa_entry_tick with the track's lane
 * pass count, which counts every time the clip tick goes backwards), with a
 * jump pair wherever the slice does not continue the one before. The lane
 * repeats after m playback cycles (m = 1 at x1; a power of two at other
 * rates), so it is written over that period and given it as its own window.
 * A lane with its own window runs on the song clock from the region's origin:
 * it is written out the same way, walked from the region's old offset, so its
 * wraps (and a Reset lane's hold) land where they played.
 *
 * Built into the row the edit holds, which no region plays yet: the edit's
 * own swap puts it in (song_uq_swap). A source clip changed meanwhile
 * abandons the copy, and with it the edit (SONG_JOB_MOVED). */

#define UR_NOTE_BUDGET   8192u   /* note evaluations per block */
#define UR_SEG_BUDGET    2048u   /* lane steps per block */

/* A unique edit's copy is written to exactly the span asked (from the source
 * offset off, len steps), so that the copy, looping, repeats just that: its
 * step is the largest that divides the source's step, the offset and the
 * span — the source's own whenever it can be (then step settings mean what
 * they did), else a finer one with quantize written into the positions. */
static uint32_t ur_uq_tps_at(uint32_t tps, uint32_t off, uint32_t len) {
    const uint32_t E = off * (uint32_t)TICKS_PER_STEP, R0 = len * (uint32_t)TICKS_PER_STEP;
    for (int i = 5; i >= 0; i--)
        if (tps % TPS_VALUES[i] == 0 && E % TPS_VALUES[i] == 0 && R0 % TPS_VALUES[i] == 0) return TPS_VALUES[i];
    return TPS_VALUES[0];                        /* (12 divides every step count of 24) */
}
static uint32_t ur_uq_tps(const song_unroll_t *u, uint32_t tps) { return ur_uq_tps_at(tps, u->off, u->len); }
/* The finest step a unique copy written over R ticks may take from step T
 * down (each dividing T, so the span and the offset still fit): its
 * written length within a clip's most. */
static uint32_t ur_tps_floor(uint32_t T, uint32_t R) {
    for (int i = 0; i < 6; i++) {
        const uint32_t v = TPS_VALUES[i];
        if (v < T && T % v == 0 && (R + v - 1u) / v <= CLIP_CAP_MAX) return v;
    }
    return T;
}

/* ---- what a copy will take, asked before it is built --------------------
 *
 * A unique edit checks the song's memory before it queues its copies
 * (song_uq_room), so these mirror what the walk below sizes: each clip or
 * drum lane on its own written step (ur_uq_tps), a step of storage past its
 * length, room for its notes; each automation lane grown as its points need
 * (pa_grow_service's doubling). The notes and points are not counted here
 * (that is a walk, budgeted a block at a time), so each is bounded from
 * above: a copy that fits the check always fits the budget. */

/* A clip block holding `cap` steps (none at the grid's size). */
static size_t ur_blk_cost(uint32_t cap) {
    if (cap <= SEQ_STEPS) return 0;
    size_t c = 0;
    for (int k = 0; k < CB_N; k++) c += cb_have(k, cap);
    return c;
}
/* Clip (or drum lane) cl written out from `off` for `len` steps. A copy of a
 * copy still to be built (a Split's stage: slen steps from soff, written out
 * first) is sized on the stage's step. */
static size_t ur_clip_cost(const clip_t *cl, uint32_t off, uint32_t len, int staged, uint32_t soff, uint32_t slen, int rmx) {
    uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : (uint32_t)TICKS_PER_STEP;
    const uint32_t L = cl->length ? cl->length : 1u;
    const uint32_t cyc = (uint32_t)playback_cycle_steps(cl->playback_dir, cl->playback_audio_reverse, (uint16_t)L) * tps;
    if (!cyc || !len) return 0;
    const uint32_t tin = staged ? ur_uq_tps_at(tps, soff, slen) : tps;
    const uint32_t R = len * (uint32_t)TICKS_PER_STEP;
    uint32_t tout = ur_uq_tps_at(tin, off, len);
    /* (a remixed Slicer clip's copy may be written finer, ur_rmx_tps: the
     * remix is not built here, so the finest it may take is counted) */
    if (rmx) tout = ur_tps_floor(tout, R);
    uint32_t len_out = (R + tout - 1u) / tout;
    if (len_out < 1) len_out = 1;
    if (len_out > CLIP_CAP_MAX) return 0;        /* (refused for its size, NOTES: nothing is taken) */
    const uint32_t need = len_out < CLIP_CAP_MAX ? len_out + 1u : len_out;
    uint32_t cap = (need + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
    {   /* its notes, at most: every note on every pass (twice a pass where
         * pingpong plays a step both ways), a ratchet's hits each a note of
         * their own where the step is finer than the source's */
        uint64_t per = 0;
        for (uint16_t i = 0; i < cl->note_count; i++) {
            const note_t *n = &cl->notes[i];
            if (!n->active) continue;
            const uint16_t st = note_step(n->tick, cl->cap, tps);
            const uint8_t rk = st < cl->cap ? cl->step_ratchet[st] : 0;
            per += rk >= 2 && tout != tps ? rk : 1u;
        }
        const uint64_t passes = (uint64_t)R / cyc + 2u;
        const uint64_t notes = per * (cl->playback_dir == 2 || cl->playback_dir == 3 ? 2u : 1u) * passes;
        const uint64_t by_notes = (notes + MAX_NOTES_PER_CLIP - 1) / MAX_NOTES_PER_CLIP * SEQ_STEPS;
        if (by_notes > cap) cap = by_notes > CLIP_CAP_MAX ? CLIP_CAP_MAX : (uint32_t)by_notes;
    }
    return ur_blk_cost(cap);
}
/* Automation lane e of track t's clip cl written out over `len` steps: the
 * block its points grow into, if more than a lane holds in itself. */
static size_t ur_lane_cost(const seq8_track_t *tr, int c, const pa_entry_t *e, const clip_t *cl, uint32_t len) {
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : (uint32_t)TICKS_PER_STEP;
    const uint32_t L = cl->length ? cl->length : 1u;
    uint32_t ws, wl, mul = 1, div = 1;
    pa_lane_window(tr, e, (uint32_t)cl->loop_start * tps, L * tps, &ws, &wl);
    if (e->resolution) pa_rate(e->resolution, &mul, &div);
    /* the ticks it is written over (song_unroll_run's W): one period of its
     * own, the region's length at most */
    uint64_t R = (uint64_t)len * TICKS_PER_STEP, w;
    if (tr->pad_mode == PAD_MODE_DRUM && !pa_lane_cycled(tr, e)) {
        uint32_t dws, dwl, dtps;
        pa_drum_window(tr, c, &dws, &dwl, &dtps);
        w = dwl ? dwl : (uint64_t)SEQ_STEPS_DEFAULT * TICKS_PER_STEP;
    } else if (pa_lane_cycled(tr, e)) {
        w = (uint64_t)(e->loop_len % mul ? e->loop_len : e->loop_len / mul) * div;
    } else {                                     /* (its period: div cycles at most) */
        w = (uint64_t)div * playback_cycle_steps(cl->playback_dir, cl->playback_audio_reverse, (uint16_t)L) * tps;
    }
    if (w && w < R) R = w;
    uint64_t win = wl;                           /* lane ticks per pass over its points */
    if (!pa_lane_cycled(tr, e) && !e->resolution && (uint64_t)L * tps < win) win = (uint64_t)L * tps;
    if (cl->playback_dir == 2 || cl->playback_dir == 3) win /= 2;   /* (pingpong reads it back as well) */
    if (!win) win = 1;
    /* every pass over its window writes its points once — twice at another
     * rate (a point between two output ticks: one each side; a slower
     * lane's change: the value held, then the new one) — and the walk's end
     * one more */
    const uint64_t passes = (R * mul / div + win - 1u) / win + 1u;
    uint64_t pts = passes * (uint64_t)e->count * (mul > 1 || div > 1 ? 2u : 1u) + 2u;
    if (pts <= PA_ENTRY_POINTS) return 0;
    if (pts > PA_POINTS_MAX) pts = PA_POINTS_MAX;
    uint32_t want = PA_ENTRY_POINTS;
    while (want < pts) want *= 2;
    if (want > PA_POINTS_MAX) want = PA_POINTS_MAX;
    return g_cb_pg + cb_round((size_t)want * sizeof(pa_point_t));
}
/* Track t's clip src written out from `off` for `len` steps into a unique
 * copy (song_unroll_run): every block it will take from the song's budget.
 * staged: src is a stage still to be built from slot `ssrc` (soff, slen). */
static size_t ur_copy_cost(const seq8_instance_t *inst, int t, int src, uint32_t off, uint32_t len,
                           int staged, int ssrc, uint32_t soff, uint32_t slen) {
    const seq8_track_t *tr = &inst->tracks[t];
    const int c = staged ? ssrc : src;
    size_t cost = 0;
    if (tr->pad_mode == PAD_MODE_DRUM) {
        const drum_clip_t *dc = tr->drum_clips[c];
        for (int l = 0; dc && l < DRUM_LANES; l++)
            if (dl_owned(dc, l)) cost += ur_clip_cost(&dc->lane_p[l]->clip, off, len, staged, soff, slen, 0);
    } else {
        cost += ur_clip_cost(&tr->clips[c], off, len, staged, soff, slen,
                             !staged && tr->pad_mode == PAD_MODE_SLICER && tr->clips[c].pfx_params.rmx_on);
    }
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && e->count) cost += ur_lane_cost(tr, c, e, &tr->clips[c], len);
    }
    return cost;
}

enum { UR_SETUP = 0, UR_COUNT, UR_GROW, UR_WRITE, UR_LANES_COPY, UR_LANES, UR_AT, UR_SWAP, UR_LSETUP };

/* One Unroll at a time, on the SPI thread: where each source step plays in a
 * playback cycle (up to two places: pingpong), as (position << 1) | moving
 * backwards; -1 = nowhere (outside the loop window). And, per written step,
 * whose settings it holds: 0 none, 1 an early note's, 2 a note on or after
 * the step's start. */
static int32_t ur_occ[CLIP_CAP_MAX][2];
static uint8_t ur_own[CLIP_CAP_MAX];
/* A Combine walking a Slicer clip with REMIX on (song_unroll_t.rmx): the
 * notes it plays are the clip's remixed ones (au_rmx_slicer_build), each
 * answering to the step its source note sits on (its Iter, Random, ratchet
 * and sound, as playback reads them), the remix's flip and semitones on its
 * sound. ur_rmx_ni: the one being written. SPI thread, one walk at a time. */
static note_t ur_rmx_n[AU_RMX_SN];
static uint8_t ur_rmx_sr[AU_RMX_SN];
static int8_t ur_rmx_ss[AU_RMX_SN];
static uint8_t ur_rmx_sv[AU_RMX_SN];      /* (a ROLL repeat's level: rmx_sv) */
static uint16_t ur_rmx_nn, ur_rmx_ni;
enum { URL_COUNT = 0, URL_GROW, URL_WRITE };

static void fl_rmx_sound(seq8_instance_t *inst, int t, const clip_t *src, uint16_t sidx, uint8_t pitch,
                         uint8_t *xrev, uint8_t *xsemi);
/* A unique copy of a remixed Slicer clip: a remixed note answers to its
 * source note's step (its ratchet and Random, as playback reads them), but in
 * the copy to the written step it rounds to, whose settings go to one note.
 * Two notes rounding to one written step of T ticks from source steps whose
 * ratchet or Random differ cannot both keep theirs: 1 if any do. (The copy is
 * then written finer, ur_rmx_tps, where a ratchet is carried as its hits.) */
#define UR_RMX_HASH 2048
static uint32_t ur_rh_key[UR_RMX_HASH], ur_rh_gen[UR_RMX_HASH], ur_rh_g;
static uint16_t ur_rh_src[UR_RMX_HASH];
static int ur_rmx_clash(const clip_t *src, uint32_t tps, uint32_t T) {
    const uint32_t steps = (uint32_t)src->cap * tps / T;
    if (++ur_rh_g == 0) { memset(ur_rh_gen, 0, sizeof ur_rh_gen); ur_rh_g = 1; }
    for (uint16_t i = 0; i < ur_rmx_nn; i++) {
        const note_t *n = &ur_rmx_n[i];
        if (!n->active) continue;
        const uint16_t id = (uint16_t)(n->pad[0] | (n->pad[1] << 8));
        if (id >= src->note_count) continue;
        const uint16_t s = note_step(src->notes[id].tick, src->cap, (uint16_t)tps);
        const uint32_t d = steps ? ((n->tick + T / 2u) / T) % steps : 0;
        uint32_t h = (d * 2654435761u) & (UR_RMX_HASH - 1u);
        while (ur_rh_gen[h] == ur_rh_g && ur_rh_key[h] != d) h = (h + 1u) & (UR_RMX_HASH - 1u);
        if (ur_rh_gen[h] != ur_rh_g) { ur_rh_gen[h] = ur_rh_g; ur_rh_key[h] = d; ur_rh_src[h] = s; continue; }
        const uint16_t o = ur_rh_src[h];
        const uint8_t ra = src->step_ratchet[o] < 2 ? 1 : src->step_ratchet[o];
        const uint8_t rb = src->step_ratchet[s] < 2 ? 1 : src->step_ratchet[s];
        if (ra != rb || src->step_random[o] != src->step_random[s]) return 1;
    }
    return 0;
}
/* ...the largest step from T down at which none clash (ur_tps_floor at most) */
static uint32_t ur_rmx_tps(const clip_t *src, uint32_t tps, uint32_t T, uint32_t R) {
    const uint32_t lo = ur_tps_floor(T, R);
    while (T > lo && ur_rmx_clash(src, tps, T)) {
        uint32_t nx = lo;
        for (int i = 5; i >= 0; i--)
            if (TPS_VALUES[i] < T && T % TPS_VALUES[i] == 0 && TPS_VALUES[i] >= lo) { nx = TPS_VALUES[i]; break; }
        T = nx;
    }
    return T;
}
/* A Slicer copy being written: each note's own sound (Dir, semitones, chop
 * start, length) by its index in the copy, as it sounded where it came from;
 * once the copy is written, a note whose step holds another sound is given
 * its own (clip_snd_settle: clip_t.xs). SPI thread, one copy at a time. */
static uint8_t ur_nsnd[CLIP_NOTE_CAP(CLIP_CAP_MAX)][5];
static void ur_snd_x(uint8_t *x, const clip_t *src, const note_t *n, uint16_t sidx, int rmx, int t) {
    if (!rmx && n->pad[0] && n->pad[0] <= src->xs_n) { memcpy(x, src->xs[n->pad[0] - 1], 5); return; }   /* (a copy's note with its own) */
    x[0] = src->step_xrev[sidx]; x[1] = src->step_xsemi[sidx]; x[2] = src->step_xstart[sidx]; x[3] = src->step_xlen[sidx];
    x[4] = 0;
    if (rmx) { fl_rmx_sound(g_inst, t, src, sidx, n->pitch, &x[0], &x[1]); x[4] = ur_rmx_sv[ur_rmx_ni]; }   /* (a ROLL repeat: its level) */
}
static void ur_snd(int ni, const clip_t *src, const note_t *n, uint16_t sidx, int rmx, int t) {
    if (ni < 0 || (uint32_t)ni >= CLIP_NOTE_CAP(CLIP_CAP_MAX) || !g_inst) return;
    ur_snd_x(ur_nsnd[ni], src, n, sidx, rmx, t);
}

/* A Combine's ratchet cut where its region stopped inside the copy
 * (song_unroll_t.Rc): written as its hits up to there, each its own note —
 * but a hit note answers to the step it rounds to, and that step's settings
 * (ratchet, Random, sound) are shared with every other note on it. So the
 * cut ratchets are held while the copy's other notes are written — each
 * claiming its own step when it would have, as written whole, so a step's
 * settings go to the note they went to before (ur_cprov) — then
 * (ur_cut_flush) each is written as its hits only where no other note
 * wants any of its hits' steps otherwise: a plain note (no ratchet, no
 * Random: ur_plain) asks nothing a hit does not, so the two share a step.
 * Else whole, as before (its hits ring on: the copy can say no more). SPI
 * thread, one copy at a time. */
#define UR_CUT_MAX  64
#define UR_CUT_HITS 8
typedef struct {
    uint32_t w[UR_CUT_HITS];          /* each hit's tick in the copy (w[0]: the note's own) */
    uint16_t d[UR_CUT_HITS];          /* ...and the copy step it answers to */
    uint64_t key;                     /* its region and source step: notes with one key want the same settings */
    uint16_t gate, hgate;             /* written whole: its gate; as hits: each hit's */
    uint8_t  m, r, rnd, pitch, vel, mine, ok;
    uint8_t  exact;                   /* every hit lands on its tick (the copy's live quantize reaches it) */
    uint8_t  prov;                    /* 1: it holds its own step (ur_cprov), its settings written as whole;
                                       * 2: it shares that of `own`, held by one of the same settings */
    uint8_t  own;
    uint8_t  contested;               /* another note wanted its step after it held it */
    uint8_t  sx[4], snd[5];           /* its step's sound settings, its own sound */
} ur_cut_t;
static ur_cut_t ur_cut[UR_CUT_MAX];
static int ur_cutn;
static uint8_t ur_cprov[CLIP_CAP_MAX];    /* a written step held by a held ratchet: its index + 1, else 0 */
/* Step s of c plays a note once, always: what a ratchet's written hit wants. */
static int ur_plain(const clip_t *c, uint16_t s) {
    return c->step_ratchet[s] < 2 && (c->step_random[s] == 0 || c->step_random[s] >= 100);
}

/* A note claims written step d at level `mine` (ur_own): 1 = it takes the
 * step's settings. A held ratchet that holds the step and loses it, or keeps
 * it against another note, is told so — unless that note is another held
 * ratchet of the same settings (`key`: its region and source step; cut,
 * the two are written as hits together or not at all). */
static int ur_claim(uint16_t d, uint8_t mine, uint64_t key, int held) {
    if (ur_own[d] >= mine) {
        if (ur_cprov[d] && !(held && ur_cut[ur_cprov[d] - 1].key == key)) ur_cut[ur_cprov[d] - 1].contested = 1;
        return 0;
    }
    if (ur_cprov[d]) { ur_cut[ur_cprov[d] - 1].prov = 0; ur_cprov[d] = 0; }
    ur_own[d] = mine;
    return 1;
}

/* The held cut ratchets into copy dst, once its other notes are written. */
static void ur_cut_flush(clip_t *dst) {
    int changed = 1;
    for (int i = 0; i < ur_cutn; i++)                /* (a Random step: its hits would each roll it) */
        ur_cut[i].ok = ur_cut[i].exact && !(ur_cut[i].prov && ur_cut[i].contested)
                       && (ur_cut[i].rnd == 0 || ur_cut[i].rnd >= 100);
    while (changed) {
        changed = 0;
        for (int i = 0; i < ur_cutn; i++) {
            ur_cut_t *c = &ur_cut[i];
            if (!c->ok) continue;
            int ok = 1;
            if (c->prov == 2 && !ur_cut[c->own].ok) ok = 0;       /* (one step, one way: with the one it shares) */
            for (int j = 0; j < ur_cutn && ok; j++)
                if (ur_cut[j].prov == 2 && ur_cut[j].own == i && !ur_cut[j].ok) ok = 0;
            for (int h = c->prov ? 1 : 0; h < c->m && ok; h++) {
                const uint16_t S = c->d[h];
                if ((c->prov && S == c->d[0]) || !ur_own[S]) continue;
                /* a step another note holds: a plain one, or that of another
                 * held ratchet of the same settings (its key), written as
                 * hits too */
                const int j = ur_cprov[S] - 1;
                if (j < 0 ? !ur_plain(dst, S) : (ur_cut[j].key != c->key || !ur_cut[j].ok)) ok = 0;
            }
            if (!ok) { c->ok = 0; changed = 1; }
        }
    }
    for (int i = 0; i < ur_cutn; i++) {
        const ur_cut_t *c = &ur_cut[i];
        const int nh = c->ok ? c->m : 1;
        for (int h = 0; h < nh; h++) {
            const int ni = clip_insert_note(dst, c->w[h], c->ok ? c->hgate : c->gate, c->pitch, c->vel);
            if (ni < 0) continue;
            if ((uint32_t)ni < CLIP_NOTE_CAP(CLIP_CAP_MAX)) memcpy(ur_nsnd[ni], c->snd, 5);
            if (!c->ok) continue;                     /* (whole: its step's settings went in when it was held) */
            const uint16_t d = c->d[h];
            if ((h || !c->prov) && ur_own[d]) {       /* (a step of its own already, a like one's, or a plain one) */
                if ((c->prov && d == c->d[0]) || ur_cprov[d]) dst->step_ratchet[d] = 0;
                continue;
            }
            ur_own[d] = 2;
            dst->step_random[d] = h ? 0 : c->rnd;      /* (a later hit is never rolled: its note fired) */
            dst->step_ratchet[d] = 0;
            dst->step_xrev[d] = c->sx[0]; dst->step_xsemi[d] = c->sx[1];
            dst->step_xstart[d] = c->sx[2]; dst->step_xlen[d] = c->sx[3];
        }
    }
    for (int i = 0; i < ur_cutn; i++) ur_cprov[ur_cut[i].d[0]] = 0;
    ur_cutn = 0;
}
/* Every note of copy cl whose step holds another sound than its own
 * (ur_nsnd by note index) given its own in the clip's list. 0 = more
 * sounds than a clip holds. */
static int clip_snd_settle(clip_t *cl, const uint8_t (*nsnd)[5]) {
    const uint16_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    cl->xs_n = 0;
    for (uint16_t i = 0; i < cl->note_count; i++) {
        note_t *n = &cl->notes[i];
        n->pad[0] = 0;
        if (!n->active) continue;
        const uint16_t d = note_step(n->tick, cl->cap, tps);
        const uint8_t *x = nsnd[i];
        if (x[0] == cl->step_xrev[d] && x[1] == cl->step_xsemi[d] && x[2] == cl->step_xstart[d] && x[3] == cl->step_xlen[d] && !x[4]) continue;
        int k = 0;
        while (k < cl->xs_n && memcmp(cl->xs[k], x, 5)) k++;
        if (k == cl->xs_n) {
            if (cl->xs_n >= CLIP_XS) return 0;
            memcpy(cl->xs[cl->xs_n++], x, 5);
        }
        n->pad[0] = (uint8_t)(k + 1);
    }
    return 1;
}

/* Does step sidx's Iter condition let it play on pass p? (step_trig_pass
 * without the random roll: Random stays a step setting.) */
static int ur_iter_pass(const clip_t *cl, uint16_t sidx, int64_t p) {
    const uint8_t iter = cl->step_iter[sidx];
    if (!iter) return 1;
    const int len = (iter >> 4) & 0xF, idx = iter & 0xF;
    if (len < 1 || idx < 1) return 1;
    return ((p % len) + len) % len == idx - 1;   /* (a pass before the launch counts back: negative) */
}

/* The source clip still as it was measured (a change mid-Unroll abandons it). */
static int ur_src_same(const song_unroll_t *u, const clip_t *src) {
    return src->length == u->src_len && src->loop_start == u->src_ls && src->ticks_per_step == u->src_tps
        && src->playback_dir == u->dir && src->playback_audio_reverse == u->aud && src->note_count == u->src_nc;
}

static int song_au_origin(seq8_instance_t *inst, int t, int src, int c, uint32_t off, uint32_t len, uint32_t foff);
static void ur_abandon(seq8_instance_t *inst, int err) {
    song_t *s = &inst->song;
    song_unroll_t *u = &s->ur;
    if (u->dst_set) song_row_release(inst, u->t, u->dst_row);   /* (the edit's row stays held: its swap lets every row go) */
    if (!s->uq.err)                     /* the edit fails whole; a source that changed under it: MOVED */
        s->uq.err = (uint8_t)(err == SONG_JOB_EMPTY ? SONG_JOB_MOVED : err);
    s->job_err = (uint8_t)err;
    memset(u, 0, sizeof *u);
}

/* ---- notes -------------------------------------------------------------- */

static int fl_wi_note(song_unroll_t *u, const clip_t *src, clip_t *dst, int64_t F, const note_t *n, uint16_t sidx);   /* seq8_flatten.c */
static void fl_rmx_build(seq8_instance_t *inst, int t, int c);                                                          /* seq8_flatten.c */
static void fl_rmx_sound(seq8_instance_t *inst, int t, const clip_t *src, uint16_t sidx, uint8_t pitch,
                         uint8_t *xrev, uint8_t *xsemi);                                                                /* seq8_flatten.c */
static seq8_instance_t *ur_inst;                  /* the unique copy's instance (a REMIX written in reads its slices) */

/* Map one playback cycle: where each step of the window plays, and which way
 * the playhead is moving there (from the top: clip_anchor_pos at 0). */
static void ur_map_cycle(song_unroll_t *u, const clip_t *src) {
    memset(ur_occ, 0xFF, sizeof ur_occ);          /* every step: nowhere (a note outside the window never plays) */
    uint16_t st, tis; int8_t pp;
    clip_anchor_pos(src, 0, &st, &pp, &tis);
    const uint32_t steps = u->cyc / u->tps;
    for (uint32_t p = 0; p < steps; p++) {
        const int rev = u->dir == 1 || ((u->dir == 2 || u->dir == 3) && pp == -1);
        if (st < CLIP_CAP_MAX) {
            const int k = ur_occ[st][0] < 0 ? 0 : 1;
            if (ur_occ[st][k] < 0) ur_occ[st][k] = (int32_t)(p << 1 | (uint32_t)rev);
        }
        uint16_t ns; int8_t np; uint8_t wr;
        advance_clip_step(st, u->ls, u->L, u->dir, u->aud, pp, &ns, &np, &wr);
        st = ns; pp = np;
    }
}

/* Where playback fires a note stored at `tick` in a clip of `cap` steps of
 * `tps` ticks under quantize q: effective_note_tick, on plain numbers. */
static uint32_t ur_eff(uint32_t tick, uint32_t cap, uint32_t tps, int q) {
    const int32_t g = (int32_t)note_step(tick, (uint16_t)cap, (uint16_t)tps) * (int32_t)tps;
    const int32_t d = (int32_t)tick - g, ct = (int32_t)(cap * tps);
    int32_t e = g + (q >= 100 ? 0 : d * (100 - q) / 100);
    if (e < 0) e += ct;
    if (e >= ct) e -= ct;
    return (uint32_t)e;
}

/* A signed distance on a ring of `ct` ticks, folded to the nearer way round. */
static int32_t ur_fold(int64_t d, int64_t ct) {
    d %= ct;
    if (d > ct / 2) d -= ct;
    if (d < -(ct / 2)) d += ct;
    return (int32_t)d;
}

/* The tick a note is written at so that the written clip — forward, its
 * quantize LIVE — fires it on tick F: `pref` (its own micro-timing, kept
 * relative to the written step it plays from) when that fires on F, as it
 * does whenever the audible tick runs forward through the step; else (Audio
 * style moving backwards) the tick whose quantized position is nearest F —
 * exact without quantize, and counted when it is not. */
static uint32_t ur_place(song_unroll_t *u, const clip_t *dst, uint32_t F, int has_pref, int64_t pref, int32_t delta) {
    const uint32_t tps = u->tps_out, cap = dst->cap, ct = cap * tps;
    if (has_pref) {
        /* (early for the written clip's first step: stored at the storage's
         * end, which rounds to step 0, as an early note there always is) */
        const uint32_t p = (uint32_t)(((pref % (int64_t)ct) + ct) % ct);
        if (ur_eff(p, cap, tps, u->qo) == F) return p;
    }
    if (u->qo == 0) return F;
    const int32_t lo = -(int32_t)(tps / 2), hi = (int32_t)(tps - tps / 2) - 1;   /* rounds to its own step */
    uint32_t best = F, berr = UINT32_MAX;
    for (uint32_t d = F / tps; d <= F / tps + 1; d++) {
        const int32_t x0 = u->qo >= 100 ? delta : (int32_t)(((int64_t)F - (int64_t)d * tps) * 100 / (100 - u->qo));
        for (int32_t x = x0 - 2; x <= x0 + 2; x++) {
            const int32_t xc = x < lo ? lo : x > hi ? hi : x;
            const int64_t tk = (int64_t)d * tps + xc;
            const uint32_t w = (uint32_t)(((tk % (int64_t)ct) + ct) % ct);
            const int32_t e = ur_fold((int64_t)ur_eff(w, cap, tps, u->qo) - F, ct);
            const uint32_t ae = (uint32_t)(e < 0 ? -e : e);
            if (ae < berr) { berr = ae; best = w; }
        }
    }
    if (berr) u->approx++;
    return best;
}

/* A ratchet of r on a source step of T ticks plays r hits T/r apart. Written
 * at a finer step t (a unique copy's, ur_uq_tps) a ratchet would divide t
 * instead, so its hits are carried as notes: m notes `sp` apart, each a
 * ratchet of c on its own step when c hits fit one evenly (c >= 2), else
 * every hit its own note. Same hits, same times. */
static void ur_rx_plan(uint32_t T, uint32_t t, uint32_t r, uint32_t *m, uint32_t *c, uint32_t *sp) {
    if ((r * t) % T == 0 && r * t / T >= 2) { *c = r * t / T; *m = T / t; *sp = t; }
    else { *c = 1; *m = r; *sp = T / r; }
}
/* Len (NOTE FX: a multiple of the step) at the finer step would be a
 * multiple of the finer step: the length it gave is written into each note
 * and the copy's Len is off (a ratchet's hits carried as notes keep their
 * own length so). */
static void ur_len(song_unroll_t *u, uint8_t mode) {
    u->lenm = mode; u->lenb = 0;
    if (!u->uq || !mode || mode > 8 || u->tps_out == u->tps) return;
    u->lenm = 0;
    u->lenb = (uint16_t)(((uint32_t)LEN_TICK_NUM[mode] * u->tps + LEN_TICK_DEN[mode] / 2u) / LEN_TICK_DEN[mode]);
}
static int ur_rx(const song_unroll_t *u, const clip_t *src, uint16_t sidx) {
    return (u->uq || u->fin) && u->tps_out != u->tps && src->step_ratchet[sidx] >= 2;
}

/* A written-in copy's note (Bake, Merge) keeps how it is struck (note_t
 * pad[1], FL_PAD_*: the key it was struck by, an echo's or an arpeggio's own)
 * — and, of no strike, its place among the tick's (pad[0]; a Slicer's is its
 * sound, clip_snd_settle). */
static void ur_mark(note_t *d, const note_t *n, const song_unroll_t *u) {
    if (u->rmx || !n->pad[1]) return;
    d->pad[1] = n->pad[1];
    if (ur_inst->tracks[u->t].pad_mode != PAD_MODE_SLICER) d->pad[0] = n->pad[0];
}
/* ...and is as long as it says, whatever the clip's Len: one of no strike, a
 * drum lane's (seq8_render.c). */
static int ur_gate_own(const note_t *n, const song_unroll_t *u) {
    return !u->rmx && n->pad[1] && (!(n->pad[1] & FL_PAD_KEY) || ur_inst->tracks[u->t].pad_mode == PAD_MODE_DRUM);
}
/* The region's tick its copy's TAIL is handed on at (song_tail_at_end) as
 * the pass whose content ends at tick pe of it ends; -1: it is not. */
static int64_t ur_tail_at(int64_t pe, uint32_t R, uint32_t tps) {
    if (pe <= 0) return -1;
    if (pe <= (int64_t)R) return pe;
    return pe - (int64_t)R < (int64_t)tps ? (int64_t)R : -1;
}
/* A written-in copy's TAIL, as one pass of it ends at region tick `pe`: past
 * the written clip's end it is that clip's TAIL, and before it (the copy
 * going round, or a Combine's region ending inside the one clip) the echoes
 * where they sound. */
static void ur_tail(song_unroll_t *u, const clip_t *src, clip_t *dst, int64_t pe) {
    const uint32_t lend = (uint32_t)src->length * u->tps;
    const uint32_t span = u->uq ? u->R : ur_inst->song.fl.span;
    const uint32_t lout = (u->uq ? u->len_out : ur_inst->song.fl.len_out) * u->tps_out;
    if (pad_mode_sampled(ur_inst->tracks[u->t].pad_mode) || u->sc < CLIP_HID0 || (pe = ur_tail_at(pe, u->R, u->tps)) < 0) return;
    for (uint16_t i = 0; i < src->note_count; i++) {
        const note_t *n = &src->notes[i];
        if (!n->active || n->tick < lend || (n->pad[1] & FL_PAD_TAIL) != FL_PAD_TAIL || (n->pad[1] & FL_PAD_KEY)) continue;
        uint32_t at = u->xo + (uint32_t)pe + (n->tick - lend);
        const int out = at >= span;
        if (out) at = lout + (at - span);
        if (at + 1u > u->tend) u->tend = at + 1u;
        if (!dst) { u->notes++; continue; }
        const int ni = clip_insert_note(dst, at, n->gate, n->pitch, n->vel);
        if (ni < 0) continue;
        dst->notes[ni].pad[1] = out ? n->pad[1]
                              : (uint8_t)(FL_PAD_OWN | (ur_inst->tracks[u->t].pad_mode == PAD_MODE_DRUM ? n->pad[1] & FL_PAD_WAIT : 0));
    }
}

/* Passes [u->k, ...) until the budget runs out: count the notes (dst NULL) or
 * write them. 1 = every pass done. */
static int ur_notes(song_unroll_t *u, const clip_t *src, clip_t *dst) {
    const uint32_t we = ((uint32_t)u->ls + u->L) * u->tps;
    uint32_t spent = 0;
    while (u->k < u->kN) {
        const int64_t base = (int64_t)u->k * u->cyc - (int64_t)u->pos0;
        const int64_t p = (int64_t)u->k - (int64_t)u->kp;   /* passes since the region launched */
        const uint16_t nc = u->rmx ? ur_rmx_nn : src->note_count;
        for (uint16_t ni = 0; ni < nc; ni++) {
            const note_t *n = u->rmx ? &ur_rmx_n[ni] : &src->notes[ni];
            if (!n->active) continue;
            uint16_t sidx = note_step(n->tick, src->cap, u->tps);   /* its settings, as playback reads them */
            const uint16_t pidx = sidx;                              /* (the step it plays on) */
            if (u->rmx) {                         /* a remixed note: its source note's step */
                const uint16_t id = (uint16_t)(n->pad[0] | (n->pad[1] << 8));
                if (id < src->note_count) sidx = note_step(src->notes[id].tick, src->cap, u->tps);
                ur_rmx_ni = ni;
            }
            if (!ur_iter_pass(src, sidx, p)) continue;
            const uint32_t ef = effective_note_tick(n, src, u->q);
            /* its micro-timing, and how far quantize leaves it from its step */
            const int64_t sct = (int64_t)src->cap * u->tps, g = (int64_t)pidx * u->tps;
            const int32_t dl = ur_fold((int64_t)n->tick - g, sct), ed = ur_fold((int64_t)ef - g, sct);
            for (int m = 0; m < 2; m++) {             /* m 1: moving backwards */
                uint32_t e = ef;
                if (m && u->aud) { e = ef + n->gate; if (we && e >= we) e = we - 1u; }   /* plays from its end */
                const uint32_t st = e / u->tps;
                if (st >= CLIP_CAP_MAX) continue;
                for (int o = 0; o < 2; o++) {
                    const int32_t oc = ur_occ[st][o];
                    if (oc < 0 || (oc & 1) != m) continue;
                    const uint32_t in = e % u->tps;
                    const uint32_t off = (m && u->aud) ? u->tps - 1u - in : in;   /* the audible tick runs backwards */
                    const int64_t out = base + (int64_t)(oc >> 1) * u->tps + off;
                    if (out >= (int64_t)u->R) continue;
                    if (ur_rx(u, src, sidx)) {
                        /* a ratchet carried through the finer step
                         * (ur_rx_plan) — the hits of one fired before the
                         * copy's start that fall inside it too, as they played */
                        uint32_t rm, rc, rsp;
                        ur_rx_plan(u->tps, u->tps_out, src->step_ratchet[sidx], &rm, &rc, &rsp);
                        if (out < 0 && u->lch) continue;    /* fired before a launch: it never played */
                        if (out < 0 && rc >= 2) {           /* cut into: each hit its own note */
                            rc = 1; rm = src->step_ratchet[sidx]; rsp = u->tps / rm;
                        }
                        for (uint32_t h = 0; h < rm; h++) {
                            const int64_t o = out + (int64_t)h * rsp;
                            if (o < 0) continue;
                            if (o >= (int64_t)u->R) break;          /* (playback stops its hits at the region's end) */
                            if (!dst) { u->notes++; continue; }
                            const uint32_t w = ur_place(u, dst, (uint32_t)((int64_t)u->xo + o), 0, 0, 0);
                            spent += 4u;
                            const int rni = clip_insert_note(dst, w, rc >= 2 ? n->gate : (uint16_t)rsp, n->pitch, n->vel);
                            if (rni < 0) continue;
                            ur_snd(rni, src, n, sidx, u->rmx, u->t);
                            ur_mark(&dst->notes[rni], n, u);
                            const uint16_t d = note_step(w, dst->cap, u->tps_out);
                            if (!ur_claim(d, 2, 0, 0)) continue;
                            dst->step_random[d] = src->step_random[sidx];
                            dst->step_ratchet[d] = (uint8_t)(rc >= 2 ? rc : 0);
                            dst->step_xrev[d] = src->step_xrev[sidx]; dst->step_xsemi[d] = src->step_xsemi[sidx];
                            dst->step_xstart[d] = src->step_xstart[sidx]; dst->step_xlen[d] = src->step_xlen[sidx];
                            if (u->rmx) fl_rmx_sound(ur_inst, u->t, src, sidx, n->pitch, &dst->step_xrev[d], &dst->step_xsemi[d]);
                        }
                        continue;
                    }
                    if (out < 0) {
                        /* Combine, written in: the chain's pass before the
                         * span (u->rneg) plays only the ratchet hits
                         * that land inside it — the clip carried on there */
                        if (u->rneg && src->step_ratchet[sidx] >= 2) {
                            const int made = fl_wi_note(u, src, dst, (int64_t)u->xo + out, n, sidx);
                            if (!dst) u->notes += (uint32_t)made;
                            else spent += 4u;
                        }
                        continue;
                    }
                    if (u->Rc && src->step_ratchet[sidx] >= 2
                        && out + (int64_t)(src->step_ratchet[sidx] - 1u) * (u->tps / src->step_ratchet[sidx]) >= (int64_t)u->Rc) {
                        /* Combine: a ratchet whose hits run past where its
                         * region stopped inside the copy — live the stop
                         * cut them, the copy plays on: held, to be written
                         * as its hits up to there (ur_cut_flush) */
                        const uint32_t rm = src->step_ratchet[sidx], rsp = u->tps / rm;
                        uint32_t mh = 0;
                        while (mh < rm && out + (int64_t)mh * rsp < (int64_t)u->Rc) mh++;
                        if (!dst) { u->notes += mh; continue; }   /* (counted as hits: the most it can take) */
                        if (ur_cutn < UR_CUT_MAX && rm <= UR_CUT_HITS) {
                            ur_cut_t *c = &ur_cut[ur_cutn++];
                            const int64_t F = (int64_t)u->xo + out;
                            const uint32_t ct = dst->cap * (uint32_t)u->tps_out;
                            c->exact = 1;
                            for (uint32_t h = 0; h < mh; h++) {
                                const uint32_t Fh = (uint32_t)(F + (int64_t)h * rsp);
                                c->w[h] = h ? ur_place(u, dst, Fh, 0, 0, 0)
                                            : ur_place(u, dst, (uint32_t)F, !(m && u->aud), F - ed + dl, dl);
                                c->d[h] = note_step(c->w[h], dst->cap, u->tps_out);
                                /* (a hit the quantize cannot put on its tick: written whole instead) */
                                if (h && ur_eff(c->w[h], dst->cap, u->tps_out, u->qo) != Fh % ct) c->exact = 0;
                            }
                            spent += 4u * mh;
                            c->m = (uint8_t)mh; c->r = (uint8_t)rm; c->rnd = src->step_random[sidx];
                            c->key = (uint64_t)u->xo << 16 | sidx;
                            c->gate = u->lenb ? u->lenb : n->gate; c->hgate = (uint16_t)rsp;
                            c->pitch = n->pitch; c->vel = n->vel;
                            c->mine = c->w[0] >= (uint32_t)c->d[0] * u->tps_out ? 2 : 1;
                            c->sx[0] = src->step_xrev[sidx]; c->sx[1] = src->step_xsemi[sidx];
                            c->sx[2] = src->step_xstart[sidx]; c->sx[3] = src->step_xlen[sidx];
                            if (u->rmx) fl_rmx_sound(ur_inst, u->t, src, sidx, n->pitch, &c->sx[0], &c->sx[1]);
                            if (g_inst) ur_snd_x(c->snd, src, n, sidx, u->rmx, u->t);
                            c->prov = 0;
                            /* (a note there already — even an early one it would
                             * outrank — plays by that step's settings too) */
                            c->contested = ur_own[c->d[0]] && !ur_cprov[c->d[0]];
                            if (!ur_claim(c->d[0], c->mine, c->key, 1)) {
                                const int j = ur_cprov[c->d[0]] - 1;
                                if (j >= 0 && ur_cut[j].key == c->key) { c->prov = 2; c->own = (uint8_t)j; }
                            } else {   /* its step, as it would have held it written whole */
                                const uint16_t d = c->d[0];
                                ur_cprov[d] = (uint8_t)ur_cutn; c->prov = 1;
                                dst->step_random[d] = c->rnd; dst->step_ratchet[d] = c->r;
                                dst->step_xrev[d] = c->sx[0]; dst->step_xsemi[d] = c->sx[1];
                                dst->step_xstart[d] = c->sx[2]; dst->step_xlen[d] = c->sx[3];
                            }
                            continue;
                        }
                        /* (no room to hold it: written whole, as before) */
                    }
                    if (!dst) {
                        u->notes += u->wi ? (uint32_t)fl_wi_note(u, src, NULL, (uint32_t)((int64_t)u->xo + out), n, sidx) : 1u;
                        continue;
                    }
                    /* written where the clip's own quantize fires it on `out`
                     * (Flatten: the region's tick 0 is the written clip's xo) */
                    const int64_t F = (int64_t)u->xo + out;
                    const uint32_t w = ur_place(u, dst, (uint32_t)F, !(m && u->aud), F - ed + dl, dl);
                    spent += 4u;
                    if (u->wi) { (void)fl_wi_note(u, src, dst, w, n, sidx); continue; }   /* Flatten: its effects written in */
                    const int wni = clip_insert_note(dst, w, u->lenb && !ur_gate_own(n, u) ? u->lenb : n->gate, n->pitch, n->vel);
                    if (wni < 0) continue;
                    ur_snd(wni, src, n, sidx, u->rmx, u->t);
                    ur_mark(&dst->notes[wni], n, u);
                    const uint16_t d = note_step(w, dst->cap, u->tps_out);
                    const uint8_t mine = w >= (uint32_t)d * u->tps_out ? 2 : 1;
                    /* the step's settings are a note's on its start, or the first early one's */
                    if (!ur_claim(d, mine, 0, 0)) continue;
                    dst->step_random[d] = src->step_random[sidx];
                    dst->step_ratchet[d] = src->step_ratchet[sidx];
                    dst->step_xrev[d] = src->step_xrev[sidx]; dst->step_xsemi[d] = src->step_xsemi[sidx];
                    dst->step_xstart[d] = src->step_xstart[sidx]; dst->step_xlen[d] = src->step_xlen[sidx];
                    if (u->rmx) fl_rmx_sound(ur_inst, u->t, src, sidx, n->pitch, &dst->step_xrev[d], &dst->step_xsemi[d]);
                }
            }
        }
        if (!u->wi && u->k >= u->kp) ur_tail(u, src, dst, base + (int64_t)u->cyc);   /* (written in: the walk's, fl_tail_push) */
        spent += src->note_count + 1u;
        u->k++;
        if (spent >= UR_NOTE_BUDGET) break;
    }
    return u->k >= u->kN;
}

/* ---- lanes -------------------------------------------------------------- */

/* One point out (written when `dst` is given, else counted). */
static void ur_pt_raw(song_unroll_t *u, pa_entry_t *dst, uint32_t x, uint16_t v) {
    if (dst && u->lbase + u->lpts < dst->pcap) {
        dst->points[u->lbase + u->lpts].tick = u->xo + x;
        dst->points[u->lbase + u->lpts].val = v;
    }
    u->lpts++;
    u->lval = v; u->lxw = x;
}

/* One point out. Flatten writing a source lane's Scale into the values
 * (u->lsc): playback scales the GLIDE, clamped, so where the scaled line
 * meets 0 or the top between two points a corner is written there too. */
static void ur_pt(song_unroll_t *u, pa_entry_t *dst, uint32_t x, uint16_t v) {
    if (!u->lsc) { ur_pt_raw(u, dst, x, v); return; }
    const pa_entry_t *e = (const pa_entry_t *)u->lsc;
    if (u->lrok && !u->lstp && x > u->lrx + 1u && v != u->lraw) {
        const int32_t pct = pa_scale_pct(e), c = e->scale_ctr1 ? (int32_t)e->scale_ctr1 - 1 : 0;
        if (pct > 0) {
            /* the raw values at which the scaled line reaches the top and 0 */
            const int32_t th[2] = { c + (int32_t)(((int64_t)(PA_VAL_MAX - c) * 100 + pct - 1) / pct),
                                    c - (int32_t)(((int64_t)c * 100) / pct) };
            /* the corner sits on the line's first tick at the limit going in,
             * its last one coming out, and holds the limit */
            int32_t xs[2]; uint16_t vs[2]; int n = 0;
            for (int k = 0; k < 2; k++) {
                const int32_t r0 = u->lraw, r1 = v, rt = th[k];
                if (rt <= 0 || rt >= PA_VAL_MAX) continue;
                const int in0 = k ? r0 <= rt : r0 >= rt, in1 = k ? r1 <= rt : r1 >= rt;   /* clamped there */
                if (in0 == in1) continue;
                const int64_t num = (int64_t)(rt - r0) * (int64_t)(x - u->lrx), den = r1 - r0;
                int64_t q = num / den;                /* (num and den share their sign: q >= 0) */
                if (in1 && q * den != num) q++;       /* going in: the first tick there */
                const int64_t xc = (int64_t)u->lrx + q;
                if (xc > (int64_t)u->lrx && xc < (int64_t)x) { xs[n] = (int32_t)xc; vs[n] = k ? 0 : PA_VAL_MAX; n++; }
            }
            if (n == 2 && xs[1] < xs[0]) {
                const int32_t q = xs[0]; xs[0] = xs[1]; xs[1] = q;
                const uint16_t w = vs[0]; vs[0] = vs[1]; vs[1] = w;
            }
            for (int k = 0; k < n; k++) if (!k || xs[k] != xs[k - 1]) ur_pt_raw(u, dst, (uint32_t)xs[k], vs[k]);
        }
    }
    u->lraw = v; u->lrx = x; u->lrok = 1;
    ur_pt_raw(u, dst, x, pa_scaled(e, v));
}

/* The lane slice [lt_a, lt_b) placed at output tick x_a, lane ticks per output
 * tick mul/div. A slice that does not continue the last one starts with what
 * played on the tick before (lt_before, read there) and then what plays from
 * here: a one-tick jump. A faster lane (mul > div) skips lane ticks between
 * output ticks, so a point between two of them is written as the values
 * playback reads on each side. */
static void ur_slice(song_unroll_t *u, const pa_entry_t *e, pa_entry_t *dst, int stepped,
                     uint32_t ws, uint32_t wl, uint32_t lt_a, uint32_t lt_b, uint32_t x_a,
                     uint32_t mul, uint32_t div, uint32_t lt_before) {
    uint16_t v;
    int lo;
    if (!u->lprev || lt_a != u->lprev_end) {
        if (u->lprev && x_a > 0 && (u->lpts == 0 || x_a - 1u > u->llast_x)
            && pa_eval_from(e, lt_before, ws, wl, stepped, &v)) ur_pt(u, dst, x_a - 1u, v);
        if (pa_eval_from(e, lt_a, ws, wl, stepped, &v)) { ur_pt(u, dst, x_a, v); u->llast_x = x_a; }
        lo = pa_lower_bound(e, lt_a + 1);
    } else {
        lo = pa_lower_bound(e, lt_a);
        if (u->lpend && (u->lpts == 0 || x_a > u->llast_x) && pa_eval_from(e, lt_a, ws, wl, stepped, &v)) {
            ur_pt(u, dst, x_a, v);
            u->llast_x = x_a;
        }
    }
    u->lpend = 0;
    if (div > 1) {
        /* a slower lane: playback reads each lane tick for `div` output ticks,
         * so the value moves in steps — written where it changes, as a
         * one-tick step (the value it held, then the new one) */
        uint16_t held, was;
        if (!pa_eval_from(e, lt_a, ws, wl, stepped, &held)) { u->lprev = 1; u->lprev_end = lt_b; return; }
        if (u->lprev && lt_a == u->lprev_end && lt_a > ws && x_a > 0
            && pa_eval_from(e, lt_a - 1u, ws, wl, stepped, &was) && was != held) {
            /* continuing, with a change on this slice's first lane tick */
            if (x_a - 1u > u->llast_x) ur_pt(u, dst, x_a - 1u, was);
            ur_pt(u, dst, x_a, held);
            u->llast_x = x_a;
        }
        for (uint32_t k = lt_a + 1; k < lt_b; k++) {
            uint16_t nv;
            if (!pa_eval_from(e, k, ws, wl, stepped, &nv) || nv == held) continue;
            const uint32_t xk = x_a + (k - lt_a) * div;
            if (xk - 1u > u->llast_x) ur_pt(u, dst, xk - 1u, held);
            ur_pt(u, dst, xk, nv);
            u->llast_x = xk;
            held = nv;
        }
        u->lprev = 1;
        u->lprev_end = lt_b;
        return;
    }
    const int hi = pa_lower_bound(e, lt_b);
    for (int k = lo; k < hi && k < (int)e->count; k++) {
        const uint64_t num = (uint64_t)(e->points[k].tick - lt_a) * div;
        if (mul <= 1 || num % mul == 0) {
            const uint32_t x = x_a + (uint32_t)(num / mul);
            ur_pt(u, dst, x, e->points[k].val);
            u->llast_x = x;
            continue;
        }
        /* between two output ticks: what playback reads on each side */
        const uint32_t xl = x_a + (uint32_t)(num / mul), xh = xl + 1u;
        const uint32_t ll = lt_a + (uint32_t)((uint64_t)(xl - x_a) * mul / div);
        const uint32_t lh = lt_a + (uint32_t)((uint64_t)(xh - x_a) * mul / div);
        if ((u->lpts == 0 || xl > u->llast_x) && pa_eval_from(e, ll, ws, wl, stepped, &v)) { ur_pt(u, dst, xl, v); u->llast_x = xl; }
        if (lh < lt_b && xh > u->llast_x && pa_eval_from(e, lh, ws, wl, stepped, &v)) { ur_pt(u, dst, xh, v); u->llast_x = xh; }
        else if (lh == lt_b) u->lpend = 1;          /* read on the next slice's first tick: written there */
    }
    u->lprev = 1;
    u->lprev_end = lt_b;
}

/* The window's last tick. The written lane is cycled with Wrap: Carry (its
 * seam is a period's, so a glide across it is right) — except where playback
 * jumps there (the next tick, ltn, does not continue the walk), and at the
 * region's end (W == R: nothing follows, and a Carry wrap would glide toward
 * the first value): there the last tick gets what playback reads on it. */
static void ur_lane_close(song_unroll_t *u, const pa_entry_t *e, pa_entry_t *dst, int stepped,
                          uint32_t ws, uint32_t wl, uint32_t ltn, uint32_t lt_last) {
    uint16_t v;
    if (!u->lprev || u->W < 2 || (u->lpts && u->llast_x >= u->W - 1u)) return;
    if (u->W < u->R && ltn == u->lprev_end) return;
    if (pa_eval_from(e, lt_last, ws, wl, stepped, &v)) { ur_pt(u, dst, u->W - 1u, v); u->llast_x = u->W - 1u; }
}

/* Start walking lane e from the region's top. */
static void ur_lane_begin(song_unroll_t *u, const clip_t *src) {
    clip_anchor_pos(src, u->pos0, &u->lstep, &u->lpp, &u->ltis);
    u->lx = 0; u->lcyc = 0; u->llast_ct = 0; u->lprev = 0; u->lprev_end = 0; u->lpts = 0;
    u->llast_x = 0; u->llast_lt = 0; u->at_def = 0; u->at_v = 0; u->lpend = 0;
}

/* Walk lane e over [0, W) a step at a time. 1 = done. */
static int ur_lane_walk(seq8_instance_t *inst, song_unroll_t *u, const clip_t *src,
                        const pa_entry_t *e, pa_entry_t *dst) {
    const seq8_track_t *tr = &inst->tracks[u->t];
    const uint32_t CT = (uint32_t)u->L * u->tps, clip_start = (uint32_t)u->ls * u->tps;
    const int stepped = pa_target_stepped(inst, e->target);
    uint32_t ws, wl, mul = 1, div = 1;
    pa_lane_window(tr, e, clip_start, CT, &ws, &wl);
    if (e->resolution) pa_rate(e->resolution, &mul, &div);
    if (u->drum && !pa_lane_cycled(tr, e)) {
        /* a drum lane with no cycle of its own plays the drum window on the
         * master clock (pa_drum_clip_tick): written out as one with a cycle */
        ws = u->dws; wl = u->dwl; mul = div = 1;
    }
    uint32_t spent = 0;
    if (pa_lane_cycled(tr, e) || u->drum) {
        /* its own window, on the song clock from the region's origin: lane
         * tick = loop_off + ((offset + x) * rate) mod loop_len, no direction */
        while (u->lx < u->W && spent++ < UR_SEG_BUDGET && wl) {
            uint32_t n = u->tps;
            if (n > u->W - u->lx) n = u->W - u->lx;
            const uint64_t a0 = ((uint64_t)u->pos0 + u->lx) * mul / div;
            const uint64_t a1 = ((uint64_t)u->pos0 + u->lx + n) * mul / div;
            for (uint64_t a = a0; a < a1; ) {
                const uint64_t wrap = (a / wl + 1) * wl, b = a1 < wrap ? a1 : wrap;
                const uint64_t dx = ((a - a0) * div + mul - 1) / mul;   /* the first output tick that reads it */
                const uint32_t x_a = u->lx + (uint32_t)dx;
                const uint64_t prev = x_a ? ((uint64_t)u->pos0 + x_a - 1u) * mul / div : 0;
                ur_slice(u, e, dst, stepped, ws, wl, ws + (uint32_t)(a % wl), ws + (uint32_t)((b - 1) % wl) + 1u,
                         x_a, mul, div, ws + (uint32_t)(prev % wl));
                a = b;
            }
            u->lx += n;
        }
        if (u->lx < u->W) return 0;
        if (wl) ur_lane_close(u, e, dst, stepped, ws, wl, ws + (uint32_t)((((uint64_t)u->pos0 + u->W) * mul / div) % wl),
                              ws + (uint32_t)((((uint64_t)u->pos0 + u->W - 1u) * mul / div) % wl));
        return 1;
    }
    while (u->lx < u->W && spent++ < UR_SEG_BUDGET) {
        const uint32_t ct0 = (uint32_t)u->lstep * u->tps + u->ltis;
        uint32_t n = u->tps - u->ltis;
        if (n > u->W - u->lx) n = u->W - u->lx;
        if (ct0 < u->llast_ct) u->lcyc++;              /* pa_playback_scan_lead's count */
        if (!e->resolution) {
            ur_slice(u, e, dst, stepped, ws, wl, ct0, ct0 + n, u->lx, 1, 1, u->llast_lt);
            u->llast_lt = ct0 + n - 1;
        } else {
            /* lane ticks run mul/div per output tick, wrapping at the window */
            const uint64_t a0 = ((uint64_t)u->lcyc * CT + ct0) * mul / div;
            const uint64_t a1 = ((uint64_t)u->lcyc * CT + ct0 + n) * mul / div;
            uint64_t a = a0;
            while (a < a1 && wl) {
                const uint64_t wrap = (a / wl + 1) * wl, b = a1 < wrap ? a1 : wrap;
                const uint64_t dx = ((a - a0) * div + mul - 1) / mul;   /* the first output tick that reads it */
                const uint32_t x_a = u->lx + (uint32_t)dx;
                const uint32_t lt_bf = dx ? ws + (uint32_t)((((uint64_t)u->lcyc * CT + ct0 + dx - 1) * mul / div) % wl) : u->llast_lt;
                ur_slice(u, e, dst, stepped, ws, wl, ws + (uint32_t)(a % wl), ws + (uint32_t)((b - 1) % wl) + 1u,
                         x_a, mul, div, lt_bf);
                a = b;
            }
            if (wl) u->llast_lt = ws + (uint32_t)((((uint64_t)u->lcyc * CT + ct0 + n - 1) * mul / div) % wl);
        }
        u->llast_ct = ct0 + n - 1;
        u->lx += n;
        u->ltis = 0;
        {
            uint16_t ns; int8_t pp; uint8_t wr;
            advance_clip_step(u->lstep, u->ls, u->L, u->dir, u->aud, u->lpp, &ns, &pp, &wr);
            u->lstep = ns; u->lpp = pp;
        }
    }
    if (u->lx < u->W) return 0;
    {   /* where the walk would go on from: the next step, with its count */
        const uint32_t ctn = (uint32_t)u->lstep * u->tps + u->ltis;
        const uint32_t cn = u->lcyc + (ctn < u->llast_ct ? 1u : 0u);
        const uint32_t ltn = e->resolution && wl ? ws + (uint32_t)((((uint64_t)cn * CT + ctn) * mul / div) % wl) : ctn;
        ur_lane_close(u, e, dst, stepped, ws, wl, ltn, u->llast_lt);
    }
    return 1;
}

/* The lane pass counts per playback cycle, and so the period (in playback
 * cycles) after which lane e plays the same again. */
static uint32_t ur_lane_period(const song_unroll_t *u, const pa_entry_t *e) {
    if (!e->resolution) return 1;
    uint32_t mul, div;
    pa_rate(e->resolution, &mul, &div);
    uint64_t d = u->cyc_decr;                         /* lane-count bumps per cycle */
    uint64_t num = d * mul % div;
    if (!num) return 1;
    /* smallest m with m * num ≡ 0 (mod div); div is a power of two */
    uint32_t m = 1;
    while ((m * num) % div && m < div) m <<= 1;
    return m;
}

/* The next lane of the source to write out, from index u->li: 1 = found. */
static int ur_next_lane(seq8_instance_t *inst, song_unroll_t *u) {
    for (; u->li < PA_MAX_ENTRIES; u->li++) {
        const pa_entry_t *e = &inst->pa_entries[u->li];
        if (e->used && e->track == u->t && e->clip == u->sc && e->count) return 1;
    }
    return 0;
}

/* ---- pad pressure ------------------------------------------------------- */

static int ur_at_tail(song_unroll_t *u, at_auto_t *da, int al);

/* One pressure point out (written when `da` is given, else counted). */
static void ur_at_pt(song_unroll_t *u, at_auto_t *da, int al, uint32_t x, uint8_t v) {
    if (da && u->lbase + u->lpts < AT_MAX_POINTS) { da->ticks[al][u->lbase + u->lpts] = u->xo + x; da->vals[al][u->lbase + u->lpts] = v; }
    u->lpts++;
    u->llast_x = x;
    u->lval = v; u->lxw = x;
}

/* Lane `al` of the source's pressure over [0, W), a step at a time, as
 * playback reads it at the clip tick: interpolated, its last value held, and
 * nothing sent before its first point (the last value sent stays). A step
 * that does not continue the one before gets what was read on the tick
 * before, then what reads from here. 1 = done. */
/* One run of source pressure ticks [sct, sct + n), written from output tick
 * u->lx: in pieces where the source's own window comes round. */
static void ur_at_piece(song_unroll_t *u, const at_auto_t *sa, int al, at_auto_t *da, uint32_t sct, uint32_t n) {
    const uint32_t aw = sa->loop_len;            /* the source's own window (an earlier Unroll's), or 0 */
    /* in pieces where the source's window comes round */
    for (uint32_t done = 0; done < n; ) {
        const uint32_t ct0 = aw ? (sct + done) % aw : sct + done;
        uint32_t pn = n - done;
        if (aw && pn > aw - ct0) pn = aw - ct0;
        const uint32_t x0 = u->lx + done;
        int def, started = 0;
        int v = at_auto_eval(sa, al, ct0, &def);
        if (!u->lprev || ct0 != u->lprev_end) {
            started = 1;                          /* the piece's first tick is written below */
            int bdef = 0, bv = u->lprev ? at_auto_eval(sa, al, u->llast_lt, &bdef) : 0;
            if (!bdef && u->at_def) { bdef = 1; bv = u->at_v; }          /* nothing read: the last sent holds */
            if (bdef && x0 > 0 && (u->lpts == 0 || x0 - 1u > u->llast_x)) ur_at_pt(u, da, al, x0 - 1u, (uint8_t)bv);
            if (!def && u->at_def) { def = 1; v = u->at_v; }
            if (def) { ur_at_pt(u, da, al, x0, (uint8_t)v); u->at_def = 1; u->at_v = (uint8_t)v; }
        }
        for (int k = 0; k < (int)sa->count[al]; k++) {
            const uint32_t pt = sa->ticks[al][k];
            if (pt < ct0 || pt >= ct0 + pn || (pt == ct0 && started)) continue;
            if (k == 0 && u->at_def && pt - ct0 + x0 > u->llast_x) ur_at_pt(u, da, al, x0 + (pt - ct0), u->at_v);
            ur_at_pt(u, da, al, x0 + (pt - ct0), sa->vals[al][k]);
            u->at_def = 1; u->at_v = sa->vals[al][k];
        }
        {   /* what the piece's last tick reads */
            int ldef; const int lv = at_auto_eval(sa, al, ct0 + pn - 1, &ldef);
            if (ldef) { u->at_def = 1; u->at_v = (uint8_t)lv; }
        }
        u->lprev = 1; u->lprev_end = ct0 + pn; u->llast_lt = ct0 + pn - 1;
        done += pn;
    }
}

static int ur_at_walk(song_unroll_t *u, const clip_t *src, const at_auto_t *sa, int al, at_auto_t *da) {
    (void)src;
    uint32_t spent = 0;
    while (u->lx < u->W && spent++ < UR_SEG_BUDGET) {
        const uint32_t sct = (uint32_t)u->lstep * u->tps + u->ltis;
        uint32_t n = u->tps - u->ltis;
        if (n > u->W - u->lx) n = u->W - u->lx;
        ur_at_piece(u, sa, al, da, sct, n);
        u->llast_ct = sct + n - 1;
        u->lx += n;
        u->ltis = 0;
        uint16_t ns; int8_t pp; uint8_t wr;
        advance_clip_step(u->lstep, u->ls, u->L, u->dir, u->aud, u->lpp, &ns, &pp, &wr);
        u->lstep = ns; u->lpp = pp;
    }
    if (u->lx < u->W) return 0;
    return ur_at_tail(u, da, al);
}

/* A drum clip's pressure: read on the drum window from the master clock
 * (pa_drum_clip_tick), not the lanes' playheads — linear runs of it. */
static int ur_at_walk_drum(song_unroll_t *u, const at_auto_t *sa, int al, at_auto_t *da) {
    uint32_t spent = 0;
    while (u->lx < u->W && spent++ < UR_SEG_BUDGET) {
        const uint32_t am = (uint32_t)(((uint64_t)u->pos0 + u->lx) % u->dwl);
        uint32_t n = u->dwl - am;
        if (n > u->W - u->lx) n = u->W - u->lx;
        ur_at_piece(u, sa, al, da, u->dws + am, n);
        u->lx += n;
    }
    if (u->lx < u->W) return 0;
    return ur_at_tail(u, da, al);
}

/* The walk's last tick: what it reads (the window's end holds; nothing glides on). */
static int ur_at_tail(song_unroll_t *u, at_auto_t *da, int al) {
    if (u->at_def && u->W > 1 && (u->lpts == 0 || u->llast_x < u->W - 1u)) ur_at_pt(u, da, al, u->W - 1u, u->at_v);
    return 1;
}

/* ---- drum regions ------------------------------------------------------- */

/* Every lane of a drum clip, folded into one number: which are owned, and
 * each owned lane's notes, length, window, step and direction. An edit to a
 * lane already written changes it (as ur_src_same notices one to the lane
 * being written). */
static uint32_t ur_drum_sig(const drum_clip_t *dc) {
    uint32_t h = SONG_FNV_SEED;
    for (int l = 0; l < DRUM_LANES; l++) {
        if (!dc || !dl_owned(dc, l)) continue;
        const clip_t *c = &dc->lane_p[l]->clip;
        const uint32_t v[6] = { (uint32_t)l, c->note_count, c->length, c->loop_start, c->ticks_per_step,
                                (uint32_t)c->playback_dir << 8 | c->playback_audio_reverse };
        for (int i = 0; i < 6; i++) h = song_fnv1a(h, v[i]);
    }
    return h;
}

/* The next owned lane of the source drum clip from `from`, or DRUM_LANES. */
static int ur_next_dlane(const drum_clip_t *dc, int from) {
    for (int l = from; l < DRUM_LANES; l++) if (dc && dl_owned(dc, l)) return l;
    return DRUM_LANES;
}

/* Lane setup: the current lane's own playback (u->R from the region). */
static void ur_lane_setup(song_unroll_t *u, const drum_lane_t *ln) {
    const clip_t *src = &ln->clip;
    u->tps = src->ticks_per_step ? src->ticks_per_step : TICKS_PER_STEP;
    u->L = src->length ? src->length : 1;
    u->ls = src->loop_start;
    u->dir = src->playback_dir; u->aud = src->playback_audio_reverse;
    u->cyc = (uint32_t)playback_cycle_steps(u->dir, u->aud, u->L) * u->tps;
    u->src_len = src->length; u->src_ls = src->loop_start; u->src_tps = src->ticks_per_step;
    u->src_nc = src->note_count;
    ur_map_cycle(u, src);
    u->R = u->Rr;
    u->k0 = u->el0 / u->cyc;
    u->kp = u->chain ? u->ce0 / u->cyc : (u->el0 + u->pre) / u->cyc;   /* passes count from the launch's cycle (a drum lane's cycle can be shorter than the offset's step) */
    u->kN = (u->pos0 + u->R - 1) / u->cyc + 1;
    u->k = u->k0;
    u->tps_out = u->tps;
    u->q = (uint8_t)clamp_i(ln->pfx_params.quantize, 0, 100);
    u->qo = (u->aud && u->dir) ? 0 : u->q;
    u->tps_out = (uint16_t)ur_uq_tps(u, u->tps);  /* exactly its span */
    if (u->tps_out != u->tps) u->qo = 0;
    ur_len(u, ln->pfx_params.note_length_mode);
    u->len_out = (u->R + u->tps_out - 1u) / u->tps_out;
    if (u->len_out < 1) u->len_out = 1;
    u->notes = 0; u->tend = 0;
}

/* Region setup for a drum region. 0 = carry on; 1 = ended (abandoned). */
static int ur_drum_setup(seq8_instance_t *inst, song_unroll_t *u) {
    seq8_track_t *tr = &inst->tracks[u->t];
    const int sc = u->sc;
    const drum_clip_t *sdc = tr->drum_clips[sc];
    const int first = ur_next_dlane(sdc, 0);
    if (first >= DRUM_LANES) { ur_abandon(inst, SONG_JOB_EMPTY); return 1; }
    /* a unique edit's copy starts at the offset itself (a link's: where its
     * chain has the clip there — the same place, its passes counted on) */
    u->el0 = u->pos0 = u->chain ? u->cel : u->off * (uint32_t)TICKS_PER_STEP; u->pre = 0; u->offn = 0;
    {
        uint32_t tps;
        pa_drum_window(tr, sc, &u->dws, &u->dwl, &tps);
        if (!u->dwl) u->dwl = (uint32_t)SEQ_STEPS_DEFAULT * TICKS_PER_STEP;
    }
    u->Rr = u->len * (uint32_t)TICKS_PER_STEP + u->pre;
    u->lane = (uint8_t)first;
    u->dsig = ur_drum_sig(sdc);
    return 0;
}

/* ---- the job ------------------------------------------------------------ */

/* The job at the head of the queue: a unique edit's copy written out
 * (SONG_JOB_UQB). 1 = finished (done or abandoned), 0 = more next block. */
static int song_unroll_run(seq8_instance_t *inst, const song_job_t *j) {
    song_t *s = &inst->song;
    song_unroll_t *u = &s->ur;
    if (!u->busy) {                               /* its turn: set up from the job */
        memset(u, 0, sizeof *u);
        u->busy = 1;
        u->t = j->t; u->sc = j->src;
        u->src_row = j->src >= CLIP_HID0 ? (uint8_t)(j->src - CLIP_HID0) : SONG_RG_NONE;
        u->start = j->start; u->len = j->len; u->off = j->off;
        /* any source (a Session slot too), into the row the edit holds for
         * it; it asks nothing of the regions */
        u->uq = 1; u->urow = j->row; u->urole = j->role; u->foff = j->foff; u->lch = j->lch;
        u->chain = j->chain; u->cel = j->cel; u->ce0 = j->ce0;
    }
    seq8_track_t *tr = &inst->tracks[u->t];
    const int sc = u->sc;
    ur_inst = inst;
    if (u->drum && !tr->drum_clips[sc]) { ur_abandon(inst, SONG_JOB_EMPTY); return 1; }
    const clip_t *src = u->drum ? &dl_r(tr->drum_clips[sc], u->lane)->clip : &tr->clips[sc];
    if (u->phase != UR_SETUP && ((u->phase != UR_LSETUP && !ur_src_same(u, src))
                                 || (u->drum && ur_drum_sig(tr->drum_clips[sc]) != u->dsig))) {
        ur_abandon(inst, SONG_JOB_EMPTY);       /* its source changed under it */
        return 1;
    }

    switch (u->phase) {
    case UR_SETUP: {
        if (tr->pad_mode == PAD_MODE_DRUM) {
            u->drum = 1;
            if (!tr->drum_clips[sc]) { ur_abandon(inst, SONG_JOB_EMPTY); return 1; }
            if (ur_drum_setup(inst, u)) return 1;
            u->phase = UR_LSETUP;
            return 0;
        }
        u->tps = src->ticks_per_step ? src->ticks_per_step : TICKS_PER_STEP;
        u->L = src->length ? src->length : 1;
        u->ls = src->loop_start;
        u->dir = src->playback_dir; u->aud = src->playback_audio_reverse;
        u->cyc = (uint32_t)playback_cycle_steps(u->dir, u->aud, u->L) * u->tps;
        if (!u->cyc) { ur_abandon(inst, SONG_JOB_EMPTY); return 1; }
        /* the copy starts at the offset itself, on its own step (ur_uq_tps); a
         * link's where its chain has the clip there (the same place, its
         * passes counted on) */
        u->el0 = u->pos0 = u->chain ? u->cel : u->off * (uint32_t)TICKS_PER_STEP; u->pre = 0; u->offn = 0;
        u->src_len = src->length; u->src_ls = src->loop_start; u->src_tps = src->ticks_per_step;
        u->src_nc = src->note_count;
        ur_map_cycle(u, src);
        {   /* the lane pass count's bumps in one playback cycle */
            uint16_t st, tis; int8_t pp; uint32_t last = 0, d = 0;
            clip_anchor_pos(src, 0, &st, &pp, &tis);
            const uint32_t steps = u->cyc / u->tps;
            for (uint32_t i = 0; i <= steps; i++) {
                const uint32_t ct = (uint32_t)st * u->tps;
                if (i && ct < last) d++;
                last = ct + u->tps - 1;
                uint16_t ns; int8_t np; uint8_t wr;
                advance_clip_step(st, u->ls, u->L, u->dir, u->aud, pp, &ns, &np, &wr);
                st = ns; pp = np;
            }
            u->cyc_decr = d;
        }
        u->R = u->len * (uint32_t)TICKS_PER_STEP + u->pre;
        u->k0 = u->el0 / u->cyc;
        u->kp = u->chain ? u->ce0 / u->cyc : (u->el0 + u->pre) / u->cyc;   /* passes count from the launch's cycle (a drum lane's cycle can be shorter than the offset's step) */
        u->kN = (u->pos0 + u->R - 1) / u->cyc + 1;
        u->k = u->k0;
        /* a unique copy of a Slicer clip with REMIX on: the remix written into
         * its notes, REMIX off in the copy (as Combine and Bake write it) — a
         * live remix is built over its clip's length, which the copy's is not */
        u->rmx = tr->pad_mode == PAD_MODE_SLICER && src->pfx_params.rmx_on;
        if (u->rmx) fl_rmx_build(inst, u->t, sc);
        /* the clip's own step size: a step's settings (ratchet spacing, Len,
         * the grid) mean what they did; the last step may run past the region
         * (a remixed clip: finer where its notes need steps of their own) */
        u->tps_out = (uint16_t)ur_uq_tps(u, u->tps);
        if (u->rmx) u->tps_out = (uint16_t)ur_rmx_tps(src, u->tps, u->tps_out, u->R);
        u->len_out = (u->R + u->tps_out - 1u) / u->tps_out;
        if (u->len_out > CLIP_CAP_MAX) { ur_abandon(inst, SONG_JOB_NOTES); return 1; }
        {   /* the clip's quantize, as its track plays it */
            play_fx_t fx;
            pfx_init_defaults(&fx);
            pfx_apply_params(&fx, &src->pfx_params);
            u->q = (uint8_t)clamp_i(fx.quantize, 0, 100);
            /* Audio style moving backwards quantizes a note's END, which a
             * forward clip cannot: there quantize is written into the
             * positions (it sounds as it did) and the written clip has none */
            u->qo = (u->aud && u->dir) ? 0 : u->q;
            if (u->tps_out != u->tps) u->qo = 0;   /* (a finer step: quantize in the positions) */
        }
        ur_len(u, src->pfx_params.note_length_mode);
        u->phase = UR_COUNT;
        return 0;
    }
    case UR_LSETUP:
        ur_lane_setup(u, dl_r(tr->drum_clips[sc], u->lane));
        if (u->len_out > CLIP_CAP_MAX) { ur_abandon(inst, SONG_JOB_NOTES); return 1; }
        u->phase = UR_COUNT;
        return 0;
    case UR_COUNT:
        if (!ur_notes(u, src, NULL)) return 0;
        {
            /* a step of storage past the written length: a note early for
             * the step after the last is stored on a step of its own (at the
             * storage's end it would round to step 0, and a partial quantize
             * would fire it mid-clip) */
            uint32_t need = u->len_out < CLIP_CAP_MAX ? u->len_out + 1u : u->len_out;
            if (u->tend) {                        /* (and its tail past the end, as Bake stores it) */
                const uint32_t tn = (u->tend + u->tps_out - 1u) / u->tps_out + 1u;
                if (tn > need) need = tn;
            }
            const uint32_t by_len = (need + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
            const uint32_t by_notes = (u->notes + MAX_NOTES_PER_CLIP - 1) / MAX_NOTES_PER_CLIP * SEQ_STEPS;
            u->cap = by_len > by_notes ? by_len : by_notes;
            if (u->cap < SEQ_STEPS) u->cap = SEQ_STEPS;
            if (u->cap > CLIP_CAP_MAX) { ur_abandon(inst, SONG_JOB_NOTES); return 1; }
        }
        /* the row the edit holds for it (locked by the feeder; a drum region: once) */
        if (!u->dst_set) {
            if (!((__atomic_load_n(&inst->hid_locked, __ATOMIC_ACQUIRE) >> u->urow) & 1u)) return 0;
            hid_row_ensure(inst, u->urow);
            song_row_release(inst, u->t, u->urow);
            u->dst_row = u->urow; u->dst_set = 1;
        }
        u->phase = UR_GROW;
        /* fall through */
    case UR_GROW: {
        const int dc = CLIP_HID0 + u->dst_row;
        if (u->drum) {
            drum_clip_t *ddc = tr->drum_clips[dc];
            if (!ddc) {                           /* the row's drum clip, from the ring (never allocated here) */
                if (!(ddc = dc_ring_take(inst))) return 0;
                __atomic_store_n(&tr->drum_clips[dc], ddc, __ATOMIC_RELEASE);
            }
            if (!u->dinit) { clip_copy(&tr->clips[dc], &tr->clips[sc]); u->dinit = 1; }   /* the clip's own settings */
            if (!dl_owned(ddc, u->lane)) {       /* a lane block only when one is spare (never taken on this thread) */
                uint32_t have = inst->lane_ring_head - inst->lane_ring_tail;
                for (lane_blk_t *b = inst->lane_free; b && have < 1; b = b->free_next) have++;
                if (have < 1) return 0;
            }
            drum_lane_t *dl = dl_w(inst, ddc, u->lane);
            if (!dl) return 0;                    /* a lane block next block */
            if (u->cap > SEQ_STEPS && (!dl->clip.ext || dl->clip.cap < u->cap)) {
                if (dl->cb_refused) { ur_abandon(inst, SONG_JOB_FULL); return 1; }
                if (!dl->cb_pending) (void)lane_grow_request(inst, u->t, dc, u->lane, u->cap);
                return 0;
            }
            const drum_lane_t *sl = dl_r(tr->drum_clips[sc], u->lane);
            clip_t *dst = &dl->clip;
            dl->pfx_params = sl->pfx_params;
            dl->pfx_params.note_length_mode = u->lenm;
            dst->ticks_per_step = u->tps_out;
            dst->length = u->len_out;
            dst->loop_start = 0;
            dst->playback_dir = 0;
            dst->playback_audio_reverse = 0;
            dst->pp_dir_state = +1;
            if (u->qo != u->q) dl->pfx_params.quantize = 0;
            memset(ur_own, 0, sizeof ur_own);
            memset(ur_cprov, 0, sizeof ur_cprov);
            u->k = u->k0;
            u->phase = UR_WRITE;
            return 0;
        }
        clip_t *dst = &tr->clips[dc];
        if (u->cap > SEQ_STEPS && (!dst->ext || dst->cap < u->cap)) {
            if (inst->cb_refused[u->t][dc]) { ur_abandon(inst, SONG_JOB_FULL); return 1; }
            if (!inst->cb_pending[u->t][dc]) clip_grow_request(inst, u->t, dc, u->cap);
            return 0;
        }
        /* the clip's settings: what is not its notes travels; it plays forward from its top */
        dst->pfx_params = src->pfx_params;
        dst->pfx_params.note_length_mode = u->lenm;
        if (u->rmx) dst->pfx_params.rmx_on = 0;   /* (written in) */
        clip_copy_program(dst, src);
        clip_copy_cond_fields(dst, src);
        dst->ticks_per_step = u->tps_out;
        dst->length = u->len_out;
        dst->loop_start = 0;
        dst->playback_dir = 0;
        dst->playback_audio_reverse = 0;
        dst->pp_dir_state = +1;                   /* (its quantize stays: the notes keep their micro-timing) */
        if (u->qo != u->q) dst->pfx_params.quantize = 0;   /* ...unless it is in the positions */
        memset(ur_own, 0, sizeof ur_own);
        memset(ur_cprov, 0, sizeof ur_cprov);
        u->k = u->k0;
        u->phase = UR_WRITE;
        return 0;
    }
    case UR_WRITE: {
        clip_t *dst = u->drum ? &tr->drum_clips[CLIP_HID0 + u->dst_row]->lane_p[u->lane]->clip
                              : &tr->clips[CLIP_HID0 + u->dst_row];
        if (!ur_notes(u, src, dst)) return 0;
        /* a Slicer note sounding otherwise than its written step: its own sound */
        if (tr->pad_mode == PAD_MODE_SLICER && !u->drum && !clip_snd_settle(dst, ur_nsnd)) { ur_abandon(inst, SONG_JOB_NOTES); return 1; }
        clip_build_steps_from_notes(dst);
        inst->note_epoch_t[u->t]++;
        if (u->drum) {                            /* the next lane, or the clip's automation */
            const int nl = ur_next_dlane(tr->drum_clips[sc], u->lane + 1);
            if (nl < DRUM_LANES) { u->lane = (uint8_t)nl; u->phase = UR_LSETUP; return 0; }
        }
        u->phase = UR_LANES_COPY;
        return 0;
    }
    case UR_LANES_COPY: {
        const int dc = CLIP_HID0 + u->dst_row;
        const int r = pa_copy_ready(inst, u->t, sc, u->t, dc);
        if (r == 0) return 0;
        if (r < 0) { ur_abandon(inst, SONG_JOB_FULL); return 1; }
        pa_copy_clip(inst, u->t, sc, u->t, dc);
        if (tr->pad_mode == PAD_MODE_AUDIO) au_copy_clip(inst, u->t, sc, u->t, dc, 0);
        if (at_auto_has_data(at_r(tr, sc))) {      /* a pressure block from the pool (the SPI thread never allocates) */
            at_auto_t *da = at_w_pool(inst, tr, dc);
            if (!da) return 0;                    /* the feeder tops the pool up: next block */
            memcpy(da, at_r(tr, sc), sizeof(at_auto_t));
        } else {
            at_clear(tr, dc);
        }
        u->li = 0;
        u->lphase = URL_COUNT;
        u->phase = UR_LANES;
        if (ur_next_lane(inst, u)) ur_lane_begin(u, src);
        return 0;
    }
    case UR_LANES: {
        const int dc = CLIP_HID0 + u->dst_row;
        while (u->li < PA_MAX_ENTRIES) {
            const pa_entry_t *e = &inst->pa_entries[u->li];
            if (!(e->used && e->track == u->t && e->clip == sc && e->count)) {
                u->li++;
                if (ur_next_lane(inst, u)) { u->lphase = URL_COUNT; ur_lane_begin(u, src); }
                continue;
            }
            pa_entry_t *d = pa_find(inst, u->t, dc, e->target);
            if (!d) { u->li++; if (ur_next_lane(inst, u)) { u->lphase = URL_COUNT; ur_lane_begin(u, src); } continue; }
            if (u->lphase == URL_COUNT) {
                if (u->lx == 0 && u->lpts == 0) {
                    uint64_t w;
                    if (u->drum && !pa_lane_cycled(tr, e)) {
                        w = u->dwl;                   /* the drum window, on the master clock */
                    } else if (pa_lane_cycled(tr, e)) {
                        /* the output ticks after which its window comes round
                         * on a whole tick (rates are powers of two) */
                        uint32_t mul = 1, div = 1;
                        if (e->resolution) pa_rate(e->resolution, &mul, &div);
                        w = (uint64_t)(e->loop_len % mul ? e->loop_len : e->loop_len / mul) * div;
                    } else {
                        w = (uint64_t)ur_lane_period(u, e) * u->cyc;
                    }
                    u->W = w && w < u->R ? (uint32_t)w : u->R;
                }
                if (!ur_lane_walk(inst, u, src, e, NULL)) return 0;
                if (u->lpts > PA_POINTS_MAX) { ur_abandon(inst, SONG_JOB_NOTES); return 1; }
                u->lneed = u->lpts;
                u->lphase = URL_GROW;
            }
            const int di = (int)(d - inst->pa_entries);
            if (u->lphase == URL_GROW) {
                if (d->pcap < u->lneed) {
                    if (inst->pg_refused[di]) { ur_abandon(inst, SONG_JOB_FULL); return 1; }
                    if (inst->pg_want[di] < u->lneed) inst->pg_want[di] = u->lneed;
                    return 0;
                }
                inst->pg_want[di] = u->lneed;         /* while it is written it is empty: not a zombie */
                const uint32_t W = u->W;
                ur_lane_begin(u, src);
                u->W = W;
                pa_lock(inst); pa_write_begin(inst);
                d->count = 0;                         /* readers see an empty lane while it is written */
                pa_write_end(inst); pa_unlock(inst);
                u->lphase = URL_WRITE;
            }
            /* URL_WRITE */
            pa_lock(inst); pa_write_begin(inst);
            const int done = ur_lane_walk(inst, u, src, e, d);
            if (done) {
                d->count = (uint16_t)(u->lpts < d->pcap ? u->lpts : d->pcap);
                d->loop_off = 0;
                d->loop_len = u->W;
                d->resolution = 0;
                d->step_ticks = 0;
                d->flags &= (uint8_t)~PA_FLAG_WRAP_RESET;   /* its own wrap is a period's seam: carry */
                /* given back (no resting value recorded) as its source is: the
                 * source's first point — not this lane's, which starts where
                 * the region entered it (pa_rest_value) */
                if (!e->rest1 && e->count) d->rest1 = (uint16_t)(pa_scaled(e, e->points[0].val) + 1u);
                d->last_sent_valid = 0;
                inst->pg_want[di] = 0;
            }
            pa_write_end(inst); pa_unlock(inst);
            if (!done) return 0;
            pa_mark_dirty(inst);
            u->li++;
            if (ur_next_lane(inst, u)) { u->lphase = URL_COUNT; ur_lane_begin(u, src); }
        }
        u->phase = UR_AT;
        u->al = 0; u->lphase = URL_COUNT;
        ur_lane_begin(u, src);
        return 0;
    }
    case UR_AT: {
        const at_auto_t *sa = at_r(tr, sc);
        at_auto_t *da = (at_auto_t *)at_r(tr, CLIP_HID0 + u->dst_row);
        while (u->al < AT_MAX_LANES) {
            if (sa->pitch[u->al] == AT_LANE_FREE || !sa->count[u->al]) { u->al++; u->lphase = URL_COUNT; ur_lane_begin(u, src); continue; }
            if (da == g_at_empty) { ur_abandon(inst, SONG_JOB_FULL); return 1; }   /* at_put made its block */
            if (u->lphase == URL_COUNT) {
                if (u->lx == 0 && u->lpts == 0) u->W = u->drum ? u->dwl : (u->cyc < u->R ? u->cyc : u->R);
                if (!(u->drum ? ur_at_walk_drum(u, sa, u->al, NULL) : ur_at_walk(u, src, sa, u->al, NULL))) return 0;
                if (u->lpts > AT_MAX_POINTS) { ur_abandon(inst, SONG_JOB_NOTES); return 1; }
                const uint32_t W = u->W;
                ur_lane_begin(u, src);
                u->W = W;
                __atomic_store_n(&da->count[u->al], 0, __ATOMIC_RELEASE);   /* empty while it is written */
                u->lphase = URL_WRITE;
            }
            if (!(u->drum ? ur_at_walk_drum(u, sa, u->al, da) : ur_at_walk(u, src, sa, u->al, da))) return 0;
            __atomic_store_n(&da->count[u->al], (uint16_t)u->lpts, __ATOMIC_RELEASE);
            u->al++; u->lphase = URL_COUNT;
            ur_lane_begin(u, src);
        }
        if (da != g_at_empty)                     /* no pressure: no block of its own, nothing to set */
            da->loop_len = at_auto_has_data(da) ? (u->drum ? u->dwl : (u->cyc < u->R ? u->cyc : u->R)) : 0;
        u->phase = UR_SWAP;
    }
    /* fall through */
    case UR_SWAP: {
        /* built: left in its held row for the edit's swap. It is the span
         * exactly, from its top: it loops (a region made longer repeats what
         * it held). An Audio clip's copy: its origin (song_au_origin), and
         * its sample in */
        if (tr->pad_mode == PAD_MODE_AUDIO) {
            const int dcl = CLIP_HID0 + u->dst_row;
            const int r = song_au_origin(inst, u->t, sc, dcl, u->off, u->len, u->foff);
            if (r == 0) return 0;
            if (r < 0) { ur_abandon(inst, SONG_JOB_FULL); return 1; }
            if (au_slot(inst, u->t, dcl)->name[0] && au_slot(inst, u->t, dcl)->state == 1) return 0;
        }
        song_uq_got(s, u->t, u->urole, 0);
        memset(u, 0, sizeof *u);
        return 1;
    }
    }
    return 1;
}

/* Track t's type is about to change. Its copies in unique regions are its
 * rows, and the conversion goes through them as through its other clips; a
 * unique edit still building a copy for it builds for the type it had, so
 * that edit ends — answering MOVED, nothing changed, its rows let go at its
 * swap. (A copy being written for it meanwhile stops on its own: its source
 * changed under it, ur_src_same / ur_drum_sig.) */
static void song_track_converting(seq8_instance_t *inst, int t) {
    song_t *s = &inst->song;
    if (!s->uq.op || !((s->uq.want >> t) & 1u)) return;
    if (!s->uq.err) s->uq.err = SONG_JOB_MOVED;
}
