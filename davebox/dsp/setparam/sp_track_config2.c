/* FILE-SCOPE HANDLER for set_param()'s tN_ clip-resolution / track-type /
 * track-arp keys -- part of the seq8.c single translation unit; #included at
 * FILE scope by seq8_set_param.c (immediately before set_param), NOT a
 * standalone TU; never compile or lint this file on its own. Fifth Stage B
 * handler (phase 4B group 5): the former mid-function segment is now a real
 * static int sp_track_config2(sp_ctx_t *).
 * Covers tN_ track keys: clip_resolution, clip_resolution_zoom, pad_octave,
 * transpose,
 * pad_mode, convert_to_drum, convert_to_melodic, convert_to_conduct, tarp_on,
 * tarp_style, tarp_rate, tarp_octaves, tarp_gate, tarp_steps_mode,
 * track_vel_override, tarp_step_vel, tarp_step_int, tarp_step_loop_len,
 * tarp_reset, tarp_latch, tarp_clear_latched, tarp_sync, tarp_retrigger.
 * See also sp_track_config.c (xpose/launch_clip/stop_at_end/deactivate/mute/
 * solo/channel/route/track_looper -- the other config-flavored keys).
 * Returns 1 when it handled the key (caller returns), 0 to fall through to
 * the sibling tN_ handlers. The tN_ guard and the tidx/sub/tr locals live in
 * the parent dispatcher now (seq8_set_param.c). */
static int sp_track_config2(sp_ctx_t *cx) {
    seq8_instance_t *inst = cx->inst;
    const char *val = cx->val;
    int tidx = cx->tidx;
    seq8_track_t *tr = cx->tr;
    const char *sub = cx->sub;

    if (!strcmp(sub, "clip_resolution")) {
        if (tr->recording) return 1;
        int idx = clamp_i(my_atoi(val), 0, 5);
        uint16_t new_tps = TPS_VALUES[idx];
        clip_t *cl = &tr->clips[tr->active_clip];
        uint16_t old_tps = cl->ticks_per_step;
        if (new_tps == old_tps) return 1;
        /* Rescale all notes proportionally */
        { uint32_t gmax_res = (uint32_t)cl->cap * new_tps;
          if (gmax_res > 65535) gmax_res = 65535;
          uint16_t ni;
          for (ni = 0; ni < cl->note_count; ni++) {
              note_t *n = &cl->notes[ni];
              n->tick = (uint32_t)((uint64_t)n->tick * new_tps / old_tps);
              uint32_t new_gate = (uint32_t)((uint64_t)n->gate * new_tps / old_tps);
              if (new_gate < 1) new_gate = 1;
              if (new_gate > gmax_res) new_gate = gmax_res;
              n->gate = (uint16_t)new_gate;
          }
        }
        pa_link_scale(inst, tidx, (int)tr->active_clip, 0, 0, new_tps, old_tps);   /* Note link: every tick, from 0 */
        cl->ticks_per_step = new_tps;
        /* Rescale current playback position */
        if (old_tps > 0)
            tr->tick_in_step = (uint32_t)((uint64_t)tr->tick_in_step * new_tps / old_tps);
        if (tr->tick_in_step >= new_tps) tr->tick_in_step = 0;
        /* Rebuild step arrays from rescaled notes */
        clip_build_steps_from_notes(cl);
        inst->state_dirty = 1;
        rui_mark_rec(inst, tr, tidx, (int)tr->active_clip);   /* rui_clip notes/tps */
        return 1;
    }

    if (!strcmp(sub, "clip_resolution_zoom")) {
        if (tr->recording) return 1;
        int idx = clamp_i(my_atoi(val), 0, 5);
        uint16_t new_tps = TPS_VALUES[idx];
        clip_t *cl = &tr->clips[tr->active_clip];
        uint16_t old_tps = cl->ticks_per_step;
        if (new_tps == old_tps) return 1;
        /* Like every clip transform, Zoom needs the loop at step 1 (CROP
         * FIRST); the window scaling below stays for the loop it then has. */
        if (cl->loop_start) return 1;
        /* The loop window keeps its TIME too (Josh, 2026-09-26: a zoom on a
         * loop that did not start on page one played past it): its start is
         * counted in steps, so it scales with them. A start between two of the
         * new steps goes back to the step before it, and the length still
         * reaches the old end, so the new window covers the old one. A window
         * that would pass step 256 refuses. */
        uint32_t ls_ticks  = (uint32_t)cl->loop_start * (uint32_t)old_tps;
        uint32_t end_ticks = ls_ticks + (uint32_t)cl->length * (uint32_t)old_tps;
        uint32_t new_ls32  = ls_ticks / new_tps;
        uint32_t new_len32 = (end_ticks + (uint32_t)new_tps - 1) / (uint32_t)new_tps - new_ls32;
        if (new_len32 < 1 || new_ls32 + new_len32 > cl->cap) return 1;
        /* Every note keeps its absolute tick, so automation (Note link) has
         * nothing to follow here. */
        uint32_t abs_clip_tick = (uint32_t)tr->current_step * (uint32_t)old_tps + tr->tick_in_step;
        cl->ticks_per_step = new_tps;
        cl->length = (uint16_t)new_len32;
        cl->loop_start = (uint16_t)new_ls32;
        tr->current_step = (uint16_t)(abs_clip_tick / (uint32_t)new_tps);
        tr->tick_in_step  = abs_clip_tick % (uint32_t)new_tps;
        {
            uint16_t _le = (uint16_t)(cl->loop_start + cl->length);
            if (tr->current_step < cl->loop_start || tr->current_step >= _le) {
                tr->current_step = cl->loop_start;
                tr->tick_in_step = 0;
            }
        }
        clip_build_steps_from_notes(cl);
        inst->state_dirty = 1;
        rui_mark_rec(inst, tr, tidx, (int)tr->active_clip);   /* rui_clip notes/tps/len */
        return 1;
    }

    /* tN_pad_octave / tN_pad_mode */
    if (!strcmp(sub, "pad_octave")) {
        tr->pad_octave = (uint8_t)clamp_i(my_atoi(val), 0, 8);
        return 1;
    }
    /* tN_transpose — the track's own semitone offset on everything it plays.
     * Distinct from pad_octave above, which moves only what the PADS produce
     * (Move-parity performance control) and leaves sequenced notes alone. */
    if (!strcmp(sub, "transpose")) {
        tr->transpose = (int8_t)clamp_i(my_atoi(val), -24, 24);
        inst->state_dirty = 1;   /* persisted (seq8_state.c) */
        return 1;
    }
    if (!strcmp(sub, "pad_mode")) {
        uint8_t new_mode = (uint8_t)clamp_i(my_atoi(val), 0, 1);
        const int kind_changes = pad_mode_sampled(tr->pad_mode)
                              || (new_mode == PAD_MODE_DRUM) != (tr->pad_mode == PAD_MODE_DRUM);
        /* a conversion running on it (a clip a block) finishes first */
        if (inst->cv[tidx].run && !inst->cv_run) return 1;
        /* its kind does not change while the transport runs (tN_convert_ready -2) */
        if (kind_changes && inst->playing && !inst->cv_run) { inst->cv[tidx].state = -2; return 1; }
        /* A drum track's drum clips come from the ring the feeder fills (the
         * audio thread allocates none): short of them, it waits (conv_step) */
        if (new_mode == PAD_MODE_DRUM && tr->pad_mode != PAD_MODE_DRUM && !inst->cv_run
            && !drum_clips_take(inst, tr)) {
            inst->cv[tidx].kind = CV_PADDRUM;
            inst->cv[tidx].defer = 1;
            inst->cv[tidx].state = 0;
            snprintf(inst->cv[tidx].val, sizeof inst->cv[tidx].val, "%s", val);
            return 1;
        }
        /* its kind changes now: a unique copy being built for it ends (MOVED) */
        if (kind_changes) song_track_converting(inst, tidx);
        /* Leaving Audio or a Slicer goes the convert's way: the samples let go. */
        if (pad_mode_sampled(tr->pad_mode)) convert_track_from_audio(inst, tidx);
        else if (new_mode != PAD_MODE_DRUM && tr->pad_mode == PAD_MODE_DRUM)
            drum_clips_reset(inst, tr);  /* clear-and-keep: snapshot may read concurrently */
        /* leaving the Conductor role (as every conversion away from it does) */
        if (tr->pad_mode == PAD_MODE_CONDUCT && inst->conductor_track == tidx) {
            inst->conductor_track = -1;
            conductor_clear_offset(inst);
            inst->state_dirty = 1;
        }
        tr->pad_mode = new_mode;
        tarp_silence(inst, tr);
        rui_mark_rec(inst, tr, tidx, (int)tr->active_clip);   /* melodic vs drum view */
        return 1;
    }
    /* tN_convert_prep <kind>: the memory converting to <kind> will need (the
     * drum clips and lanes, a grown clip's lanes, a melodic clip merged from
     * grown lanes) asked for now; tN_convert_ready says when it is in
     * (seq8_convert.c, conv_*). What an earlier prep of another kind took
     * goes back first. */
    if (!strcmp(sub, "convert_prep")) {
        const int k = conv_kind(val);
        if (inst->cv[tidx].run) return 1;        /* converting: nothing else asked meanwhile */
        if (inst->cv[tidx].kind && inst->cv[tidx].kind != k) conv_release(inst, tidx);
        conv_session(inst, tidx);               /* counted again, a refusal asked again */
        inst->cv[tidx].kind = (uint8_t)k;
        inst->cv[tidx].defer = 0;
        inst->cv[tidx].state = (int8_t)(k ? 0 : 1);
        if (k) { int32_t w = CONV_ASK_WORK; conv_advance(inst, tidx, &w); }   /* (the rest: conv_step) */
        return 1;
    }
    /* tN_convert_cancel: the UI gave up on a conversion it asked ahead for
     * (its wait timed out, or it will not convert after all): what it took
     * goes back. A conversion already running finishes. */
    if (!strcmp(sub, "convert_cancel")) {
        if (inst->cv[tidx].run || !inst->cv[tidx].kind) return 1;
        conv_release(inst, tidx);
        conv_forget(inst, tidx);
        return 1;
    }
    /* A conversion goes through the track's copies in unique song regions as
     * through its other clips (they are its rows); a copy still being built
     * for it, for the type it had, ends once the conversion is taken
     * (song_track_converting, in conv_advance: MOVED). */
    if (!strncmp(sub, "convert_to_", 11)) {
        const char *to = sub + 11;
        const int same = (!strcmp(to, "drum") && tr->pad_mode == PAD_MODE_DRUM)
                      || (!strcmp(to, "melodic") && tr->pad_mode == PAD_MODE_MELODIC_SCALE)
                      || (!strcmp(to, "conduct") && tr->pad_mode == PAD_MODE_CONDUCT)
                      || (!strcmp(to, "audio") && tr->pad_mode == PAD_MODE_AUDIO)
                      || (!strcmp(to, "slicer") && tr->pad_mode == PAD_MODE_SLICER);
        const int k = conv_kind(to);
        if (!inst->cv_run && k && !same) {
            /* one at a time: a conversion running on it finishes first */
            if (inst->cv[tidx].run) return 1;
            /* the Conductor role taken by another track: the UI reads
             * conductor_track back and says so; nothing converts */
            if (k == CV_CONDUCT && inst->conductor_track >= 0 && inst->conductor_track != tidx) return 1;
            /* never while the transport runs: refused, said by tN_convert_ready */
            if (inst->playing) {
                if (inst->cv[tidx].kind) conv_release(inst, tidx);
                conv_forget(inst, tidx);
                inst->cv[tidx].state = -2;
                return 1;
            }
            /* Its memory (drum clips, lanes, a grown clip's blocks) comes from
             * the feeder: short of it, it waits (conv_step goes on with it);
             * the song's memory refused, it does not happen (-1). Taken, a
             * heavy kind's work goes a slice a block (conv_advance), a light
             * one at once. This call does the first block's worth. */
            if (inst->cv[tidx].kind != k || inst->cv[tidx].state < 0) {
                if (inst->cv[tidx].kind && inst->cv[tidx].kind != k) conv_release(inst, tidx);
                conv_session(inst, tidx);
            }
            inst->cv[tidx].kind = (uint8_t)k;
            inst->cv[tidx].defer = 1;
            inst->cv[tidx].state = 0;
            snprintf(inst->cv[tidx].val, sizeof inst->cv[tidx].val, "%s", val);
            { int32_t w = CONV_ASK_WORK; conv_advance(inst, tidx, &w); }
            return 1;
        }
        if (!inst->cv_run) conv_forget(inst, tidx);   /* (same: nothing to do; a stale wait goes) */
    }
    /* Track-type conversion: translate note content AND flip pad_mode
     * atomically (single set_param, no coalescing drop). Idempotent guards
     * make a redundant push a no-op. */
    /* "u" on each: leaving Audio or a Slicer is one undo step
     * (sampled_leave_begin; Josh, 2026-11-02, R7) */
    if (!strcmp(sub, "convert_to_drum")) {
        int took = 0;
        if (pad_mode_sampled(tr->pad_mode)) {
            if (val[0] == 'u') took = conv_undo_begin(inst, tidx, 0);
            convert_track_from_audio(inst, tidx);
        }
        if (tr->pad_mode != PAD_MODE_DRUM) {
            convert_track_melodic_to_drum(inst, tidx);
            rui_mark_rec(inst, tr, tidx, (int)tr->active_clip);   /* content translated */
        }
        flat_end(inst, tidx, took);
        /* Leaving the Conductor role: clear the one-Conductor latch, and the
         * shift it was applying (it would otherwise survive under Cond Lock
         * until some other Conductor played). */
        if (inst->conductor_track == tidx) {
            inst->conductor_track = -1;
            conductor_clear_offset(inst);   /* leaving the role: its shift goes */
            inst->state_dirty = 1;
        }
        return 1;
    }
    if (!strcmp(sub, "convert_to_melodic")) {
        if (tr->pad_mode == PAD_MODE_DRUM) {
            convert_track_drum_to_melodic(inst, tidx);
            rui_mark_rec(inst, tr, tidx, (int)tr->active_clip);   /* content translated */
        } else if (tr->pad_mode == PAD_MODE_CONDUCT) {
            tr->pad_mode = PAD_MODE_MELODIC_SCALE;  /* note data already melodic */
            rui_mark_rec(inst, tr, tidx, (int)tr->active_clip);
        } else if (pad_mode_sampled(tr->pad_mode)) {
            int took = val[0] == 'u' ? conv_undo_begin(inst, tidx, 0) : 0;
            convert_track_from_audio(inst, tidx);
            flat_end(inst, tidx, took);
            rui_mark_rec(inst, tr, tidx, (int)tr->active_clip);
        }
        /* Leaving the Conductor role: clear the one-Conductor latch, and the
         * shift it was applying (it would otherwise survive under Cond Lock
         * until some other Conductor played). */
        if (inst->conductor_track == tidx) {
            inst->conductor_track = -1;
            conductor_clear_offset(inst);   /* leaving the role: its shift goes */
            inst->state_dirty = 1;
        }
        return 1;
    }
    if (!strcmp(sub, "convert_to_conduct")) {
        if (inst->conductor_track >= 0 && inst->conductor_track != tidx) {
            return 1; /* JS reads back conductor_track and shows the OLED message */
        }
        if (tr->pad_mode == PAD_MODE_CONDUCT)
            return 1; /* idempotent: already the Conductor, redundant push is a no-op */
        int took = 0;
        if (pad_mode_sampled(tr->pad_mode)) {
            if (val[0] == 'u') took = conv_undo_begin(inst, tidx, 0);
            convert_track_from_audio(inst, tidx);
        }
        convert_track_to_conduct(inst, tidx);
        flat_end(inst, tidx, took);
        inst->conductor_track = (int8_t)tidx;
        cond_resp_off_slicers(inst);          /* Slicers: not following until asked */
        inst->state_dirty = 1;
        rui_mark_rec(inst, tr, tidx, (int)tr->active_clip);   /* rui_cond + content */
        return 1;
    }

    /* -> Audio / Slicer: Instmt/Dest (the UI confirms when notes would go). */
    if (!strcmp(sub, "convert_to_audio") || !strcmp(sub, "convert_to_slicer")) {
        uint8_t pm = sub[11] == 'a' ? PAD_MODE_AUDIO : PAD_MODE_SLICER;
        if (tr->pad_mode == pm) return 1;   /* idempotent */
        /* "u": one undo step brings the track back (flat_begin) */
        int took = 0;
        if (val[0] == 'u') took = conv_undo_begin(inst, tidx, 1);
        convert_track_to_sampled(inst, tidx, pm);
        flat_end(inst, tidx, took);
        if (inst->conductor_track == tidx) { inst->conductor_track = -1; conductor_clear_offset(inst); }
        if (pm == PAD_MODE_SLICER) cond_resp_off_track(inst, tidx);   /* not following until asked */
        rui_mark_rec(inst, tr, tidx, (int)tr->active_clip);
        return 1;
    }

    /* TRACK ARP set_param handlers */
    if (!strcmp(sub, "tarp_on")) {
        int _v = my_atoi(val) ? 1 : 0;
        if (tr->tarp_on && !_v) tarp_silence(inst, tr);
        tr->tarp_on = (uint8_t)_v;
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_style")) {
        int _v = clamp_i(my_atoi(val), 0, 9);
        if (_v == 0) {
            if (tr->tarp_on) tarp_silence(inst, tr);
            tr->tarp_on = 0;
        } else {
            tr->tarp_on = 1;
        }
        tr->tarp.style = (uint8_t)_v;
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_rate")) {
        int _v = clamp_i(my_atoi(val), 0, 9);
        tr->tarp.rate_idx = (uint8_t)_v;
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_octaves")) {
        int _lim = pad_mode_sampled(tr->pad_mode) ? 15 : 4;    /* Audio: Step, a chop per repeat */
        int _v = clamp_i(my_atoi(val), -_lim, _lim);
        tr->tarp.octaves = (int8_t)_v;
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_gate")) {
        int _v = clamp_i(my_atoi(val), 1, 200);
        tr->tarp.gate_pct = (uint16_t)_v;
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_steps_mode")) {
        int _v = clamp_i(my_atoi(val), 0, 2);
        tr->tarp.steps_mode = (uint8_t)_v;
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "track_vel_override")) {
        tr->track_vel_override = (uint8_t)clamp_i(my_atoi(val), 0, 127);
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_step_vel")) {
        /* Format: "S V" — step index 0..7; V = 0 (off), 1..127 (absolute),
         * >127 = Thru (255: pass incoming velocity through) */
        const char *p = val;
        int s = 0, lv = 0;
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') { s = s * 10 + (*p - '0'); p++; }
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') { lv = lv * 10 + (*p - '0'); p++; }
        if (s < 0 || s > 7) return 1;
        lv = lv > 127 ? 255 : clamp_i(lv, 0, 127);
        tr->tarp.step_vel[s] = (uint8_t)lv;
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_step_int")) {
        /* Format: "S I" — step index 0..7, signed interval -24..+24 (scale degrees). */
        const char *p = val;
        int s = 0, iv = 0, sign = 1;
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') { s = s * 10 + (*p - '0'); p++; }
        while (*p == ' ') p++;
        if (*p == '-') { sign = -1; p++; }
        else if (*p == '+') { p++; }
        while (*p >= '0' && *p <= '9') { iv = iv * 10 + (*p - '0'); p++; }
        if (s < 0 || s > 7) return 1;
        iv = clamp_i(iv * sign, -24, 24);
        tr->tarp.step_int[s] = (int8_t)iv;
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_step_loop_len")) {
        tr->tarp.step_loop_len = (uint8_t)clamp_i(my_atoi(val), 1, 8);
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_reset")) {
        (void)val;
        arp_silence(inst, tr);
        tarp_drop_latched(inst, tr);
        arp_init_defaults(&tr->tarp);
        tr->tarp.held_count = 0;
        tr->tarp_on        = 0;
        tr->tarp_latch     = 0;
        tr->tarp_sync      = 1;
        tr->tarp_physical  = 0;
        inst->state_dirty  = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_latch")) {
        int _v = my_atoi(val) ? 1 : 0;
        uint8_t prev = tr->tarp_latch;
        tr->tarp_latch = (uint8_t)_v;
        if (prev && !_v) {
            /* Latch ON → OFF: drop latched (non-physical) entries from the
             * held buffer, keep pads still physically held. If nothing is
             * physically held, fall through to full silence. */
            tarp_drop_latched(inst, tr);
        }
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_clear_latched")) {
        /* User shortcut: drop latched (non-physical) entries from the held
         * buffer but keep tarp_latch=1. Functionally identical to the
         * latch-off compaction above, minus toggling tarp_latch. */
        tarp_drop_latched(inst, tr);
        return 1;
    }
    if (!strcmp(sub, "tarp_sync")) {
        tr->tarp_sync = (uint8_t)(my_atoi(val) ? 1 : 0);
        inst->state_dirty = 1;
        return 1;
    }
    if (!strcmp(sub, "tarp_retrigger")) {
        tr->tarp.retrigger = (uint8_t)(my_atoi(val) ? 1 : 0);
        inst->state_dirty = 1;
        return 1;
    }

    return 0;
}
