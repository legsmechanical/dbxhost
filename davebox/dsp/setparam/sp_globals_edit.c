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
static int sp_globals_edit(sp_ctx_t *cx) {
    seq8_instance_t *inst = cx->inst;
    const char *key = cx->key;
    const char *val = cx->val;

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
            int srcC = clamp_i(nums[1], 0, NUM_CLIPS-1);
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
            if (src->ext || dst->ext || !pa_clip_fits(inst, srcT, srcC) || !pa_clip_fits(inst, dstT, dstC)) return 1;   /* a grown clip or lane, either side: refused */
            undo_begin_single(inst, dstT, dstC);
            dst->length        = src->length;
            dst->loop_start    = src->loop_start;
            dst->ticks_per_step = src->ticks_per_step;
            dst->playback_dir   = src->playback_dir;
            dst->playback_audio_reverse = src->playback_audio_reverse;
            dst->pp_dir_state   = initial_pp_dir(dst->playback_dir);
            dst->pfx_params    = src->pfx_params;
            memcpy(dst->steps,           src->steps,           SEQ_STEPS);
            memcpy(dst->step_notes,      src->step_notes,      SEQ_STEPS * 8);
            memcpy(dst->step_note_count, src->step_note_count, SEQ_STEPS);
            memcpy(dst->step_vel,        src->step_vel,        SEQ_STEPS);
            memcpy(dst->step_gate,       src->step_gate,       SEQ_STEPS * sizeof(uint16_t));
            memcpy(dst->note_tick_offset, src->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
            memcpy(dst->step_iter,    src->step_iter,    SEQ_STEPS);
            memcpy(dst->step_random,  src->step_random,  SEQ_STEPS);
            memcpy(dst->step_ratchet, src->step_ratchet, SEQ_STEPS);
            memcpy(dst->step_xrev, src->step_xrev, SEQ_STEPS);
            memcpy(dst->step_xsemi, src->step_xsemi, SEQ_STEPS);
            memcpy(dst->step_xstart, src->step_xstart, SEQ_STEPS);
            memcpy(dst->step_xlen, src->step_xlen, SEQ_STEPS);
            dst->active = src->active;
            clip_migrate_to_notes(dst);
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
        for (t = 0; t < NUM_TRACKS; t++)              /* a grown clip in either row: refused */
            if (slot_grown(inst, t, srcRow) || slot_grown(inst, t, dstRow)
                || !pa_clip_fits(inst, t, srcRow) || !pa_clip_fits(inst, t, dstRow)) return 1;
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
            memcpy(dst->steps,           src->steps,           SEQ_STEPS);
            memcpy(dst->step_notes,      src->step_notes,      SEQ_STEPS * 8);
            memcpy(dst->step_note_count, src->step_note_count, SEQ_STEPS);
            memcpy(dst->step_vel,        src->step_vel,        SEQ_STEPS);
            memcpy(dst->step_gate,       src->step_gate,       SEQ_STEPS * sizeof(uint16_t));
            memcpy(dst->note_tick_offset, src->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
            memcpy(dst->step_iter,    src->step_iter,    SEQ_STEPS);
            memcpy(dst->step_random,  src->step_random,  SEQ_STEPS);
            memcpy(dst->step_ratchet, src->step_ratchet, SEQ_STEPS);
            memcpy(dst->step_xrev, src->step_xrev, SEQ_STEPS);
            memcpy(dst->step_xsemi, src->step_xsemi, SEQ_STEPS);
            memcpy(dst->step_xstart, src->step_xstart, SEQ_STEPS);
            memcpy(dst->step_xlen, src->step_xlen, SEQ_STEPS);
            dst->active = src->active;
            clip_migrate_to_notes(dst);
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
                        pfx_note_off_imm(inst, &inst->tracks[t], dl_r(ddst, l)->midi_note);
                    drum_clip_clips_init(inst, ddst);
                }
                continue;
            }
            if (!ddst) { /* allocate dst */
                ddst = drum_clip_new();
                if (!ddst) continue;
                inst->tracks[t].drum_clips[dstRow] = ddst;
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
            if (src->ext || dst->ext || !pa_clip_fits(inst, srcT, srcC) || !pa_clip_fits(inst, dstT, dstC)) return 1;   /* a grown clip or lane, either side: refused */
            undo_begin_clip_pair(inst, srcT, srcC, dstT, dstC);
            dst->length         = src->length;
            dst->loop_start     = src->loop_start;
            dst->ticks_per_step = src->ticks_per_step;
            dst->playback_dir   = src->playback_dir;
            dst->playback_audio_reverse = src->playback_audio_reverse;
            dst->pp_dir_state   = initial_pp_dir(dst->playback_dir);
            dst->pfx_params     = src->pfx_params;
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
            dst->active = src->active;
            clip_migrate_to_notes(dst);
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
        for (t = 0; t < NUM_TRACKS; t++)              /* a grown clip in either row: refused */
            if (slot_grown(inst, t, srcRow) || slot_grown(inst, t, dstRow)
                || !pa_clip_fits(inst, t, srcRow) || !pa_clip_fits(inst, t, dstRow)) return 1;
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
            dst->active = src->active;
            clip_migrate_to_notes(dst);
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
                    pfx_note_off_imm(inst, tr, dl_r(ddst, l)->midi_note);
                drum_clip_clips_init(inst, ddst);
                continue;
            }
            if (!ddst) {
                ddst = drum_clip_new();
                if (!ddst) continue;
                tr->drum_clips[dstRow] = ddst;
                drum_lanes_init(inst, ddst);   /* every lane to its defaults */
            }
            for (l = 0; l < DRUM_LANES; l++) {
                drum_lane_copy_into(inst, ddst, l, dsrc, l, 0);
                pfx_note_off_imm(inst, tr, dl_r(dsrc, l)->midi_note);
            }
            drum_clip_clips_init(inst, dsrc);   /* the source's clips cleared, effects and pitch kept */
        }
        rui_touch(inst);   /* row cut spans all tracks (copy + clear) — full re-sync */
        inst->state_dirty = 1;
        return 1;
    }

    if (!strcmp(key, "drum_clip_copy")) {
        /* drum_clip_copy "srcT srcC dstT dstC" — copy all 32 lanes; preserve dst midi_notes */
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
            drum_clip_t *src = inst->tracks[srcT].drum_clips[srcC];
            drum_clip_t *dst = inst->tracks[dstT].drum_clips[dstC];
            if (!src || !dst || drum_clip_grown(src) || drum_clip_grown(dst)
                || !pa_clip_fits(inst, srcT, srcC) || !pa_clip_fits(inst, dstT, dstC)) return 1;   /* a grown lane (notes or automation), either side: refused */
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
        /* drum_clip_cut "srcT srcC dstT dstC" — copy all 32 lanes then clear src; undo dst only */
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
            drum_clip_t *dst = dstTr->drum_clips[dstC];
            if (!src || !dst || drum_clip_grown(src) || drum_clip_grown(dst)
                || !pa_clip_fits(inst, srcT, srcC) || !pa_clip_fits(inst, dstT, dstC)) return 1;   /* a grown lane (notes or automation), either side: refused */
            int l;
            undo_begin_drum_clip(inst, dstT, dstC);
            clip_copy_program(&inst->tracks[dstT].clips[dstC], &inst->tracks[srcT].clips[srcC]);
            { clip_t *_sc = &inst->tracks[srcT].clips[srcC];   /* a cut moves it */
              _sc->program = _sc->bank_msb = _sc->bank_lsb = -1; }
            for (l = 0; l < DRUM_LANES; l++) {
                drum_lane_copy_into(inst, dst, l, src, l, 1);
                pfx_note_off_imm(inst, srcTr, dl_r(src, l)->midi_note);
            }
            /* the source: every lane's clip and effects cleared, pitch kept */
            drum_clip_reset_to_grid(inst, src, TICKS_PER_STEP, SEQ_STEPS_DEFAULT);
            /* The automation MOVES with the notes: onto the destination, off the
             * emptied source (it used to stay there, playing on no notes). */
            at_put(inst, dstTr, dstC, at_r(srcTr, srcC));
            at_clear(srcTr, srcC);
            pa_move_clip(inst, srcT, srcC, dstT, dstC);
            if (dstC == (int)dstTr->active_clip)
                pfx_sync_from_clip(dstTr);
            if (srcC == (int)srcTr->active_clip)
                pfx_sync_from_clip(srcTr);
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
        for (t = 0; t < NUM_TRACKS; t++)              /* a grown clip in the row: refused, as copy and cut */
            if (slot_grown(inst, t, rowIdx)) return 1;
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
                pfx_note_off_imm(inst, tr, dl_r(dc, l)->midi_note);
            drum_clip_clips_init(inst, dc);   /* clips cleared; effects and pitch kept */
        }
        /* Clears rowIdx across ALL NUM_TRACKS tracks unconditionally --
         * spans every track, so a full re-sync is simplest/correct here. */
        rui_touch(inst);
        inst->state_dirty = 1;
        return 1;
    }

    if (!strcmp(key, "undo_restore")) {
        int i;
        if (inst->drum_undo_valid && !pa_undo_long_ok(inst, inst->dundo_pa_long, inst->dundo_pa_seq)) {
            inst->drum_undo_valid = 0;           /* a long lane changed since: refused whole */
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        if (inst->drum_undo_valid) {
            /* Drum recording undo */
            int t = (int)inst->drum_undo_track, c = (int)inst->drum_undo_clip;
            drum_clip_t *dc = inst->tracks[t].drum_clips[c];
            if (!dc) {
                dc = drum_clip_new();
                if (!dc) return 1;
                inst->tracks[t].drum_clips[c] = dc;
                drum_lanes_init(inst, dc);   /* every lane to its defaults */
            }
            /* Capture redo */
            for (i = 0; i < DRUM_LANES; i++) {
                const drum_lane_t *lane = dl_r(dc, i);
                const clip_t *src = &lane->clip;
                drum_rec_snap_lane_t *dst = &inst->drum_redo_lanes[i];
                memcpy(dst->steps,            src->steps,            SEQ_STEPS);
                memcpy(dst->step_notes,       src->step_notes,       SEQ_STEPS * 8);
                memcpy(dst->step_note_count,  src->step_note_count,  SEQ_STEPS);
                memcpy(dst->step_vel,         src->step_vel,         SEQ_STEPS);
                memcpy(dst->step_gate,        src->step_gate,        SEQ_STEPS * sizeof(uint16_t));
                memcpy(dst->note_tick_offset, src->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
                memcpy(dst->step_iter,    src->step_iter,    SEQ_STEPS);
                memcpy(dst->step_random,  src->step_random,  SEQ_STEPS);
                memcpy(dst->step_ratchet, src->step_ratchet, SEQ_STEPS);
                dst->length     = src->length;
                dst->ticks_per_step = src->ticks_per_step;
                dst->loop_start = src->loop_start;
                dst->active     = src->active;
                dst->playback_dir = src->playback_dir;
                dst->playback_audio_reverse = src->playback_audio_reverse;
                dst->pfx_params = lane->pfx_params;
            }
            inst->dredo_pa_long = 0;
            pa_undo_capture(inst, inst->drum_redo_pa, &inst->drum_redo_pa_count,
                            &inst->drum_redo_pa_partial, t, c);
            inst->drum_redo_track = (uint8_t)t;
            inst->drum_redo_clip  = (uint8_t)c;
            inst->drum_redo_valid = 1;
            /* Restore */
            for (i = 0; i < DRUM_LANES; i++) {
                const drum_rec_snap_lane_t *src = &inst->drum_undo_lanes[i];
                /* a lane on the shared defaults stays there when the
                 * snapshot holds exactly those defaults */
                if (!dl_owned(dc, i) && drum_snap_lane_is_empty(src, i)) continue;
                drum_lane_t *lane = dl_w(inst, dc, i);
                if (!lane) continue;
                clip_t *dst = &lane->clip;
                memcpy(dst->steps,            src->steps,            SEQ_STEPS);
                memcpy(dst->step_notes,       src->step_notes,       SEQ_STEPS * 8);
                memcpy(dst->step_note_count,  src->step_note_count,  SEQ_STEPS);
                memcpy(dst->step_vel,         src->step_vel,         SEQ_STEPS);
                memcpy(dst->step_gate,        src->step_gate,        SEQ_STEPS * sizeof(uint16_t));
                memcpy(dst->note_tick_offset, src->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
                memcpy(dst->step_iter,    src->step_iter,    SEQ_STEPS);
                memcpy(dst->step_random,  src->step_random,  SEQ_STEPS);
                memcpy(dst->step_ratchet, src->step_ratchet, SEQ_STEPS);
                dst->length        = src->length;
                if (src->ticks_per_step) dst->ticks_per_step = src->ticks_per_step;   /* 0 = a snapshot from before tps was kept */
                dst->loop_start    = src->loop_start;
                dst->active        = src->active;
                dst->playback_dir  = src->playback_dir;
                dst->playback_audio_reverse = src->playback_audio_reverse;
                dst->pp_dir_state  = initial_pp_dir(dst->playback_dir);
                lane->pfx_params   = src->pfx_params;
                clip_migrate_to_notes(dst);
            }
            pa_undo_restore(inst, inst->drum_undo_pa, inst->drum_undo_pa_count,
                            inst->drum_undo_pa_partial, t, c);
            if ((int)inst->tracks[t].active_clip == c)
                pfx_sync_from_clip(&inst->tracks[t]);
            inst->drum_redo_stopped = (uint8_t)(inst->drum_undo_stopped && clip_rearm(inst, t, c));
            inst->drum_undo_valid = 0;
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "d %d %d", t, c);
            rui_touch(inst);
            return 1;
        }
        if (!inst->undo_valid) return 1;
        /* A grown clip in the step: Undo could not hold it — no half restore */
        if (undo_step_unrestorable(inst, inst->undo_bad, inst->undo_clips, inst->undo_clip_tracks,
                                   inst->undo_clip_indices, inst->undo_clip_count)
            || !pa_undo_long_ok(inst, inst->undo_pa_long, inst->undo_pa_seq)) {
            inst->undo_valid = 0;
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        /* Flatten's: the track was converted again since — no half restore */
        if (inst->flat_state == 1 && !flat_ok(inst)) {
            inst->undo_valid = 0; inst->flat_state = 0;
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        inst->redo_clip_count = inst->undo_clip_count;
        memcpy(inst->redo_clip_tracks,  inst->undo_clip_tracks,  inst->undo_clip_count);
        memcpy(inst->redo_clip_indices, inst->undo_clip_indices, inst->undo_clip_count);
        inst->redo_bad = 0;                     /* the Redo step's snapshots, fresh */
        inst->redo_pa_long = 0;
        for (i = 0; i < (int)inst->undo_clip_count; i++) {
            int t = (int)inst->undo_clip_tracks[i], c = (int)inst->undo_clip_indices[i];
            undo_snap(inst, &inst->redo_clips[i], i == 0 ? 1 : -1, &inst->tracks[t].clips[c]);
            pa_undo_capture(inst, inst->redo_pa[i], &inst->redo_pa_count[i],
                            &inst->redo_pa_partial[i], t, c);
            memcpy(&inst->redo_auto_at[i], at_r(&inst->tracks[t], c), sizeof(at_auto_t));
            au_undo_snap(inst, &inst->redo_au[i], &inst->redo_au_on[i], t, c);
        }
        inst->redo_slc_t = -1;
        if (inst->undo_slc_t >= 0) au_slc_snap(inst, &inst->redo_slc, &inst->redo_slc_t, inst->undo_slc_t);
        inst->redo_valid = !inst->redo_bad;    /* a refused snapshot: no Redo */
        int _flat = inst->flat_state == 1;
        if (_flat) { flat_swap(inst); inst->flat_state = 2; }
        apply_clip_restore(inst, inst->undo_clips,
                           inst->undo_clip_tracks, inst->undo_clip_indices,
                           inst->undo_clip_count);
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
        if (inst->undo_slc_t >= 0) au_undo_restore(inst, &inst->undo_slc, 1, inst->undo_slc_t, AU_SLC);
        inst->undo_valid = 0;
        /* Also restore drum rows if snapshotted alongside melodic row undo */
        if (inst->drum_row_undo_valid) {
            int _s;
            /* Capture redo */
            for (_s = 0; _s < (int)inst->drum_row_undo_valid; _s++)
                drum_row_snap(inst, (int)inst->drum_row_undo_clips[_s], &inst->drum_row_redo_lanes[_s]);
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
        if (inst->drum_redo_valid && !pa_undo_long_ok(inst, inst->dredo_pa_long, inst->dredo_pa_seq)) {
            inst->drum_redo_valid = 0;
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        if (inst->drum_redo_valid) {
            /* Drum recording redo */
            int t = (int)inst->drum_redo_track, c = (int)inst->drum_redo_clip;
            drum_clip_t *dc = inst->tracks[t].drum_clips[c];
            if (!dc) {
                dc = drum_clip_new();
                if (!dc) return 1;
                inst->tracks[t].drum_clips[c] = dc;
                drum_lanes_init(inst, dc);   /* every lane to its defaults */
            }
            /* Capture new undo */
            for (i = 0; i < DRUM_LANES; i++) {
                const drum_lane_t *lane = dl_r(dc, i);
                const clip_t *src = &lane->clip;
                drum_rec_snap_lane_t *dst = &inst->drum_undo_lanes[i];
                memcpy(dst->steps,            src->steps,            SEQ_STEPS);
                memcpy(dst->step_notes,       src->step_notes,       SEQ_STEPS * 8);
                memcpy(dst->step_note_count,  src->step_note_count,  SEQ_STEPS);
                memcpy(dst->step_vel,         src->step_vel,         SEQ_STEPS);
                memcpy(dst->step_gate,        src->step_gate,        SEQ_STEPS * sizeof(uint16_t));
                memcpy(dst->note_tick_offset, src->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
                memcpy(dst->step_iter,    src->step_iter,    SEQ_STEPS);
                memcpy(dst->step_random,  src->step_random,  SEQ_STEPS);
                memcpy(dst->step_ratchet, src->step_ratchet, SEQ_STEPS);
                dst->length     = src->length;
                dst->ticks_per_step = src->ticks_per_step;
                dst->loop_start = src->loop_start;
                dst->active     = src->active;
                dst->playback_dir = src->playback_dir;
                dst->playback_audio_reverse = src->playback_audio_reverse;
                dst->pfx_params = lane->pfx_params;
            }
            inst->dundo_pa_long = 0;
            pa_undo_capture(inst, inst->drum_undo_pa, &inst->drum_undo_pa_count,
                            &inst->drum_undo_pa_partial, t, c);
            inst->drum_undo_track = (uint8_t)t;
            inst->drum_undo_clip  = (uint8_t)c;
            inst->drum_undo_valid = 1;
            /* Restore redo */
            for (i = 0; i < DRUM_LANES; i++) {
                const drum_rec_snap_lane_t *src = &inst->drum_redo_lanes[i];
                /* a lane on the shared defaults stays there when the
                 * snapshot holds exactly those defaults */
                if (!dl_owned(dc, i) && drum_snap_lane_is_empty(src, i)) continue;
                drum_lane_t *lane = dl_w(inst, dc, i);
                if (!lane) continue;
                clip_t *dst = &lane->clip;
                memcpy(dst->steps,            src->steps,            SEQ_STEPS);
                memcpy(dst->step_notes,       src->step_notes,       SEQ_STEPS * 8);
                memcpy(dst->step_note_count,  src->step_note_count,  SEQ_STEPS);
                memcpy(dst->step_vel,         src->step_vel,         SEQ_STEPS);
                memcpy(dst->step_gate,        src->step_gate,        SEQ_STEPS * sizeof(uint16_t));
                memcpy(dst->note_tick_offset, src->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
                memcpy(dst->step_iter,    src->step_iter,    SEQ_STEPS);
                memcpy(dst->step_random,  src->step_random,  SEQ_STEPS);
                memcpy(dst->step_ratchet, src->step_ratchet, SEQ_STEPS);
                dst->length       = src->length;
                if (src->ticks_per_step) dst->ticks_per_step = src->ticks_per_step;   /* 0 = a snapshot from before tps was kept */
                dst->loop_start   = src->loop_start;
                dst->active       = src->active;
                lane->pfx_params  = src->pfx_params;
                clip_migrate_to_notes(dst);
            }
            pa_undo_restore(inst, inst->drum_redo_pa, inst->drum_redo_pa_count,
                            inst->drum_redo_pa_partial, t, c);
            if ((int)inst->tracks[t].active_clip == c)
                pfx_sync_from_clip(&inst->tracks[t]);
            inst->drum_undo_stopped = (uint8_t)(inst->drum_redo_stopped && clip_restop(inst, t, c));
            inst->drum_redo_valid = 0;
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "d %d %d", t, c);
            rui_touch(inst);
            return 1;
        }
        if (!inst->redo_valid) return 1;
        if (undo_step_unrestorable(inst, inst->redo_bad, inst->redo_clips, inst->redo_clip_tracks,
                                   inst->redo_clip_indices, inst->redo_clip_count)
            || !pa_undo_long_ok(inst, inst->redo_pa_long, inst->redo_pa_seq)) {
            inst->redo_valid = 0;
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        if (inst->flat_state == 2 && !flat_ok(inst)) {
            inst->redo_valid = 0; inst->flat_state = 0;
            snprintf(inst->last_restore_info, sizeof(inst->last_restore_info), "none");
            return 1;
        }
        inst->undo_clip_count = inst->redo_clip_count;
        memcpy(inst->undo_clip_tracks,  inst->redo_clip_tracks,  inst->redo_clip_count);
        memcpy(inst->undo_clip_indices, inst->redo_clip_indices, inst->redo_clip_count);
        inst->undo_bad = 0;                     /* the Undo step's snapshots, fresh */
        inst->undo_pa_long = 0;
        for (i = 0; i < (int)inst->redo_clip_count; i++) {
            int t = (int)inst->redo_clip_tracks[i], c = (int)inst->redo_clip_indices[i];
            undo_snap(inst, &inst->undo_clips[i], i == 0 ? 0 : -1, &inst->tracks[t].clips[c]);
            pa_undo_capture(inst, inst->undo_pa[i], &inst->undo_pa_count[i],
                            &inst->undo_pa_partial[i], t, c);
            memcpy(&inst->undo_auto_at[i], at_r(&inst->tracks[t], c), sizeof(at_auto_t));
            au_undo_snap(inst, &inst->undo_au[i], &inst->undo_au_on[i], t, c);
        }
        inst->undo_slc_t = -1;
        if (inst->redo_slc_t >= 0) au_slc_snap(inst, &inst->undo_slc, &inst->undo_slc_t, inst->redo_slc_t);
        inst->undo_valid = !inst->undo_bad;    /* a refused snapshot: no Undo */
        int _flat = inst->flat_state == 2;
        if (_flat) { flat_swap(inst); inst->flat_state = 1; }
        apply_clip_restore(inst, inst->redo_clips,
                           inst->redo_clip_tracks, inst->redo_clip_indices,
                           inst->redo_clip_count);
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
        if (inst->redo_slc_t >= 0) au_undo_restore(inst, &inst->redo_slc, 1, inst->redo_slc_t, AU_SLC);
        inst->redo_valid = 0;
        /* Also restore drum rows if snapshotted alongside melodic row redo */
        if (inst->drum_row_redo_valid) {
            int _s;
            /* Capture new undo */
            for (_s = 0; _s < (int)inst->drum_row_redo_valid; _s++)
                drum_row_snap(inst, (int)inst->drum_row_redo_clips[_s], &inst->drum_row_undo_lanes[_s]);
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
