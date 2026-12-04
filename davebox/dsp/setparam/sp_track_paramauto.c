/* FILE-SCOPE HANDLER for set_param()'s tN_pa_* per-parameter automation keys
 * — part of the seq8.c single translation unit; #included at FILE scope by
 * seq8_set_param.c immediately before set_param. NOT a standalone TU; never
 * compile or lint this file on its own.
 *
 * Covers: pa_set, pa_hold_write, pa_fx_move, pa_clear_key, pa_clear_step, pa_clear, pa_active,
 * pa_wrap, pa_link, pa_rest, pa_rest_move, pa_loop, pa_scale, pa_live, pa_hold, pa_live_end.
 *
 * The dispatcher holds the writer lock and the seqlock around this handler.
 *
 * ⚠ Contract: this handler CONSUMES every key whose sub-op begins "pa_",
 * returning 1 even for one it does not recognise. sp_track_misc.c, dispatched
 * after it, ends in an unconditional pfx_set catch-all — so falling through on
 * an unknown pa_ key would not be ignored, it would be MIS-HANDLED as a play-
 * effects parameter. (The deleted sp_track_ccauto had exactly this bug: it
 * returned 0 on no-match and its header claimed that was safe because nothing
 * downstream had a catch-all. Something downstream does. Do not copy that
 * shape.)
 *
 * Values are 14-bit normalized (0..PA_VAL_MAX); JS owns the mapping to and
 * from a parameter's real wire units, because only JS has the chain_params
 * metadata that defines them. */

static int sp_track_paramauto(sp_ctx_t *cx) {
    seq8_instance_t *inst = cx->inst;
    seq8_track_t *tr = cx->tr;
    const char *val = cx->val;
    int tidx = cx->tidx;
    const char *sub = cx->sub;

    if (sub[0] != 'p' || sub[1] != 'a' || sub[2] != '_') return 0;

    /* Every key below addresses (clip, target); the clip is the track's active
     * clip unless the key carried one. Parsing helpers are hand-rolled to match
     * the file family's style — no sscanf. */
    #define PA_SKIP_SPACE(p) do { while (*(p) == ' ') (p)++; } while (0)
    /* Saturating: a long digit run must not overflow into a negative or
     * wrapped value that then passes the range checks below. Values arrive from
     * JS, but a set_param key is reachable from the remote UI too. */
    #define PA_UINT(p, out) do { \
        (out) = 0; \
        while (*(p) >= '0' && *(p) <= '9') { \
            if ((out) < 100000000) (out) = (out) * 10 + (*(p) - '0'); \
            else (out) = 999999999;            /* saturate, never keep a prefix */ \
            (p)++; \
        } \
    } while (0)

    /* Read a target token: everything up to the next space. */
    #define PA_TARGET(p, buf) do { \
        int _i = 0; \
        PA_SKIP_SPACE(p); \
        while (*(p) && *(p) != ' ' && _i < PA_TARGET_LEN - 1) (buf)[_i++] = *(p)++; \
        (buf)[_i] = '\0'; \
    } while (0)

    char tgt[PA_TARGET_LEN];
    const char *p = val;

    /* pa_set: "<clip> <target> <tick> <value>" — write one point. This is both
     * the p-lock write and the live-recording write; they differ only in which
     * tick the caller names. */
    if (!strcmp(sub, "pa_set")) {
        int clip = 0, tick = 0, v = 0;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        PA_SKIP_SPACE(p); PA_UINT(p, tick);
        PA_SKIP_SPACE(p); PA_UINT(p, v);
        if (!clip_idx_ok(clip)) return 1;
        int id = pa_target_id(inst, tgt);
        if (id < 0) { inst->pa_store_full = PA_FULL_TARGETS; return 1; }
        if (!pa_may_write(inst, tidx, id)) return 1;
        pa_entry_t *e = pa_get(inst, tidx, clip, id);
        if (!e) { inst->pa_store_full = PA_FULL_ENTRIES; return 1; }
        pa_cycle_adopt_active(tr, clip, e);   /* a new drum lane: the pad it was written from */
        if (!pa_start_point(inst, tr, e, (uint16_t)(v > PA_VAL_MAX ? PA_VAL_MAX : v)) ||
            !pa_set_point(e, (uint32_t)tick, (uint16_t)v)) inst->pa_store_full = PA_FULL_POINTS;
        e->last_sent_valid = 0;   /* the knob that wrote this also moved the live value */
        pa_mark_dirty(inst);
        return 1;
    }

    /* pa_hold_write: "<clip> <target> <fromStep> <toStep> <tps> <value> <type> <rebase>"
     * — every write a held step makes (hold a step, turn a knob; press a later
     * step to stretch it). Steps are the lane's own, <tps> ticks each;
     * <toStep> below <fromStep> wraps round the lane's window. <type>:
     *   1 PUNCH — <value> held flat across the whole span, with hard edges: it
     *     jumps in from what the envelope played just before the span and jumps
     *     back out to what it played just after (a jump pair at each edge);
     *   0 POINT — one point at the span's start that the envelope glides into
     *     and out of; over several steps, a second point on the span's last
     *     tick holds it flat across them.
     * <value> -1 = the value the held step plays now (a stretch before any turn).
     * Every write of a hold is computed from the hold's BASE — the lane as it
     * was before the hold's first write (<rebase> 0 takes it, 1 builds on it) —
     * so a turn, a type flip and a stretch re-press are all the same op, and a
     * span can shrink as well as grow. A lane with no points first gets a START
     * point at its window start carrying the parameter's resting value.
     * Refused whole — the lane left as it was — when the points would not fit. */
    if (!strcmp(sub, "pa_hold_write")) {
        int clip = 0, fs = 0, ts = 0, tps = 0, v14 = 0, type = 0, rebase = 0, neg = 0;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        PA_SKIP_SPACE(p); PA_UINT(p, fs);
        PA_SKIP_SPACE(p); PA_UINT(p, ts);
        PA_SKIP_SPACE(p); PA_UINT(p, tps);
        PA_SKIP_SPACE(p); if (*p == '-') { neg = 1; p++; } PA_UINT(p, v14);
        PA_SKIP_SPACE(p); PA_UINT(p, type);
        PA_SKIP_SPACE(p); PA_UINT(p, rebase);
        if (neg) v14 = -1;
        if (v14 > PA_VAL_MAX) v14 = PA_VAL_MAX;
        if (!clip_idx_ok(clip) || tps <= 0) return 1;
        if (fs > 0xFFFF || ts > 0xFFFF || tps > 0xFFFF) return 1;   /* step x tps must not wrap 32 bits */
        int id = pa_target_id(inst, tgt);
        if (id < 0) { inst->pa_store_full = PA_FULL_TARGETS; return 1; }
        if (!pa_may_write(inst, tidx, id)) return 1;
        pa_entry_t *e = pa_get(inst, tidx, clip, id);
        if (!e) { inst->pa_store_full = PA_FULL_ENTRIES; return 1; }
        pa_cycle_adopt_active(tr, clip, e);   /* a new drum lane: the pad it was written from */
        /* What the lane holds now, put back on a refusal: held in 512 points,
         * so a lane grown past them (a long song region) is not hold-written. */
        if (e->count > PA_ENTRY_POINTS) { inst->pa_store_full = PA_FULL_POINTS; return 1; }   /* nothing changed yet */
        static pa_point_t undo[PA_ENTRY_POINTS];
        const uint16_t undo_n = e->count;
        memcpy(undo, e->points, (size_t)undo_n * sizeof(pa_point_t));
        const int base_ours = inst->pa_ext_base_valid && inst->pa_ext_base_track == tidx &&
                              inst->pa_ext_base_clip == clip && inst->pa_ext_base_target == id;
        if (rebase && base_ours) {
            memcpy(e->points, inst->pa_ext_base, (size_t)inst->pa_ext_base_count * sizeof(pa_point_t));
            e->count = inst->pa_ext_base_count;
        } else {
            memcpy(inst->pa_ext_base, e->points, (size_t)e->count * sizeof(pa_point_t));
            inst->pa_ext_base_count  = e->count;
            inst->pa_ext_base_track  = (int16_t)tidx;
            inst->pa_ext_base_clip   = (int16_t)clip;
            inst->pa_ext_base_target = (int16_t)id;
            inst->pa_ext_base_valid  = 1;
        }
        uint32_t ws = 0, wl = 0, st = 0;
        if (!pa_export_window(tr, e, &ws, &wl, &st) || !wl) goto refuse;
        const uint32_t we = ws + wl;                     /* one past the window */
        const uint32_t from = (uint32_t)fs * (uint32_t)tps;
        if (from < ws || from >= we || (uint32_t)ts * (uint32_t)tps < ws) goto refuse;
        uint32_t to = ((uint32_t)ts + 1) * (uint32_t)tps - 1;
        if (to >= we) to = we - 1;
        const int wrap = ts < fs;
        const int stepped = pa_target_stepped(inst, (uint16_t)id);
        /* The held step's value as it plays, on the base: what a stretch carries
         * before any turn. A held step on a lane with nothing to carry and no
         * value given writes nothing — but a stretch shortened back to the held
         * step with no value is just the base, put back. */
        if (v14 < 0) {
            uint16_t now = 0;
            if (fs == ts) goto done;
            if (!pa_eval_from(e, from, ws, wl, stepped, &now)) goto refuse;
            v14 = now;
        }
        /* The lane's own (raw) value; its Scale applies when it plays. */
        const uint16_t v = (uint16_t)v14;
        if (!pa_start_point(inst, tr, e, v)) goto full;   /* before evaluating: the punch jumps in from rest */
        /* The span as one or two segments of the window, and the tick after
         * each — wrapping to the window start. */
        uint32_t sf[2], se[2], af[2];
        sf[0] = from; se[0] = wrap ? we - 1 : to;
        sf[1] = ws;   se[1] = to;
        const int nseg = wrap ? 2 : 1;
        for (int s = 0; s < nseg; s++) af[s] = se[s] + 1 >= we ? ws : se[s] + 1;
        /* The envelope at the edges, read BEFORE anything moves. */
        uint16_t v_in = 0, v_out = 0;
        const uint32_t exit_t = af[nseg - 1];
        const int whole = exit_t == from;               /* the span IS the window */
        pa_eval_before(e, from, ws, wl, stepped, &v_in);
        pa_eval_from(e, exit_t, ws, wl, stepped, &v_out);
        for (int s = 0; s < nseg; s++) pa_clear_owned(e, sf[s], se[s], af[s]);
        if (whole) {
            pa_clear_range(e, ws, we - 1);
            if (!pa_set_point(e, ws, v)) goto full;
        } else if (type == 1) {
            if (!pa_set_pair(e, from, v_in, v)) goto full;
            if (wrap && !pa_set_point(e, ws, v)) goto full;
            if (!pa_set_pair(e, exit_t, v, v_out)) goto full;
        } else {
            int i0;
            if ((pa_at(e, from, &i0) ? !pa_set_second(e, from, v)
                                     : !pa_set_point(e, from, v))) goto full;
            if (wrap && !pa_set_point(e, ws, v)) goto full;
            if (fs != ts && to != from && !pa_set_point(e, to, v)) goto full;
        }
    done:
        e->last_sent_valid = 0;   /* the knob that wrote this also moved the live value */
        pa_mark_dirty(inst);
        return 1;
    full:
        inst->pa_store_full = PA_FULL_POINTS;
    refuse:
        memcpy(e->points, undo, (size_t)undo_n * sizeof(pa_point_t));
        e->count = undo_n;
        e->last_sent_valid = 0;
        return 1;
    }

    /* pa_live: "<target> <value>" — a knob under a hand moved to <value>. The
     * store decides what that means from its own flags: recording, it is
     * written along the playhead until release; otherwise it overrides, and
     * playback resumes on release. Addresses the track's ACTIVE clip, because
     * the playhead is there. */
    if (!strcmp(sub, "pa_live")) {
        int v = 0;
        PA_TARGET(p, tgt);
        PA_SKIP_SPACE(p); PA_UINT(p, v);
        int id = pa_target_id(inst, tgt);
        if (id < 0) { inst->pa_store_full = PA_FULL_TARGETS; return 1; }
        if (!pa_may_write(inst, tidx, id)) return 1;
        if (v > PA_VAL_MAX) v = PA_VAL_MAX;
        pa_live_set(inst, tr, tidx, id, (uint16_t)v, 0);
        /* Not recording, and the playing clip does not automate it: the knob
         * is simply where the parameter rests (Josh, 2026-10-21: "resting value
         * can only be set during playback if the clip isn't playing back
         * automation of that parameter"). Only for a parameter this track
         * automates somewhere — the others have no resting value to keep. */
        if (!(tr->recording && inst->playing) && pa_owner_of(inst, id) == tidx) {
            const pa_entry_t *d = pa_find(inst, tidx, (int)tr->active_clip, id);
            if (!(d && d->count && (d->flags & PA_FLAG_ACTIVE)) &&
                !(((inst->pa_knob_valid >> id) & 1u) && inst->pa_knob[id] == (uint16_t)v)) {
                inst->pa_knob[id] = (uint16_t)v;
                inst->pa_knob_valid |= 1ull << id;
                pa_mark_dirty(inst);
            }
        }
        return 1;
    }

    /* pa_hold: "<target>" — a hand is on the knob dialling a LOCK. Playback
     * leaves the target alone until pa_live_end, and nothing is recorded:
     * the lock write is the whole of what the gesture means. Without this
     * the playhead keeps re-asserting the automation value underneath the
     * hand — the value jumps away mid-dial. */
    if (!strcmp(sub, "pa_hold")) {
        PA_TARGET(p, tgt);
        int id = pa_target_id(inst, tgt);
        if (id < 0) { inst->pa_store_full = PA_FULL_TARGETS; return 1; }
        pa_live_set(inst, tr, tidx, id, 0, 1);
        return 1;
    }

    /* pa_live_end: "<target>" — the hand is off. */
    if (!strcmp(sub, "pa_live_end")) {
        PA_TARGET(p, tgt);
        int id = pa_target_id(inst, tgt);
        if (id >= 0) pa_live_end(inst, tidx, (int)tr->active_clip, id);
        return 1;
    }

    /* pa_capture_commit: "<clip>" — the Capture tap (plan 6e). Every knob
     * sweep heard on this track while Record was OFF becomes real automation
     * in the clip it was heard in. Consumes the capture buffer. */
    if (!strcmp(sub, "pa_capture_commit")) {
        /* as tN_capture_commit: a copy or a link only as Record takes it
         * (song_capture_ok), never clamped onto a Session clip */
        int c = my_atoi(val);
        if (!song_capture_ok(inst, tidx, c)) { pa_cap_clear(inst, tidx); return 1; }
        if (pa_cap_commit(inst, tidx, c))
            seq8_ilog(inst, "SEQ8 pa capture: commit");
        return 1;
    }

    /* pa_capture_clear — drop this track's captured sweeps (Shift+Capture,
     * alongside the note ring's own tN_capture_clear). */
    if (!strcmp(sub, "pa_capture_clear")) {
        pa_cap_clear(inst, tidx);
        return 1;
    }

    /* THE RESTING VALUE (pa_knob): where the parameter sits whenever no clip's
     * automation drives it — Stop, and every clip on the track without a lane
     * for it. Per parameter, not per clip: it is the track's sound.
     *
     * pa_rest: "<clip> <target> <value>" — the knob's value just before a
     * gesture first wrote automation. Seeds the resting value when the
     * parameter has none yet (it is the start point every new lane carries);
     * never moves one that exists, or it would take whatever the automation
     * happened to be playing.
     * pa_rest_move: "<clip> <target> <value>" — the knob turned by hand. The
     * un-automated knob position IS the resting value, so it follows the hand —
     * but only while nothing automates the parameter: while the track's
     * playing clip drives it (Josh, 2026-10-21: "resting value can only be set
     * during playback if the clip isn't playing back automation of that
     * parameter"), the turn is an override and the resting value stays, and
     * while the track records the turn is automation, which starts from the
     * rest it had. Sent at a playing gesture's end with where the hand left
     * the knob (ui_automation endGesture). Creates nothing: a parameter that
     * was never automated has no resting value. */
    if (!strcmp(sub, "pa_rest") || !strcmp(sub, "pa_rest_move")) {
        const int move = sub[7] == '_';
        int clip = 0, v = 0;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        PA_SKIP_SPACE(p); PA_UINT(p, v);
        if (!clip_idx_ok(clip)) return 1;
        if (v > PA_VAL_MAX) v = PA_VAL_MAX;
        int id = move ? pa_target_lookup(inst, tgt) : pa_target_id(inst, tgt);
        if (id < 0) { if (!move) inst->pa_store_full = PA_FULL_TARGETS; return 1; }
        const uint64_t bit = 1ull << id;
        if (!move) {
            if (inst->pa_knob_valid & bit) return 1;
        } else if (inst->playing) {
            const pa_entry_t *d = pa_find(inst, tidx, (int)tr->active_clip, id);
            if (d && d->count && (d->flags & PA_FLAG_ACTIVE)) return 1;   /* driven: an override */
            if (tr->recording) return 1;      /* recorded: the lane starts at the rest it had */
        }
        if ((inst->pa_knob_valid & bit) && inst->pa_knob[id] == (uint16_t)v) return 1;
        inst->pa_knob[id] = (uint16_t)v;
        inst->pa_knob_valid |= bit;
        pa_mark_dirty(inst);
        return 1;
    }

    /* pa_fx_move: "<scope> <from> <to>" — an insert-FX REORDER moved position
     * `from` to `to` (1-based) on a track chain (scope = its slot number) or a
     * bus (scope = "master_fx:", "send_fx:a:", "move_fx:N:"); targets on those
     * positions follow their modules (pa_retarget_fx). The track prefix of the
     * key is irrelevant: the target table is the project's. */
    if (!strcmp(sub, "pa_fx_move")) {
        char scope[32]; int n = 0, from = 0, to = 0;
        PA_SKIP_SPACE(p);
        while (*p && *p != ' ' && n < (int)sizeof(scope) - 1) scope[n++] = *p++;
        scope[n] = '\0';
        PA_SKIP_SPACE(p); PA_UINT(p, from);
        PA_SKIP_SPACE(p); PA_UINT(p, to);
        if (pa_retarget_fx(inst, scope, from, to) > 0) pa_mark_dirty(inst);
        return 1;
    }

    /* pa_clear_key: "<clip> <target>" — Delete + knob touch. Removes ALL of
     * that parameter's automation in the clip, locks and recorded alike. */
    if (!strcmp(sub, "pa_clear_key")) {
        int clip = 0;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        if (!clip_idx_ok(clip)) return 1;
        pa_entry_t *e = pa_find(inst, tidx, clip, pa_target_id(inst, tgt));
        if (e) { pa_entry_retire(inst, e); pa_mark_dirty(inst); }   /* and back to rest */
        return 1;
    }

    /* pa_clear_points: "<clip> <target>" — the AUTOMATION bank's Clear
     * (Josh, 2026-09-25): every point of that lane goes, the lane STAYS —
     * listed, saved, its Loop / cycle, Rate, Scale, Mode, Smooth, Wrap, Link
     * and Active kept — so new automation can be recorded or locked into it.
     * The parameter goes back to rest, as a Delete puts it. */
    if (!strcmp(sub, "pa_clear_points")) {
        int clip = 0;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        if (!clip_idx_ok(clip)) return 1;
        pa_entry_t *e = pa_find(inst, tidx, clip, pa_target_id(inst, tgt));
        if (e && pa_entry_live(e)) {
            e->count = 0;
            e->flags |= PA_FLAG_KEEP;
            e->last_sent_valid = 0;
            pa_mark_release(inst, e);
            pa_mark_dirty(inst);
        }
        return 1;
    }

    /* pa_add: "<clip> <target>" — the AUTOMATION list's "+ Add lane": an
     * EMPTY lane (PA_FLAG_KEEP), listed and saved before anything is written
     * into it, so its settings can be chosen first. A lane already there is
     * left as it is; a target another track owns is refused (the conflict is
     * flagged, as any write's is). A drum lane takes the active pad's cycle. */
    if (!strcmp(sub, "pa_add")) {
        int clip = 0;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        if (!clip_idx_ok(clip) || !tgt[0]) return 1;
        int id = pa_target_id(inst, tgt);
        if (id < 0) { inst->pa_store_full = PA_FULL_TARGETS; return 1; }
        if (!pa_may_write(inst, tidx, id)) return 1;
        pa_entry_t *e = pa_get(inst, tidx, clip, id);
        if (!e) { inst->pa_store_full = PA_FULL_ENTRIES; return 1; }
        if (pa_entry_live(e)) return 1;
        pa_cycle_adopt_active(tr, clip, e);
        e->flags |= PA_FLAG_KEEP | PA_FLAG_ACTIVE;   /* a deleted lane re-added plays */
        pa_mark_dirty(inst);
        return 1;
    }

    /* pa_clear_step: "<clip> <from> <to>" — Delete + step. Clears EVERY
     * parameter's points in that step (the points it OWNS, pa_clear_owned:
     * never a neighbour's half of a jump pair), which is the one-gesture
     * meaning of "delete what is automated here". A lone edge left on the
     * envelope's line is swept away, so deleting a punch gives back the
     * envelope it was punched into. */
    if (!strcmp(sub, "pa_clear_step")) {
        int clip = 0, from = 0, to = 0;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_SKIP_SPACE(p); PA_UINT(p, from);
        PA_SKIP_SPACE(p); PA_UINT(p, to);
        if (!clip_idx_ok(clip) || to < from) return 1;
        for (int i = 0; i < PA_MAX_ENTRIES; i++) {
            pa_entry_t *e = &inst->pa_entries[i];
            if (!e->used || e->track != tidx || e->clip != clip) continue;
            const int had = e->count;
            uint32_t ws = 0, wl = 0, st = 0, after = (uint32_t)to + 1;
            if (pa_export_window(tr, e, &ws, &wl, &st) && wl && after >= ws + wl) after = ws;
            pa_clear_owned(e, (uint32_t)from, (uint32_t)to, after);
            const int stepped = pa_target_stepped(inst, e->target);
            pa_sweep_redundant(e, (uint32_t)from, stepped);
            pa_sweep_redundant(e, after, stepped);
            /* Nothing left to play: back to rest. A lane that was already
             * empty (cleared and kept) is left as it is. */
            if (had && !e->count) pa_entry_retire(inst, e);
        }
        pa_mark_dirty(inst);
        return 1;
    }

    /* pa_clear: "<clip>" — every parameter's automation in the clip. */
    /* pa_midi_out: "<target> <val14>" — a MIDI target's value sent NOW (a
     * macro or mix knob turned; the store is not involved). CC / at / pb. */
    if (!strcmp(sub, "pa_midi_out")) {
        int v = 0, cc = 0;
        PA_TARGET(p, tgt);
        PA_SKIP_SPACE(p); PA_UINT(p, v);
        if (!pa_target_is_midi(tgt, &cc)) return 1;
        pa_emit_midi(tr, cc, (uint16_t)(v < 0 ? 0 : v > 16383 ? 16383 : v));
        return 1;
    }
    if (!strcmp(sub, "pa_clear")) {
        int clip = 0;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        if (!clip_idx_ok(clip)) return 1;
        pa_clear_track_clip(inst, tidx, clip);
        pa_mark_dirty(inst);
        return 1;
    }

    /* pa_active: "<clip> <target> <0|1>" — Mute + knob touch. Deactivate keeps
     * the automation and stops playing it; the parameter returns to rest. */
    if (!strcmp(sub, "pa_active")) {
        int clip = 0, on = 0;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        PA_SKIP_SPACE(p); PA_UINT(p, on);
        if (!clip_idx_ok(clip)) return 1;
        pa_entry_t *e = pa_find(inst, tidx, clip, pa_target_id(inst, tgt));
        if (e) {
            if (on) { e->flags |= PA_FLAG_ACTIVE; e->last_sent_valid = 0; }   /* playback re-asserts */
            else    { e->flags &= (uint8_t)~PA_FLAG_ACTIVE; pa_mark_release(inst, e); }
            pa_mark_dirty(inst);
        }
        return 1;
    }

    /* pa_wrap: "<clip> <target> <reset>" — Wrap: Carry (0) glides from the
     * lane's last point into its start across the loop end; Reset (1, a new
     * lane's default) holds the last value to the loop end, then jumps. */
    if (!strcmp(sub, "pa_wrap")) {
        int clip = 0, reset = 0;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        PA_SKIP_SPACE(p); PA_UINT(p, reset);
        if (!clip_idx_ok(clip)) return 1;
        pa_entry_t *e = pa_find(inst, tidx, clip, pa_target_id(inst, tgt));
        if (e) {
            if (reset) e->flags |= PA_FLAG_WRAP_RESET; else e->flags &= (uint8_t)~PA_FLAG_WRAP_RESET;
            pa_mark_dirty(inst);
        }
        return 1;
    }

    /* pa_link: "<clip> <target> <linked>" — Link: On (1, the default) or Off
     * (0): whether the lane moves when its clip's notes move (plan 6c). */
    if (!strcmp(sub, "pa_link")) {
        int clip = 0, linked = 1;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        PA_SKIP_SPACE(p); PA_UINT(p, linked);
        if (!clip_idx_ok(clip)) return 1;
        pa_entry_t *e = pa_find(inst, tidx, clip, pa_target_id(inst, tgt));
        if (e) {
            if (linked) e->flags &= (uint8_t)~PA_FLAG_UNLINKED; else e->flags |= PA_FLAG_UNLINKED;
            pa_mark_dirty(inst);
        }
        return 1;
    }

    /* pa_view: "<clip> <target>" — the lane selected on the AUTOMATION bank,
     * whose current position state_snapshot reports for its playhead; "-"
     * views nothing. A lookup, never an intern: viewing must not create a
     * target. The slot is written LAST so the audio thread never pairs a new
     * slot with a stale target. */
    if (!strcmp(sub, "pa_view")) {
        tr->pa_view_slot = 0;
        tr->pa_view_target = 0;
        tr->pa_view_lt = -1;
        PA_SKIP_SPACE(p);
        if (*p == '-' || !*p) return 1;
        int clip = 0;
        PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        if (!clip_idx_ok(clip)) return 1;
        const int id = pa_target_lookup(inst, tgt);
        if (id < 0) return 1;
        pa_entry_t *e = pa_find(inst, tidx, clip, id);
        if (!e) return 1;
        tr->pa_view_target = (uint16_t)(id + 1);
        tr->pa_view_slot = (uint16_t)((e - inst->pa_entries) + 1);
        return 1;
    }

    /* pa_loop: "<clip> <target> <len> <off> <res> [<step>]" — the lane's own
     * loop window and rate; the optional 6th token its step in ticks (a drum
     * lane's cycle unit). On a DRUM track a lane always has a cycle, so len 0
     * — "follow the clip" on a melodic lane — means MATCH THE ACTIVE PAD: the
     * pad's start, length and step become the lane's cycle. */
    if (!strcmp(sub, "pa_loop")) {
        int clip = 0, len = 0, off = 0, res = 0, st = -1;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        PA_SKIP_SPACE(p); PA_UINT(p, len);
        PA_SKIP_SPACE(p); PA_UINT(p, off);
        PA_SKIP_SPACE(p); PA_UINT(p, res);
        PA_SKIP_SPACE(p);
        if (*p >= '0' && *p <= '9') { PA_UINT(p, st); }
        if (!clip_idx_ok(clip)) return 1;
        pa_entry_t *e = pa_find(inst, tidx, clip, pa_target_id(inst, tgt));
        if (e) {
            e->resolution = (uint16_t)res;
            if (tr->pad_mode == PAD_MODE_DRUM && len == 0) {
                e->loop_len = 0;
                pa_cycle_adopt_active(tr, clip, e);
            } else {
                if (off < 0) off = 0;
                if (len < 0) len = 0;
                if ((uint64_t)off + (uint64_t)len > PA_TICK_MAX) len = (int)(PA_TICK_MAX - (uint32_t)off);
                e->loop_len   = (uint32_t)len;
                e->loop_off   = (uint32_t)off;
                if (st >= 0) e->step_ticks = (uint32_t)st;
            }
            pa_mark_dirty(inst);
        }
        return 1;
    }

    /* pa_scale: "<clip> <target> <pct> [<centre14>]" — the lane's scale,
     * 0..200 %, applied at playback and export; the points stay as recorded.
     * The optional 4th token names a BIPOLAR parameter's centre (14-bit): the
     * lane then scales its distance from that centre. Absent = the lane keeps
     * whatever centre it had (none, for a unipolar parameter). */
    if (!strcmp(sub, "pa_scale")) {
        int clip = 0, pct = 100, ctr = -1;
        PA_SKIP_SPACE(p); PA_UINT(p, clip);
        PA_TARGET(p, tgt);
        PA_SKIP_SPACE(p); PA_UINT(p, pct);
        PA_SKIP_SPACE(p);
        if (*p >= '0' && *p <= '9') { PA_UINT(p, ctr); }
        if (!clip_idx_ok(clip)) return 1;
        if (pct < PA_SCALE_MIN) pct = PA_SCALE_MIN;
        if (pct > PA_SCALE_MAX) pct = PA_SCALE_MAX;
        pa_entry_t *e = pa_find(inst, tidx, clip, pa_target_id(inst, tgt));
        if (e) {
            e->scale_off = (int8_t)(pct - 100);
            if (ctr >= 0) e->scale_ctr1 = (uint16_t)((ctr > PA_VAL_MAX ? PA_VAL_MAX : ctr) + 1);
            e->last_sent_valid = 0;          /* playback re-asserts at the new scale */
            pa_mark_dirty(inst);
        }
        return 1;
    }

    #undef PA_SKIP_SPACE
    #undef PA_UINT
    #undef PA_TARGET

    /* An unrecognised pa_ key is consumed, not passed on — see the header. */
    return 1;
}
