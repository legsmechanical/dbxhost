/* FILE-SCOPE HANDLER for set_param()'s tN_ track-config keys -- part of the
 * seq8.c single translation unit; #included at FILE scope by
 * seq8_set_param.c (immediately before set_param), NOT a standalone TU;
 * never compile or lint this file on its own. First Stage B handler
 * (phase 4B): the former mid-function segment is now a real
 * static int sp_track_config(sp_ctx_t *).
 * Covers tN_ track keys: xpose_prev ... track_looper.
 * See also sp_track_config2.c (clip_resolution, pad_octave, pad_mode,
 * convert_to_*, tarp_*, track_vel_override -- the other config-flavored keys).
 * Returns 1 when it handled the key (caller returns), 0 to fall through to
 * the sibling tN_ handlers. The tN_ guard and the tidx/sub/tr locals live in
 * the parent dispatcher now (seq8_set_param.c). */
static int sp_track_config(sp_ctx_t *cx) {
    seq8_instance_t *inst = cx->inst;
    const char *val = cx->val;
    int tidx = cx->tidx;
    seq8_track_t *tr = cx->tr;
    const char *sub = cx->sub;

    /* --- Transpose all melodic clips on Key/Scale change ---
     * Global op (clips on all tracks); carried on a per-track key (t0_).
     * tr is ignored. (P6 audit 2026-08-09: the host does NOT drop global
     * keys — the overtake_dsp: path forwards any key verbatim; the old
     * claim here was a misdiagnosis of the single-slot mailbox race. The
     * carrier key is kept because it works and changing the wire shape
     * buys nothing.) */
    if (!strcmp(sub, "xpose_prev")) {
        /* "<oldK> <oldS> <newK> <newS>" — arm/refresh the live preview */
        int ok = 9, os = 1, nk = 9, ns = 1;
        sscanf(val, "%d %d %d %d", &ok, &os, &nk, &ns);
        build_xpose_lut(inst, clamp_i(ok, 0, 11), clamp_i(os, 0, 13),
                              clamp_i(nk, 0, 11), clamp_i(ns, 0, 13));
        inst->xpose_preview_key    = (uint8_t)clamp_i(nk, 0, 11);
        inst->xpose_preview_scale  = (uint8_t)clamp_i(ns, 0, 13);
        inst->xpose_preview_active = 1;
        return 1;
    }
    if (!strcmp(sub, "xpose_apply")) {
        /* "<oldK> <oldS> <newK> <newS> <flag>" — flag 1=commit, 0=cancel.
         * Self-contained (rebuilds the LUT from the descriptor) so a commit
         * can't ride a stale preview, and so notes + key/scale move atomically. */
        int ok = 9, os = 1, nk = 9, ns = 1, flag = 0, remote = 0;
        sscanf(val, "%d %d %d %d %d %d", &ok, &os, &nk, &ns, &flag, &remote);
        inst->xpose_preview_active = 0;
        if (flag) {
            ok = clamp_i(ok, 0, 11); os = clamp_i(os, 0, 13);
            nk = clamp_i(nk, 0, 11); ns = clamp_i(ns, 0, 13);
            build_xpose_lut(inst, ok, os, nk, ns);
            xpose_commit_all_clips(inst);
            inst->pad_key     = (uint8_t)nk;
            inst->pad_scale   = (uint8_t)ns;
            inst->state_dirty = 1;
            /* Optional 6th field, 1 = the commit came from the browser editor
             * (its Transpose confirm). The device UI did not make this change,
             * so tell it: a full re-sync re-reads key, scale and the clips. The
             * device's own commit omits it — it has already applied the change
             * and must not pay for a full re-sync. */
            if (remote) rui_touch(inst);
        }
        return 1;
    }

    /* tN_launch_clip: Now=immediate, quantized=queue at next boundary */
    if (!strcmp(sub, "launch_clip")) {
        int new_cidx = clamp_i(my_atoi(val), 0, NUM_CLIPS - 1);
        song_take_tracks(inst, (uint8_t)(1u << tidx));
        launch_clip_track(inst, tidx, new_cidx);
        return 1;
    }

    /* tN_launch_keep: the same launch when the UI starts a clip by itself (the
     * focused empty clip, a take's clip). Nobody chose to leave the song. */
    if (!strcmp(sub, "launch_keep")) {
        /* a hidden row (a region's copy, past the Session clips) is the
         * song's to play: nothing to launch by hand. Never clamped onto a
         * Session clip. */
        const int c = my_atoi(val);
        if (c < 0 || c >= NUM_CLIPS) return 1;
        launch_clip_track(inst, tidx, c);
        return 1;
    }

    /* tN_stop_at_end: arm track to stop at next 16-step page boundary */
    if (!strcmp(sub, "stop_at_end")) {
        song_take_tracks(inst, (uint8_t)(1u << tidx));
        tr->pending_page_stop = 1;
        return 1;
    }

    /* tN_deactivate: cancel all pending/playing state immediately */
    if (!strcmp(sub, "deactivate")) {
        song_take_tracks(inst, (uint8_t)(1u << tidx));
        tr->clip_playing        = 0;
        tr->will_relaunch       = 0;
        tr->queued_clip         = -1;
        tr->pending_page_stop   = 0;
        tr->record_armed        = 0;
        tr->step_dispatch_mask  = 0;
        tr->next_early_mask     = 0;
        return 1;
    }

    /* tN_mute: set mute state; setting mute clears solo on same track */
    if (!strcmp(sub, "mute")) {
        if (val[0] == '1') song_ms_note(inst, tidx, 1, 0);   /* muting clears its solo */
        song_ms_note(inst, tidx, 0, val[0] == '1');
        inst->mute[tidx] = (val[0] == '1') ? 1 : 0;
        if (inst->mute[tidx]) inst->solo[tidx] = 0;
        silence_muted_tracks(inst);
        rui_mark(inst, tidx, tr->active_clip);   /* rui_index mute/solo */
        inst->state_dirty = 1;   /* mute: saved */
        return 1;
    }

    /* tN_solo: set solo state; setting solo clears mute on same track.
     * The Conductor track can never be soloed — solo is inert on it (it
     * emits no MIDI; soloing it would also wrongly silence every other
     * track). Mute stays functional. */
    if (!strcmp(sub, "solo")) {
        if (tr->pad_mode == PAD_MODE_CONDUCT) return 1;
        if (val[0] == '1') {                 /* what this solo also changes */
            for (int _o = 0; _o < NUM_TRACKS; _o++) if (_o != tidx) song_ms_note(inst, _o, 1, 0);
            song_ms_note(inst, tidx, 0, 0);
        }
        song_ms_note(inst, tidx, 1, val[0] == '1');
        inst->solo[tidx] = (val[0] == '1') ? 1 : 0;
        if (inst->solo[tidx]) {
            /* Track solo is EXCLUSIVE (ruled 2026-11-21, flipped from
             * additive; the mixer's solo is the additive one): soloing a
             * track un-solos every other. */
            for (int _o = 0; _o < NUM_TRACKS; _o++) if (_o != tidx) inst->solo[_o] = 0;   /* B2: exclusive */
            inst->mute[tidx] = 0;
        }
        silence_muted_tracks(inst);
        rui_touch(inst);   /* rui_index mute/solo: several headers may change */
        inst->state_dirty = 1;   /* solo: saved */
        return 1;
    }

    /* tN_channel: set MIDI channel for this track (1-indexed in, 0-indexed stored) */
    if (!strcmp(sub, "channel")) {
        tr->channel = (uint8_t)clamp_i(my_atoi(val) - 1, 0, 15);
        rui_mark(inst, tidx, tr->active_clip);   /* rui_index chan */
        inst->state_dirty = 1;
        return 1;
    }

    /* `tN_slot` was here. It is GONE, not deprecated: a track owns its
     * instrument, so the chain it plays is its own index — derived, never
     * stored, and with nothing to set there is no way to express an ambiguous
     * assignment. An unknown sub-key falls through and is ignored, so an old
     * caller writing tN_slot silently does nothing, which is the correct
     * outcome: the value it wants to express no longer exists. */

    /* tN_midi_to: 0 = this track plays its OWN instrument; 1..NUM_TRACKS = it
     * plays that track's instrument instead (`MIDI to Track N`). Mirrored into
     * every drum lane pfx like route and slot.
     *
     * ⭑ Self-reference collapses to 0: "play my own instrument" already has a
     * spelling, and two spellings for one destination is the ambiguity the
     * track-owns-its-instrument model exists to remove. A target that is not an
     * instrument is rejected at EMIT (midi_dest_resolve), not here — the target
     * can change route after this is set, so the check has to live where the
     * answer is read. */
    if (!strcmp(sub, "midi_to")) {
        uint8_t mt = (uint8_t)clamp_i(my_atoi(val), 0, NUM_TRACKS);
        if (mt == (uint8_t)(tidx + 1)) mt = 0;
        tr->pfx.midi_to = mt;
        { int _ml; for (_ml = 0; _ml < DRUM_LANES; _ml++) tr->drum_lane_pfx[_ml].midi_to = mt; }
        rui_mark(inst, tidx, tr->active_clip);
        inst->state_dirty = 1;
        return 1;
    }

    /* tN_fxpost: 1 = the track's MIDI FX module is POST and runs first
     * (seq8_track_t.fx_post). The UI sets it with the slot's
     * `midi_fx_host_route`, while a module is loaded at Post. A change closes
     * what the module has and silences the track: a note sounding through one
     * path would be released through the other. */
    if (!strcmp(sub, "fxpost")) {
        uint8_t on = (uint8_t)(my_atoi(val) ? 1 : 0);
        if (on != tr->fx_post) {
            silence_track_from_set_param(inst, tr);   /* closes what the module has, too */
            tr->fx_post = on;
            inst->state_dirty = 1;
        }
        return 1;
    }

    /* tN_fxpre: 1 = the track's MIDI FX module is PRE (seq8_track_t.fx_pre).
     * The UI sets it with the slot's `midi_fx_host_route`. A change silences
     * the track first: a note sounding through one path would be released
     * through the other. */
    if (!strcmp(sub, "fxpre")) {
        uint8_t on = (uint8_t)(my_atoi(val) ? 1 : 0);
        if (on != tr->fx_pre) {
            silence_track_from_set_param(inst, tr);
            tr->fx_pre = on;
            inst->state_dirty = 1;
        }
        return 1;
    }

    /* tN_route: set MIDI routing for this track */
    if (!strcmp(sub, "route")) {
        uint8_t rt;
        if (!strcmp(val, "schwung"))      rt = ROUTE_SCHWUNG;
        else if (!strcmp(val, "move"))    rt = ROUTE_MOVE;
        else if (!strcmp(val, "external")) rt = ROUTE_EXTERNAL;
        else if (!strcmp(val, "none"))    rt = ROUTE_NONE;
        else return 1;
        rt = track_route_allowed(inst, rt);
        if (rt != tr->pfx.route) post_release_all(inst, tr);   /* what its module had, at the old one */
        tr->pfx.route = rt;
        { int _rl; for (_rl = 0; _rl < DRUM_LANES; _rl++) tr->drum_lane_pfx[_rl].route = rt; }
        rui_mark(inst, tidx, tr->active_clip);   /* rui_index route */
        /* Route/slot/channel are saved state (seq8_state) but never marked
         * dirty here, so a config-only change silently missed autosave —
         * observed on hardware 2026-08-10: a route change alone reverted on
         * the next session. */
        inst->state_dirty = 1;
        return 1;
    }

    /* tN_mute_mode: 0 = MIDI (mute stops the notes), 1 = Audio (the notes play
     * on and the track's bus is muted — amute_apply, next block). Going back to
     * MIDI while muted silences the notes now, as a mute would. */
    if (!strcmp(sub, "mute_mode")) {
        inst->mute_audio[tidx] = (uint8_t)(my_atoi(val) ? 1 : 0);
        silence_muted_tracks(inst);
        inst->state_dirty = 1;
        return 1;
    }

    /* tN_track_looper: include/exclude this track from the global MIDI looper */
    if (!strcmp(sub, "track_looper")) {
        uint8_t lo = (uint8_t)(my_atoi(val) ? 1 : 0);
        tr->pfx.looper_on = lo;
        { int _ll; for (_ll = 0; _ll < DRUM_LANES; _ll++) tr->drum_lane_pfx[_ll].looper_on = lo; }
        inst->state_dirty = 1;
        return 1;
    }

    /* tN_groove_amt / _timing / _velocity / _random: this track's own say over
     * the global groove's amounts. -1 (or anything below 0) = follow the
     * global setting; 0..100 = its own. tN_groove_on is the old switch: 0 sets
     * the track's amount to 0, 1 puts it back to following. */
    if (!strncmp(sub, "groove_", 7)) {
        const char *k = sub + 7;
        int v = my_atoi(val);
        int8_t ov = (int8_t)(v < 0 ? -1 : v > 100 ? 100 : v);
        int8_t *dst = NULL;
        if      (!strcmp(k, "amt"))      dst = &tr->pfx.g_amt;
        else if (!strcmp(k, "timing"))   dst = &tr->pfx.g_timing;
        else if (!strcmp(k, "velocity")) dst = &tr->pfx.g_velocity;
        else if (!strcmp(k, "random"))   dst = &tr->pfx.g_random;
        else if (!strcmp(k, "on"))     { dst = &tr->pfx.g_amt; ov = (int8_t)(v ? -1 : 0); }
        if (dst) {
            *dst = ov;
            inst->state_dirty = 1;
            return 1;
        }
    }

    return 0;
}
