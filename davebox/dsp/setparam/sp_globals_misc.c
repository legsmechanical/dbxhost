/* FILE-SCOPE GLOBALS HANDLER for set_param()'s looper/merge/bake/scene keys --
 * part of the seq8.c single translation unit; #included at FILE scope by
 * seq8_set_param.c (before set_param), NOT a standalone TU; never compile or
 * lint this file on its own. Globals handler (phase 4B group 11): dispatched
 * BEFORE the tN_ block, so it uses only inst/key/val (never tidx/tr/sub --
 * they aren't in scope at the globals dispatch point).
 * Covers GLOBAL-key branches: looper_arm, looper_stop, looper_retrigger,
 * looper_sync, merge_arm, merge_stop, merge_place_row, merge_cancel, bake,
 * bake_scene, perf_mods, launch_scene, launch_scene_quant, mute_all_clear,
 * snap_save, snap_load, snap_delete. Each is a top-level `strcmp(key,...)`
 * branch. Returns 1 when it handled the key (caller returns from set_param),
 * 0 to fall through to the remaining globals segments / the tN_ block. */
static int sp_globals_misc(sp_ctx_t *cx) {
    seq8_instance_t *inst = cx->inst;
    const char *key = cx->key;
    const char *val = cx->val;

    /* pa_resolve "<target> <slot> <chain key> <kind> <min> <max> <step>" — JS
     * tells the engine where an automated chain parameter lives and how its
     * value is scaled, so the engine can write it itself (pa_emit_chain).
     * kind: 0 float, 1 int, 2 enum (max = option count - 1). The target must
     * already be in the store; an unknown one is ignored (JS resolves from the
     * automation list, which is the store). Nothing here is saved. */
    if (!strcmp(key, "pa_resolve")) {
        char tgt[PA_TARGET_LEN], ck[PA_TARGET_LEN];
        const char *p = val;
        int n = 0;
        while (*p == ' ') p++;
        while (*p && *p != ' ' && n < PA_TARGET_LEN - 1) tgt[n++] = *p++;
        tgt[n] = '\0';
        if (!n || *p != ' ') return 1;
        while (*p == ' ') p++;
        int slot = 0, any = 0;
        while (*p >= '0' && *p <= '9') { slot = slot * 10 + (*p++ - '0'); any = 1; }
        if (!any || *p != ' ' || slot > 255) return 1;
        while (*p == ' ') p++;
        n = 0;
        while (*p && *p != ' ' && n < PA_TARGET_LEN - 1) ck[n++] = *p++;
        ck[n] = '\0';
        if (!n || *p != ' ') return 1;
        char *end = NULL;
        long kind = strtol(p, &end, 10);
        if (end == p || kind < PA_RES_FLOAT || kind > PA_RES_ENUM) return 1;
        p = end;
        double mn = strtod(p, &end); if (end == p) return 1; p = end;
        double mx = strtod(p, &end); if (end == p) return 1; p = end;
        double st = strtod(p, &end); if (end == p) return 1;
        if (!(mx >= mn) || !(st >= 0)) return 1;          /* also refuses NaN */
        int id = pa_target_lookup(inst, tgt);
        if (id < 0 || id >= PA_MAX_TARGETS) return 1;
        pa_res_t *r = &inst->pa_res[id];
        r->valid = 0;                                     /* never half-written and live */
        r->kind = (uint8_t)kind; r->slot = (uint8_t)slot;
        r->min = mn; r->max = mx; r->step = st;
        snprintf(r->key,  sizeof(r->key),  "%s", ck);
        snprintf(r->name, sizeof(r->name), "%s", tgt);
        r->valid = 1;
        return 1;
    }
    /* pa_unresolve "<slot>" | "all" — forget how to write that slot's
     * parameters (its module was swapped or its metadata is being re-read);
     * their values take the ring and JS until they are resolved again. */
    if (!strcmp(key, "pa_unresolve")) {
        int all = !strcmp(val, "all");
        int slot = all ? -1 : my_atoi(val);
        for (int i = 0; i < PA_MAX_TARGETS; i++)
            if (all || inst->pa_res[i].slot == slot) inst->pa_res[i].valid = 0;
        return 1;
    }
    if (!strcmp(key, "looper_arm")) {
        int t = clamp_i(my_atoi(val), 1, 65535);
        if (inst->looper_state == LOOPER_STATE_LOOPING) {
            if ((uint16_t)t == inst->looper_capture_ticks)
                inst->looper_pending_rate_ticks = 0;
            else
                inst->looper_pending_rate_ticks = (uint16_t)t;
            return 1;
        }
        looper_stop(inst);
        inst->looper_capture_ticks = (uint16_t)t;
        inst->looper_state = inst->looper_sync
                             ? LOOPER_STATE_ARMED
                             : LOOPER_STATE_CAPTURING;
        inst->looper_pos           = 0;
        inst->looper_event_count   = 0;
        inst->looper_play_idx      = 0;
        return 1;
    }
    if (!strcmp(key, "looper_stop")) {
        looper_stop(inst);
        return 1;
    }
    if (!strcmp(key, "looper_retrigger")) {
        /* Atomic stop + arm. Always re-captures fresh, regardless of current state.
         * Used by the JS held-loop re-trigger gesture (press same length pad while held). */
        int t = clamp_i(my_atoi(val), 1, 65535);
        looper_stop(inst);
        inst->looper_capture_ticks = (uint16_t)t;
        inst->looper_state = inst->looper_sync
                             ? LOOPER_STATE_ARMED
                             : LOOPER_STATE_CAPTURING;
        inst->looper_pos         = 0;
        inst->looper_event_count = 0;
        inst->looper_play_idx    = 0;
        return 1;
    }
    if (!strcmp(key, "looper_sync")) {
        inst->looper_sync = my_atoi(val) ? 1 : 0;
        return 1;
    }
    if (!strcmp(key, "merge_arm")) {
        /* Arm live merge. val "tN" = single-track mode: capture ONLY track
         * N's output (Track-View single-clip merge; JS auto-places into the
         * focused clip on CAPTURED). Any other val (legacy "1") = capture
         * all 8 tracks, destination scene row chosen post-stop via
         * merge_place_row. TPS is global at TICKS_PER_STEP so all tracks
         * share a coherent timeline. */
        int t;
        for (t = 0; t < NUM_TRACKS; t++) inst->merge_pending_count[t] = 0;
        inst->merge_solo_track = (val && val[0] == 't')
            ? (uint8_t)clamp_i(my_atoi(val + 1), 0, NUM_TRACKS - 1)
            : 0xFF;
        inst->merge_tps = (uint32_t)TICKS_PER_STEP;
        merge_stems_arm(inst);
        /* Live Merge is a STOPPED-transport operation (JS gates arm on !playing).
         * Run a 1-bar count-in (reusing the record count-in machinery, but with
         * count_in_merge=1). The count-in completion (seq8_render.c) resets all
         * positions to the top, starts the transport, launches every will_relaunch
         * clip below, and lets the main sequencer's ARMED→CAPTURING fire — so
         * capture begins cleanly at bar 1. Solo mode launches only its track (a
         * clean isolated resample); scene mode launches all 8. */
        inst->merge_state    = MERGE_STATE_ARMED;
        inst->count_in_ticks = 4 * PPQN;   /* 1 bar; tick_delta tracks actual BPM */
        inst->count_in_track = (inst->merge_solo_track != 0xFF) ? inst->merge_solo_track : 0;
        inst->count_in_merge = 1;
        inst->tick_accum     = 0;
        if (inst->metro_on >= 1) inst->metro_beat_count++;
        for (t = 0; t < NUM_TRACKS; t++) {
            if (inst->merge_solo_track == 0xFF || t == inst->merge_solo_track) {
                inst->tracks[t].queued_clip   = -1;
                inst->tracks[t].will_relaunch = 1;
            }
        }
        if (inst->clock_follow_on) follow_request_start(inst, 2);
        return 1;
    }
    if (!strcmp(key, "merge_stem")) {
        merge_stem_path_set(inst, val);
        return 1;
    }
    if (!strcmp(key, "merge_stop")) {
        if (inst->count_in_merge) {
            /* Stop pressed during the count-in: abort the merge, stay stopped
             * (don't let the count-in complete + start the transport). */
            int t;
            inst->count_in_ticks = 0;
            inst->count_in_merge = 0;
            for (t = 0; t < NUM_TRACKS; t++) {
                inst->tracks[t].will_relaunch = 0;
                inst->merge_pending_count[t]  = 0;
            }
            inst->merge_state      = MERGE_STATE_IDLE;
            inst->merge_solo_track = 0xFF;
            merge_stems_reset(inst);
            return 1;
        }
        /* A merge recording an Audio track's sound ends on the bar line, so
         * it loops: the scene path below, solo or not. */
        if (inst->merge_solo_track != 0xFF && !merge_stems_wait_bar(inst)) {
            /* Single-track (Track-View) merge: finalize immediately in set_param
             * context (→ CAPTURED, no render-thread page-boundary wait, so no
             * STOPPING race), stop playback (ending a merge always halts the
             * transport), then wait for the user to pick a destination clip on
             * the merge track (JS switches to Session View + blinks the empty
             * clips). ext_transport_stop's merge_finalize is a no-op on CAPTURED,
             * so the captured take + merge_solo_track survive for placement. */
            merge_finalize(inst);   /* ARMED→IDLE; CAPTURING/STOPPING→CAPTURED */
            ext_transport_stop(inst);
            return 1;
        }
        if (inst->merge_state == MERGE_STATE_CAPTURING)
            inst->merge_state = MERGE_STATE_STOPPING;
        else
            merge_finalize(inst);
        return 1;
    }
    if (!strcmp(key, "merge_place_row")) {
        merge_place(inst, my_atoi(val));
        return 1;
    }
    if (!strcmp(key, "print_arm")) {
        /* print_arm "T C N": PRINT clip C of track T for N passes (a Bake of a
         * clip whose track has an active POST MIDI FX module — see
         * print_track). Transport must be stopped. A solo Live Merge of T —
         * the same count-in, a clean take from the top — that records the
         * module's output and ends itself (print_finish). C must be T's
         * active clip, which the solo merge relaunches. Refused (state stays
         * 0) for anything else, or a take longer than a merge can hold. */
        int pt = -1, pc = -1, pn = 1;
        sscanf(val ? val : "", "%d %d %d", &pt, &pc, &pn);
        if (inst->playing || inst->merge_state != MERGE_STATE_IDLE || inst->print_state) return 1;
        if (pt < 0 || pt >= NUM_TRACKS || pc < 0 || pc >= NUM_CLIPS) return 1;
        seq8_track_t *ptr = &inst->tracks[pt];
        if ((int)ptr->active_clip != pc) return 1;
        uint32_t len_ticks;
        if (ptr->pad_mode == PAD_MODE_DRUM) {
            drum_clip_t *dc = ptr->drum_clips[pc];
            if (!dc) return 1;
            len_ticks = (uint32_t)dc->lanes[0].clip.length * dc->lanes[0].clip.ticks_per_step;
        } else {
            len_ticks = (uint32_t)ptr->clips[pc].length * ptr->clips[pc].ticks_per_step;
        }
        uint32_t end = len_ticks * (uint32_t)clamp_i(pn, 1, 4);
        if (end == 0 || end > 256u * TICKS_PER_STEP) return 1;
        inst->print_track = (uint8_t)pt;
        inst->print_clip  = (uint8_t)pc;
        inst->print_end   = end;
        inst->print_state = 1;
        {
            char tv[8];
            snprintf(tv, sizeof tv, "t%d", pt);
            sp_ctx_t sub_cx = *cx;
            sub_cx.key = "merge_arm"; sub_cx.val = tv;
            sp_globals_misc(&sub_cx);
        }
        return 1;
    }
    if (!strcmp(key, "print_offline")) {
        /* print_offline "T C N W": bake clip C of track T through its POST
         * module OFFLINE, N passes, W = wrap tails (seq8_bake_post.c). The
         * host renders it; render_block finishes it (print_state 2 -> 3). */
        int pt = -1, pc = -1, pn = 1, pw = 0;
        sscanf(val ? val : "", "%d %d %d %d", &pt, &pc, &pn, &pw);
        bake_post_start(inst, pt, pc, pn, pw);
        return 1;
    }
    if (!strcmp(key, "print_done")) {
        /* the UI has taken the finished print (bypassed the module) */
        if (inst->print_state == 3) inst->print_state = 0;
        return 1;
    }
    if (!strcmp(key, "print_cancel")) {
        /* Back during a print: the clip is left as it was. */
        if (!inst->print_state) return 1;
        inst->print_state = 0;
        if (inst->print_offline) {          /* the host's job: nothing to undo here */
            inst->print_offline = 0;
            if (g_ext && g_ext->midi_fx_offline_cancel) g_ext->midi_fx_offline_cancel();
            return 1;
        }
        if (inst->playing) ext_transport_stop(inst);
        {
            int t;
            for (t = 0; t < NUM_TRACKS; t++) inst->merge_pending_count[t] = 0;
            if (inst->count_in_merge) {
                inst->count_in_ticks = 0;
                inst->count_in_merge = 0;
                for (t = 0; t < NUM_TRACKS; t++) inst->tracks[t].will_relaunch = 0;
            }
            inst->merge_state      = MERGE_STATE_IDLE;
            inst->merge_solo_track = 0xFF;
        }
        return 1;
    }
    if (!strcmp(key, "merge_cancel")) {
        /* Discard any captured pending notes without writing to clips. Also
         * abandon a count-in if one is mid-flight (defensive). */
        int t;
        for (t = 0; t < NUM_TRACKS; t++) inst->merge_pending_count[t] = 0;
        if (inst->count_in_merge) {
            inst->count_in_ticks = 0;
            inst->count_in_merge = 0;
            for (t = 0; t < NUM_TRACKS; t++) inst->tracks[t].will_relaunch = 0;
        }
        inst->merge_state      = MERGE_STATE_IDLE;
        inst->merge_solo_track = 0xFF;
        merge_stems_abandon(inst);
        return 1;
    }
    if (!strcmp(key, "bake")) {
        /* val = "T C [M] [N] [L] [W]" — M: 0=melodic, 1=drum lane, 2=drum clip; N: loops 1/2/4; L: lane (mode 1); W: 1=wrap tails */
        int bt = 0, bc = 0, bm = 0, bn = 1, bl = 0, bw = 0;
        sscanf(val, "%d %d %d %d %d %d", &bt, &bc, &bm, &bn, &bl, &bw);
        if (bt >= 0 && bt < NUM_TRACKS && bc >= 0 && bc < NUM_CLIPS) {
            if (bm == 1)      bake_drum_lane(inst, bt, bc, clamp_i(bl, 0, DRUM_LANES-1), clamp_i(bn, 1, 4), bw ? 1 : 0);
            else if (bm == 2) bake_drum_clip(inst, bt, bc, clamp_i(bn, 1, 4), bw ? 1 : 0);
            else              bake_clip(inst, bt, bc, clamp_i(bn, 1, 4), bw ? 1 : 0, 0); /* clip bake: never folds conductor */
        }
        return 1;
    }
    if (!strcmp(key, "bake_scene")) {
        /* val = "C N W [A]" — C: clip index, N: loop count (1/2/4), W: 1=wrap
         * tails, A: 1=Apply Conductor (fold transposition + auto-disable
         * responders). A defaults to 0 if absent (back-compat). */
        int sc = 0, sn = 1, sw = 0, sa = 0;
        int t;
        sscanf(val, "%d %d %d %d", &sc, &sn, &sw, &sa);
        if (sc >= 0 && sc < NUM_CLIPS) {
            sn = clamp_i(sn, 1, 4);
            sw = sw ? 1 : 0;
            sa = sa ? 1 : 0;
            uint8_t au_kept = 0;      /* Audio tracks whose shift changes: still following */
            int au_fold[NUM_TRACKS];
            undo_begin_scene_bake(inst, sc);  /* snapshots conductor clip incl. cond_resp[] */
            for (t = 0; t < NUM_TRACKS; t++) {
                au_fold[t] = 0;
                if (sa && inst->tracks[t].pad_mode == PAD_MODE_AUDIO && inst->conductor_track >= 0 &&
                    inst->tracks[inst->conductor_track].clips[sc].cond_resp[t] &&
                    !au_bake_cond(inst, t, sc, &au_fold[t]))
                    au_kept |= (uint8_t)(1u << t);
                /* a Slicer's pitch is every clip's: one scene's shift cannot be
                 * folded into it — it keeps following */
                if (sa && inst->tracks[t].pad_mode == PAD_MODE_SLICER &&
                    inst->conductor_track >= 0 && inst->tracks[inst->conductor_track].clips[sc].cond_resp[t])
                    au_kept |= (uint8_t)(1u << t);
            }
            inst->undo_locked = 1;
            for (t = 0; t < NUM_TRACKS; t++) {
                if (inst->tracks[t].pad_mode == PAD_MODE_DRUM)
                    bake_drum_clip(inst, t, sc, sn, sw);
                else if (pad_mode_sampled(inst->tracks[t].pad_mode)) {
                    /* its notes are chops: never transposed (au_bake_cond) */
                    bake_clip(inst, t, sc, sn, sw, 0);
                    if (sa && au_fold[t] && inst->tracks[t].pad_mode == PAD_MODE_AUDIO) {
                        au_clip_t *ac = au_slot(inst, t, sc);
                        ac->pitch = (int8_t)(ac->pitch + au_fold[t]);
                        rui_mark(inst, t, sc);
                    }
                } else
                    bake_clip(inst, t, sc, sn, sw, sa);
            }
            inst->bake_au_kept = au_kept;
            inst->bake_seq++;
            inst->undo_locked = 0;
            /* Auto-disable: clear the Conductor clip C's responder flags for the
             * tracks just folded, so live playback won't double-apply. */
            if (sa && inst->conductor_track >= 0) {
                clip_t *ccl = &inst->tracks[inst->conductor_track].clips[sc];
                for (t = 0; t < NUM_TRACKS; t++) {
                    if (t == inst->conductor_track) continue;
                    if (inst->tracks[t].pad_mode == PAD_MODE_DRUM) continue;
                    if (inst->tracks[t].pad_mode == PAD_MODE_CONDUCT) continue;
                    if (au_kept & (1u << t)) continue;      /* not folded: it keeps following */
                    if (ccl->cond_resp[t]) ccl->cond_resp[t] = 0;
                }
            }
            inst->state_dirty = 1;
            seq8_ilog(inst, "SEQ8 bake_scene");
        }
        return 1;
    }
    /* THE INPUT (device-wide; the UI keeps them and sends them at start):
     * ain_mon 0 Rec / 1 Off / 2 On, ain_mode 0 Stereo / 1 Mono L / 2 Mono R,
     * ain_gain -24..+24 dB (seq8_audio_rec.c). Not the project's: no save. */
    if (!strcmp(key, "ain_mon"))  { inst->ain_mon  = (uint8_t)clamp_i(my_atoi(val), 0, 2); return 1; }
    if (!strcmp(key, "ain_mode")) { inst->ain_mode = (uint8_t)clamp_i(my_atoi(val), 0, 2); return 1; }
    if (!strcmp(key, "ain_gain")) { inst->ain_gain = (int8_t)clamp_i(my_atoi(val), -24, 24); return 1; }
    if (!strcmp(key, "resample_scene")) {
        /* val = "C bars warmup tail |path" — seq8_resample.c. From STOPPED
         * only: launches row C, starts the transport, records the take. */
        resample_scene_start(inst, val);
        return 1;
    }
    if (!strcmp(key, "resample_clip")) {
        /* val = "T C bars warmup tail src |path" — one track's clip, alone. */
        resample_clip_start(inst, val);
        return 1;
    }
    if (!strcmp(key, "export_take")) {
        /* val = "T C ticks cond |path" — the Ableton export's take of an
         * Audio track's clip (seq8_resample.c export_take_start). */
        export_take_start(inst, val);
        return 1;
    }
    if (!strcmp(key, "export_take_live")) {
        /* the same take, never offline: the device check that the offline
         * take and the live one come out the same */
        export_take_launch(inst, val, 0);
        return 1;
    }
    if (!strcmp(key, "resample_clear")) {
        /* The UI has read a finished take's outcome. */
        if (!rs_active(inst)) inst->resample_state = RS_IDLE;
        return 1;
    }
    if (!strcmp(key, "perf_mods")) {
        inst->perf_mods_active = (uint32_t)(unsigned int)my_atoi(val);
        return 1;
    }

    if (!strcmp(key, "launch_scene")) {
        int cidx = clamp_i(my_atoi(val), 0, NUM_CLIPS - 1);
        int t;
        if (inst->playing) {
            /* Each track switches exactly as LAUNCH_CLIP would switch it at
             * this moment (ruled 2026-11-21): the same placement, silencing
             * at Now, program / bank, and quantize boundary. */
            for (t = 0; t < NUM_TRACKS; t++)
                launch_clip_track(inst, t, cidx);   /* A5-route */
        } else {
            /* Stopped: queue for the next Play, no active-clip change. */
            for (t = 0; t < NUM_TRACKS; t++) {
                inst->tracks[t].queued_clip   = (int8_t)cidx;
                inst->tracks[t].will_relaunch = 0;
            }
        }
        seq8_ilog(inst, "SEQ8 launch_scene");
        return 1;
    }

    if (!strcmp(key, "launch_scene_quant")) {
        /* Shift+row gesture (JS): queue at next bar boundary regardless of
         * global launch_quant. pending_page_stop=1 + queued_clip arms the
         * bar-aligned transition handled in render_block at L7374. */
        int cidx = clamp_i(my_atoi(val), 0, NUM_CLIPS - 1);
        int t;
        for (t = 0; t < NUM_TRACKS; t++) {
            if (inst->tracks[t].clip_playing)
                inst->tracks[t].pending_page_stop = 1;
            inst->tracks[t].queued_clip   = (int8_t)cidx;
            inst->tracks[t].will_relaunch = 0;
        }
        seq8_ilog(inst, "SEQ8 launch_scene_quant");
        return 1;
    }

    /* ---- SONG MODE (seq8_song.c) ----------------------------------------
     * The song is one chain of clips per track; these keys are the SONG
     * screen's edit surface. Every one marks the project dirty and is cheap
     * enough for the SPI thread: no allocation, no I/O, and a chain is 32 bytes
     * a track. A track that is named goes first in every value — the screen
     * edits one chain at a time, and the engine never guesses which. */
    if (!strcmp(key, "song_mode")) {
        int on = my_atoi(val) ? 1 : 0;
        inst->song_on  = (uint8_t)on;
        inst->song_end = 0;
        if (on) {
            int t;
            for (t = 0; t < NUM_TRACKS; t++) {
                inst->song_pos[t]    = 0;
                inst->song_bar[t]    = 0;
                inst->song_parked[t] = 0;
                /* Turned on mid-flight: each chain's step 1 arrives at the
                 * next bar, the same boundary any clip launch would take
                 * (song_goto arms it). A track with no steps is untouched. */
                if (inst->playing && inst->song_len[t] > 0) song_goto(inst, t, 0);
            }
        }
        inst->state_dirty = 1;
        seq8_ilog(inst, on ? "SEQ8 song: on" : "SEQ8 song: off");
        return 1;
    }
    if (!strcmp(key, "song_loop")) {
        int t;
        inst->song_loop = my_atoi(val) ? 1 : 0;
        /* Re-arming Loop after chains parked on their last steps lets them run
         * again from the step they are sitting on. */
        if (inst->song_loop) {
            inst->song_end = 0;
            for (t = 0; t < NUM_TRACKS; t++) inst->song_parked[t] = 0;
        }
        inst->state_dirty = 1;
        return 1;
    }
    /* SUSPEND (Josh, 2026-12-02: "an option to suspend song mode and come back
     * to it"): 1 = the chains hold their step and bar count, so clips can be
     * launched by hand; 0 = put every track back on its step at the next bar.
     * Song mode itself stays ON and the positions are kept — this is a pause to
     * go and play, not a stop. */
    if (!strcmp(key, "song_suspend")) {
        int sus = my_atoi(val) ? 1 : 0;
        if (sus != (int)inst->song_suspend) {
            inst->song_suspend = (uint8_t)sus;
            if (!sus) song_resume(inst);
            seq8_ilog(inst, sus ? "SEQ8 song: suspended" : "SEQ8 song: resumed");
        }
        return 1;
    }
    if (!strcmp(key, "song_set")) {
        int t = 0, idx = 0, clip = 0, bars = 1;
        if (!val || sscanf(val, "%d %d %d %d", &t, &idx, &clip, &bars) != 4) return 1;
        song_set_step(inst, t, idx, clip, bars);
        return 1;
    }
    if (!strcmp(key, "song_del")) {
        int t = 0, idx = 0;
        if (!val || sscanf(val, "%d %d", &t, &idx) != 2) return 1;
        song_del_step(inst, t, idx);
        return 1;
    }
    if (!strcmp(key, "song_clear")) {
        /* "t" empties one track's chain, anything else the whole song. */
        int t = -1;
        if (val && val[0] >= '0' && val[0] <= '7' && (val[1] == '\0' || val[1] == ' '))
            t = val[0] - '0';
        if (t >= 0) song_track_clear(inst, t);
        else        song_clear(inst);
        seq8_ilog(inst, "SEQ8 song: cleared");
        return 1;
    }

    if (!strcmp(key, "mute_all_clear")) {
        int t;
        for (t = 0; t < NUM_TRACKS; t++) {
            inst->mute[t] = 0;
            inst->solo[t] = 0;
        }
        rui_touch(inst);   /* rui_index mute/solo (all tracks) */
        inst->state_dirty = 1;   /* mute_all_clear: saved */
        return 1;
    }

    if (!strcmp(key, "snap_save")) {
        /* Format: "N m0..m7 s0..s7 dm0..dm7" — dm values are uint32 drum eff-mute bitmasks */
        const char *p = val;
        int n = 0, t, v;
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') n = n * 10 + (*p++ - '0');
        if (n < 0 || n >= 16) return 1;
        for (t = 0; t < NUM_TRACKS; t++) {
            while (*p == ' ') p++;
            v = 0;
            while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
            inst->snap_mute[n][t] = v ? 1 : 0;
        }
        for (t = 0; t < NUM_TRACKS; t++) {
            while (*p == ' ') p++;
            v = 0;
            while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
            inst->snap_solo[n][t] = v ? 1 : 0;
        }
        for (t = 0; t < NUM_TRACKS; t++) {
            while (*p == ' ') p++;
            uint32_t uv = 0;
            while (*p >= '0' && *p <= '9') uv = uv * 10 + (uint32_t)(*p++ - '0');
            inst->snap_drum_eff_mute[n][t] = uv;
        }
        inst->snap_valid[n] = 1;
        inst->state_dirty = 1;   /* a snapshot is project state (sn<N>_*), as snap_delete knows */
        return 1;
    }

    if (!strcmp(key, "snap_load")) {
        int n = my_atoi(val), t;
        if (n < 0 || n >= 16 || !inst->snap_valid[n]) return 1;
        for (t = 0; t < NUM_TRACKS; t++) {
            inst->mute[t] = inst->snap_mute[n][t];
            inst->solo[t] = inst->snap_solo[n][t];
            inst->tracks[t].drum_lane_mute = inst->snap_drum_eff_mute[n][t];
            inst->tracks[t].drum_lane_solo = 0;
        }
        silence_muted_tracks(inst);
        rui_touch(inst);   /* rui_index mute/solo (snapshot recall, all tracks) */
        inst->state_dirty = 1;   /* snap_load: saved */
        return 1;
    }

    if (!strcmp(key, "snap_delete")) {
        int n = my_atoi(val);
        if (n < 0 || n >= 16) return 1;
        inst->snap_valid[n] = 0;
        inst->state_dirty = 1;
        return 1;
    }

    return 0;
}
