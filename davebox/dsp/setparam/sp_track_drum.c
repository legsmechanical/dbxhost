/* FILE-SCOPE HANDLER for set_param()'s tN_lL_* drum-lane keys -- part of the
 * seq8.c single translation unit; #included at FILE scope by
 * seq8_set_param.c (immediately before set_param), NOT a standalone TU;
 * never compile or lint this file on its own. Third Stage B handler
 * (phase 4B group 3): the former mid-function segment is now a real
 * static int sp_track_drum(sp_ctx_t *).
 * Covers the single sub[0]=='l' drum-lane block: lane setters, the nested
 * step parser, and the repeat-groove setters. Load-bearing preamble runs
 * for every lane key: parses lane_idx from sub, and (because the Schwung
 * host drops tN_pad_mode) allocates the drum clip on first lane write as
 * the reliable drum-mode entry point.
 * See also sp_track_drum2.c (drum config, all-lanes transforms, drum
 * perform/repeat/repeat2, drum record -- the non-lane drum keys).
 * Returns 1 when the key was a lane key (sub[0]=='l' + digit) -- the lane
 * block CONSUMES it even if the sub-op is unknown, so unmatched tN_lL_*
 * keys never leak to the pfx catch-all in sp_track_misc. Returns 0 only
 * when sub is not a lane key, to fall through to the sibling tN_ handlers.
 * The tN_ guard and the tidx/sub/tr locals live in the parent dispatcher
 * now (seq8_set_param.c). */
static int sp_track_drum(sp_ctx_t *cx) {
    seq8_instance_t *inst = cx->inst;
    const char *val = cx->val;
    int tidx = cx->tidx;
    seq8_track_t *tr = cx->tr;
    const char *sub = cx->sub;

    if (sub[0] == 'l' && sub[1] >= '0' && sub[1] <= '9') {
        int lane_idx = 0;
        const char *p2 = sub + 1;
        while (*p2 >= '0' && *p2 <= '9') { lane_idx = lane_idx * 10 + (*p2 - '0'); p2++; }
        if (lane_idx < 0 || lane_idx >= DRUM_LANES) return 1;
        /* Schwung host drops tN_pad_mode and tN_convert_to_drum, so
         * pad_mode may not be set on the DSP side when JS sends lane
         * writes. tN_lL_* keys are drum-only by construction (JS never
         * sends them for melodic tracks), so allocate here on first
         * lane write as the reliable drum-mode entry point. */
        /* ...but never an Audio or Slicer track: that is an instrument
         * switch (confirm, release, undo), not a side effect of a stale
         * lane write (a browser editor still showing the old kind). */
        if (pad_mode_sampled(tr->pad_mode)) return 1;
        if (tr->pad_mode != PAD_MODE_DRUM) {
            /* ...nor the Conductor (a role, given up only by converting), nor
             * while the transport runs or a conversion is under way (a type
             * changes only stopped, and only one way at a time) */
            if (tr->pad_mode == PAD_MODE_CONDUCT || inst->playing || inst->cv[tidx].run) return 1;
            /* its drum clips from the ring the feeder fills (the audio thread
             * allocates none); short of them, the stale write is not taken */
            if (!drum_clips_take(inst, tr)) return 1;
            song_track_converting(inst, tidx);   /* a unique copy being built for it ends */
            tr->pad_mode = PAD_MODE_DRUM;
        }
        drum_clip_t *_dlc_guard = tr->drum_clips[tr->active_clip];
        if (!_dlc_guard) { (void)drum_clips_take(inst, tr); _dlc_guard = tr->drum_clips[tr->active_clip]; }
        if (!_dlc_guard) return 1;
        /* Lazy lanes: a key that only READS the lane (or, for _copy_to, reads
         * it as the source) leaves it on the shared defaults; every other
         * lane key writes it, so the lane is materialised here (dl_w). */
        const drum_lane_t *dlr = dl_r(_dlc_guard, lane_idx);
        const int lane_ro = !strcmp(p2, "_mute") || !strcmp(p2, "_solo")
                         || !strcmp(p2, "_copy_to") || !strncmp(p2, "_repeat_", 8);
        drum_lane_t *dlane = lane_ro ? NULL : dl_w(inst, _dlc_guard, lane_idx);
        if (!lane_ro && !dlane) return 1;            /* out of memory: skip, as drum_clips_alloc */
        clip_t      *dlc   = dlane ? &dlane->clip : NULL;

        if (!strcmp(p2, "_lane_note")) {
            dlane->midi_note = (uint8_t)clamp_i(my_atoi(val), 0, 127);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        /* tN_lL_import "<flags> <res_idx> <length_steps>|a tick vel gate;…" —
         * fill ONE lane of the active drum clip from a phrase: one undo unit
         * (the whole clip's snapshot, grids included), that lane's grid and
         * length only — lanes are independent. flags bit0 = replace (wipe
         * the lane first). Hits take the lane's own pitch. Refused while the
         * track records. */
        if (!strcmp(p2, "_import")) {
            if (tr->recording) return 1;
            aud_release_track(inst, tidx);          /* undo must hold the original, not a preview */
            const char *s = val ? val : "";
            int flags = my_atoi(s);
            while (*s && *s != ' ') s++;
            while (*s == ' ') s++;
            int ridx = clamp_i(my_atoi(s), 0, 5);
            while (*s && *s != ' ') s++;
            while (*s == ' ') s++;
            int len = clamp_i(my_atoi(s), 1, SEQ_STEPS);
            const char *ops = strchr(s, '|');
            ops = ops ? ops + 1 : "";
            undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
            /* Only this lane's sounding hit ends; the rest of the kit plays on. */
            drum_pfx_note_off_imm(inst, tr, &tr->drum_lane_pfx[lane_idx], dlane->midi_note);
            if (flags & 1) clip_wipe_notes(dlc);
            clip_import_frame(dlc, TPS_VALUES[ridx], (uint16_t)len);
            /* Loaded while playing: land in phase with the master clock, as a
             * mid-play clip switch does, so the lane stays locked to the kit. */
            if (inst->playing) drum_lane_anchor_playhead(inst, tr, lane_idx, dlc);
            else { tr->drum_current_step[lane_idx] = 0; tr->drum_tick_in_step[lane_idx] = 0; }
            while (*ops) {
                while (*ops == ' ' || *ops == ';') ops++;
                if (*ops != 'a') { while (*ops && *ops != ';') ops++; continue; }
                lane_note_apply_op(dlc, dlane->midi_note, 'a', ops + 1);
                while (*ops && *ops != ';') ops++;
            }
            clip_note_finalize(inst, dlc, tidx, (int)tr->active_clip);
            return 1;
        }

        /* Remote-UI drum-grid edits (monophonic lane; pitch = lane note). */
        if (!strcmp(p2, "_note_toggle")) { if (lane_note_apply_op(dlc, dlane->midi_note, 't', val)) clip_note_finalize(inst, dlc, tidx, (int)tr->active_clip); return 1; }
        if (!strcmp(p2, "_note_add"))    { if (lane_note_apply_op(dlc, dlane->midi_note, 'a', val)) clip_note_finalize(inst, dlc, tidx, (int)tr->active_clip); return 1; }
        if (!strcmp(p2, "_note_del"))    { if (lane_note_apply_op(dlc, dlane->midi_note, 'd', val)) clip_note_finalize(inst, dlc, tidx, (int)tr->active_clip); return 1; }
        if (!strcmp(p2, "_note_vel"))    { if (lane_note_apply_op(dlc, dlane->midi_note, 'v', val)) clip_note_finalize(inst, dlc, tidx, (int)tr->active_clip); return 1; }
        if (!strcmp(p2, "_note_resize")) { if (lane_note_apply_op(dlc, dlane->midi_note, 'r', val)) clip_note_finalize(inst, dlc, tidx, (int)tr->active_clip); return 1; }
        if (!strcmp(p2, "_note_move"))   { if (lane_note_apply_op(dlc, dlane->midi_note, 'm', val)) clip_note_finalize(inst, dlc, tidx, (int)tr->active_clip); return 1; }
        if (!strcmp(p2, "_mute")) {
            uint32_t bit = 1u << (uint32_t)lane_idx;
            if (my_atoi(val)) {
                tr->drum_lane_mute |= bit;
                /* ⚠ The LANE's engine, not the track's melodic one: a drum
                 * hit lives in drum_lane_pfx[lane], so pfx_note_off found
                 * nothing and a long-gate hit rang on after Mute. Immediate,
                 * as a mute should be (2026-10-04 review). */
                drum_pfx_note_off_imm(inst, tr, &tr->drum_lane_pfx[lane_idx], dlr->midi_note);
            } else {
                tr->drum_lane_mute &= ~bit;
            }
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strcmp(p2, "_solo")) {
            uint32_t bit = 1u << (uint32_t)lane_idx;
            if (my_atoi(val)) {
                tr->drum_lane_solo |= bit;
                /* Silence all lanes that just became effectively muted */
                int ll;
                for (ll = 0; ll < DRUM_LANES; ll++) {
                    if (ll == lane_idx) continue;
                    uint8_t n2 = dl_r(tr->drum_clips[tr->active_clip], ll)->midi_note;
                    drum_pfx_note_off_imm(inst, tr, &tr->drum_lane_pfx[ll], n2);   /* see _mute */
                }
            } else {
                tr->drum_lane_solo &= ~bit;
            }
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strcmp(p2, "_clip_length")) {
            int max_len = (int)dlc->cap - (int)dlc->loop_start;   /* the lane's storage (grown: past 256) */
            if (max_len < 1) max_len = 1;
            int newlen = clamp_i(my_atoi(val), 1, max_len);
            dlc->length = (uint16_t)newlen;
            {
                uint16_t le = (uint16_t)(dlc->loop_start + dlc->length);
                if (tr->drum_current_step[lane_idx] < dlc->loop_start
                        || tr->drum_current_step[lane_idx] >= le)
                    tr->drum_current_step[lane_idx] = dlc->loop_start;
            }
            /* Re-anchor lane playhead to global tick so cross-lane phase
             * stays consistent when length changes mid-playback. Stopped
             * transport: anchor pins to loop_start (same as the clamp). */
            if (inst->playing)
                drum_lane_anchor_playhead(inst, tr, lane_idx, dlc);
            clip_migrate_to_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }
        /* Playback direction for one drum lane's clip (v=35).
         * Mid-flight change keeps current playhead; pp_dir_state resets. */
        if (!strcmp(p2, "_playback_dir")) {
            dlc->playback_dir = (uint8_t)clamp_i(my_atoi(val), 0, 3);
            dlc->pp_dir_state = initial_pp_dir(dlc->playback_dir);
            silence_track_from_set_param(inst, tr);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }
        /* Playback style for one drum lane: 0=Step, 1=Audio. */
        if (!strcmp(p2, "_playback_audio_reverse")) {
            dlc->playback_audio_reverse = (uint8_t)clamp_i(my_atoi(val), 0, 1);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strcmp(p2, "_loop_set")) {
            /* tN_lL_loop_set "packed" — atomic loop window write for one drum lane. */
            long packed = 0;
            const char *vp = val;
            while (*vp == ' ') vp++;
            while (*vp >= '0' && *vp <= '9') packed = packed * 10 + (*vp++ - '0');
            int ls  = (int)((packed >> 16) & 0xFFFF);
            int len = (int)(packed & 0xFFFF);
            if (len < 1) len = 1;
            if (ls  < 0) ls  = 0;
            if (ls > (int)dlc->cap - 1) ls = (int)dlc->cap - 1;
            if (ls + len > (int)dlc->cap) len = (int)dlc->cap - ls;
            dlc->loop_start = (uint16_t)ls;
            dlc->length     = (uint16_t)len;
            {
                uint16_t le = (uint16_t)(dlc->loop_start + dlc->length);
                if (tr->drum_current_step[lane_idx] < dlc->loop_start
                        || tr->drum_current_step[lane_idx] >= le)
                    tr->drum_current_step[lane_idx] = dlc->loop_start;
            }
            if (inst->playing)
                drum_lane_anchor_playhead(inst, tr, lane_idx, dlc);
            clip_migrate_to_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strcmp(p2, "_clear")) {
            /* tN_lL_clear — wipe all steps in this drum lane.
             * Preserves length, loop_start, ticks_per_step, pfx_params,
             * and midi_note (per-lane sibling). Snapshots the drum clip
             * for global Undo (same granularity as _hard_reset). */
            int i;
            undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
            for (i = 0; i < (int)dlc->cap; i++) {
                dlc->steps[i] = 0;
                memset(dlc->step_notes[i], 0, 8);
                dlc->step_note_count[i] = 0;
                dlc->step_vel[i]  = (uint8_t)SEQ_VEL;
                dlc->step_gate[i] = (uint16_t)GATE_TICKS;
                memset(dlc->note_tick_offset[i], 0, 8 * sizeof(int16_t));
            }
            clip_clear_conds(dlc);   /* lane clear: conditions go too */
            dlc->active    = 0;
            dlc->note_count = 0;
            memset(dlc->notes, 0, (size_t)dlc->note_cap * sizeof(note_t));
            dlc->occ_dirty = 1;
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        if (!strcmp(p2, "_hard_reset")) {
            /* tN_lL_hard_reset — full factory reset for one drum lane.
             * Wipes clip data via clip_init AND the per-lane drum-repeat
             * groove fields (gate, gate_len, vel_scale, nudge, Rpt2 rate)
             * back to drum_repeat_init_defaults values. midi_note is
             * preserved (lane identity — a kick lane stays a kick lane).
             * Snapshot covers per-clip (all 16 lanes); Rpt groove fields
             * are NOT undoable. */
            int _rs;
            undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
            lane_release(inst, dlane);     /* (a grown lane's Undo is then refused whole, as a melodic reset's is) */
            clip_init(dlc);
            /* ...and the lane's effects, as the manual says a reset does. */
            drum_pfx_params_init(&dlane->pfx_params);   /* lane reset: effects */
            drum_pfx_apply_params(&tr->drum_lane_pfx[lane_idx], &dlane->pfx_params);
            tr->drum_current_step[lane_idx]   = 0;
            tr->drum_tick_in_step[lane_idx]   = 0;
            tr->drum_repeat_gate[lane_idx]      = 0xFF;
            tr->drum_repeat_gate_len[lane_idx]  = 8;
            tr->drum_repeat2_rate_idx[lane_idx] = 2; /* 1/8 default */
            for (_rs = 0; _rs < 8; _rs++) {
                tr->drum_repeat_vel_scale[lane_idx][_rs] = 255;   /* Thru */
                tr->drum_repeat_nudge[lane_idx][_rs]     = 0;
            }
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        if (!strcmp(p2, "_loop_double_fill")) {
            int len = (int)dlc->length;
            int ls  = (int)dlc->loop_start;
            int i;
            /* See melodic loop_double_fill: bounds check + copy source
             * indices must respect loop_start>0. */
            if (ls + len * 2 > (int)dlc->cap) return 1;
            undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
            for (i = 0; i < len; i++) {
                int src = ls + i;
                int dst = ls + len + i;
                dlc->steps[dst]           = dlc->steps[src];
                memcpy(dlc->step_notes[dst], dlc->step_notes[src], 8);
                dlc->step_note_count[dst] = dlc->step_note_count[src];
                dlc->step_vel[dst]        = dlc->step_vel[src];
                dlc->step_gate[dst]       = dlc->step_gate[src];
                memcpy(dlc->note_tick_offset[dst], dlc->note_tick_offset[src], 8 * sizeof(int16_t));
                clip_copy_step_conds(dlc, dst, src);   /* conditions double too */
            }
            dlc->length = (uint16_t)(len * 2);
            {
                uint16_t _le = (uint16_t)(dlc->loop_start + dlc->length);
                if (tr->drum_current_step[lane_idx] < dlc->loop_start
                        || tr->drum_current_step[lane_idx] >= _le)
                    tr->drum_current_step[lane_idx] = dlc->loop_start;
            }
            clip_migrate_to_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        if (!strcmp(p2, "_clip_resolution")) {
            int idx = clamp_i(my_atoi(val), 0, 5);
            uint16_t new_tps = TPS_VALUES[idx];
            uint16_t old_tps = dlc->ticks_per_step;
            if (new_tps == old_tps) return 1;
            { uint32_t gmax_dr = (uint32_t)dlc->cap * new_tps;
              if (gmax_dr > 65535) gmax_dr = 65535;
              uint16_t ni;
              for (ni = 0; ni < dlc->note_count; ni++) {
                  note_t *n = &dlc->notes[ni];
                  n->tick = (uint32_t)((uint64_t)n->tick * new_tps / old_tps);
                  uint32_t ng = (uint32_t)((uint64_t)n->gate * new_tps / old_tps);
                  if (ng < 1) ng = 1;
                  if (ng > gmax_dr) ng = gmax_dr;
                  n->gate = (uint16_t)ng;
              }
            }
            dlc->ticks_per_step = new_tps;
            if (old_tps > 0)
                tr->drum_tick_in_step[lane_idx] =
                    (uint32_t)((uint64_t)tr->drum_tick_in_step[lane_idx] * new_tps / old_tps);
            if (tr->drum_tick_in_step[lane_idx] >= new_tps)
                tr->drum_tick_in_step[lane_idx] = 0;
            clip_build_steps_from_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        if (!strcmp(p2, "_beat_stretch")) {
            int dir = my_atoi(val);
            /* In the lane's loop window — see the melodic beat_stretch. Needs
             * the loop at step 1 (CROP FIRST), both ways. */
            if (dlc->loop_start) return 1;
            int can = clip_stretch_check(dlc, dir == 1 ? 1 : -1);
            if (can == 0) return 1;
            if (can < 0) { tr->stretch_blocked = (can == -2) ? 2 : 1; return 1; }
            tr->stretch_blocked = 0;
            clip_stretch_window(dlc, dir == 1 ? 1 : -1);
            {
                uint16_t _le = (uint16_t)(dlc->loop_start + dlc->length);
                if (tr->drum_current_step[lane_idx] < dlc->loop_start
                        || tr->drum_current_step[lane_idx] >= _le)
                    tr->drum_current_step[lane_idx] = dlc->loop_start;
                /* Re-anchor this lane's playhead to the master clock so the
                 * resized lane stays in phase during playback (same fix as the
                 * melodic beat_stretch / _length handlers). */
                if (inst->playing)
                    drum_lane_anchor_playhead(inst, tr, lane_idx, dlc);
            }
            clip_migrate_to_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        if (!strcmp(p2, "_clock_shift")) {
            int dir = my_atoi(val);
            if ((int)dlc->length < 2) return 1;
            if (dlc->loop_start) return 1;     /* needs the loop at step 1 (CROP FIRST) */
            clip_rotate_window(dlc, dir);      /* the lane's loop window */
            clip_migrate_to_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        if (!strcmp(p2, "_nudge")) {
            int dir = my_atoi(val);
            if (dir == 0) { dlc->nudge_pos = 0; inst->state_dirty = 1; return 1; }
            if (dir != 1 && dir != -1) return 1;
            if (dlc->loop_start) return 1;     /* needs the loop at step 1 (CROP FIRST) */
            if ((int)dlc->length < 1) return 1;
            /* A drum lane crosses a step AT its midpoint (melodic: past it). */
            clip_nudge_window(dlc, dir, 1);
            clip_migrate_to_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;   /* nudge moves stored notes — was not persisting */
            return 1;
        }

        /* tN_lL_crop: this lane's loop window becomes the whole lane (see the
         * melodic tN_crop). No automation: a drum track's automation runs on
         * the whole clip's window, which one lane does not move. */
        if (!strcmp(p2, "_crop")) {
            if (!clip_crop_needed(dlc)) return 1;
            undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
            const uint16_t ls = dlc->loop_start;
            clip_crop_window(dlc);
            if (tr->drum_current_step[lane_idx] >= ls
                    && tr->drum_current_step[lane_idx] < ls + dlc->length)
                tr->drum_current_step[lane_idx] = (uint16_t)(tr->drum_current_step[lane_idx] - ls);
            else
                tr->drum_current_step[lane_idx] = 0;
            if (inst->playing)
                drum_lane_anchor_playhead(inst, tr, lane_idx, dlc);
            clip_migrate_to_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        /* tN_lL_page_copy "src dst cut": page copy on this lane (see the
         * melodic tN_cC_page_copy). No automation: notes only. */
        if (!strcmp(p2, "_page_copy")) {
            int src, dst, cut;
            if (tr->recording) return 1;
            if (!page_copy_args(val, &src, &dst, &cut)) return 1;
            if (!clip_page_copy_ok(dlc, src, dst)) return 1;
            undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
            const uint16_t ols = dlc->loop_start, olen = dlc->length;
            clip_page_copy(dlc, src, dst, cut);
            if (dlc->loop_start != ols || dlc->length != olen) {
                uint16_t le = (uint16_t)(dlc->loop_start + dlc->length);
                if (tr->drum_current_step[lane_idx] < dlc->loop_start
                        || tr->drum_current_step[lane_idx] >= le)
                    tr->drum_current_step[lane_idx] = dlc->loop_start;
                if (inst->playing)
                    drum_lane_anchor_playhead(inst, tr, lane_idx, dlc);
            }
            clip_migrate_to_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        if (!strcmp(p2, "_clip_resolution_zoom")) {
            if (tr->recording) return 1;
            int idx = clamp_i(my_atoi(val), 0, 5);
            uint16_t new_tps = TPS_VALUES[idx];
            uint16_t old_tps = dlc->ticks_per_step;
            if (new_tps == old_tps) return 1;
            if (dlc->loop_start) return 1;     /* needs the loop at step 1 (CROP FIRST) */
            /* The lane's loop window keeps its time: see clip_resolution_zoom. */
            uint32_t ls_ticks  = (uint32_t)dlc->loop_start * (uint32_t)old_tps;
            uint32_t end_ticks = ls_ticks + (uint32_t)dlc->length * (uint32_t)old_tps;
            uint32_t new_ls32  = ls_ticks / new_tps;
            uint32_t new_len32 = (end_ticks + (uint32_t)new_tps - 1) / (uint32_t)new_tps - new_ls32;
            if (new_len32 < 1 || new_ls32 + new_len32 > dlc->cap) return 1;
            uint32_t abs_tick = (uint32_t)tr->drum_current_step[lane_idx] * (uint32_t)old_tps
                              + tr->drum_tick_in_step[lane_idx];
            dlc->ticks_per_step = new_tps;
            dlc->length = (uint16_t)new_len32;
            dlc->loop_start = (uint16_t)new_ls32;
            tr->drum_current_step[lane_idx] = (uint16_t)(abs_tick / (uint32_t)new_tps);
            tr->drum_tick_in_step[lane_idx] = abs_tick % (uint32_t)new_tps;
            {
                uint16_t _le = (uint16_t)(dlc->loop_start + dlc->length);
                if (tr->drum_current_step[lane_idx] < dlc->loop_start
                        || tr->drum_current_step[lane_idx] >= _le) {
                    tr->drum_current_step[lane_idx] = dlc->loop_start;
                    tr->drum_tick_in_step[lane_idx] = 0;
                }
            }
            clip_build_steps_from_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        /* tN_lL_step_S_toggle  val="vel"
         * Empty step: add lane note, activate. Active: deactivate. Inactive-with-note: reactivate. */
        if (!strcmp(p2, "_pfx_set")) {
            /* val = "pfx_key value" — apply pfx param to this lane's pfx_params */
            const char *sp = val;
            char pfx_key[64]; int ki = 0;
            while (*sp && *sp != ' ' && ki < 63) pfx_key[ki++] = *sp++;
            pfx_key[ki] = '\0';
            while (*sp == ' ') sp++;
            if (!strcmp(pfx_key, "pfx_reset") || !strcmp(pfx_key, "pfx_noteFx_reset") ||
                !strcmp(pfx_key, "pfx_harm_reset") || !strcmp(pfx_key, "pfx_delay_reset"))
                /* The DRUM clip's snapshot (it holds each lane's pfx_params).
                 * undo_begin_single snapshotted the hidden melodic clip and
                 * discarded the armed drum undo (2026-10-04 review). */
                undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
            drum_pfx_set(inst, tr, &dlane->pfx_params, &tr->drum_lane_pfx[lane_idx], pfx_key, sp);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }
        /* tN_lL_lgto_apply: destructive legato on this drum lane's clip.
         * Each note's gate becomes (next-active-tick − this-tick); last-
         * active note's gate fills to clip_end. Undoable. */
        if (!strcmp(p2, "_lgto_apply")) {
            if (dlc->loop_start) return 1;     /* needs the loop at step 1 (CROP FIRST) */
            undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
            apply_legato_to_clip(&dlane->clip);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strcmp(p2, "_pfx_reset")) {
            undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);   /* see the lane pfx_set reset above */
            drum_pfx_set(inst, tr, &dlane->pfx_params, &tr->drum_lane_pfx[lane_idx], "pfx_reset", "1");
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        /* tN_lL_copy_to "dstLane" — copy active clip's lane L to dstLane; preserve dst midi_note */
        if (!strcmp(p2, "_copy_to")) {
            int dstLane = clamp_i(my_atoi(val), 0, DRUM_LANES - 1);
            if (dstLane == lane_idx) return 1;
            if (drum_clip_grown(tr->drum_clips[(int)tr->active_clip])) return 1;   /* a grown lane: refused, as clip copy */
            {
                drum_clip_t *cdc = tr->drum_clips[(int)tr->active_clip];
                const clip_t *sc = &dlr->clip;
                /* An unowned source onto an unowned destination copies the
                 * defaults onto the defaults: the lanes stay shared. */
                const int lanes_noop = !dl_owned(cdc, lane_idx) && !dl_owned(cdc, dstLane);
                drum_lane_t *dst = lanes_noop ? NULL : dl_w(inst, cdc, dstLane);
                if (!lanes_noop && !dst) return 1;
                undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
                if (dst) {
                uint8_t dst_midi_note = dst->midi_note;
                memcpy(dst->clip.steps,            sc->steps,            SEQ_STEPS);
                memcpy(dst->clip.step_notes,       sc->step_notes,       SEQ_STEPS * 8);
                memcpy(dst->clip.step_note_count,  sc->step_note_count,  SEQ_STEPS);
                memcpy(dst->clip.step_vel,         sc->step_vel,         SEQ_STEPS);
                memcpy(dst->clip.step_gate,        sc->step_gate,        SEQ_STEPS * sizeof(uint16_t));
                memcpy(dst->clip.note_tick_offset, sc->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
                memcpy(dst->clip.step_iter,    sc->step_iter,    SEQ_STEPS);
                memcpy(dst->clip.step_random,  sc->step_random,  SEQ_STEPS);
                memcpy(dst->clip.step_ratchet, sc->step_ratchet, SEQ_STEPS);
                memcpy(dst->clip.step_xrev, sc->step_xrev, SEQ_STEPS);
                memcpy(dst->clip.step_xsemi, sc->step_xsemi, SEQ_STEPS);
                memcpy(dst->clip.step_xstart, sc->step_xstart, SEQ_STEPS);
                memcpy(dst->clip.step_xlen, sc->step_xlen, SEQ_STEPS);
                dst->clip.length        = sc->length;
                dst->clip.loop_start    = sc->loop_start;
                dst->clip.ticks_per_step = sc->ticks_per_step;
                dst->clip.playback_dir   = sc->playback_dir;
                dst->clip.playback_audio_reverse = sc->playback_audio_reverse;
                dst->clip.pp_dir_state   = initial_pp_dir(dst->clip.playback_dir);
                dst->clip.active        = sc->active;
                dst->midi_note          = dst_midi_note;
                dst->pfx_params         = dlr->pfx_params;
                clip_migrate_to_notes(&dst->clip);
                }
                drum_pfx_apply_params(&tr->drum_lane_pfx[dstLane], &dl_r(cdc, dstLane)->pfx_params);
                /* Copy repeat groove params */
                tr->drum_repeat_gate[dstLane]     = tr->drum_repeat_gate[lane_idx];
                tr->drum_repeat_gate_len[dstLane] = tr->drum_repeat_gate_len[lane_idx];
                memcpy(tr->drum_repeat_vel_scale[dstLane], tr->drum_repeat_vel_scale[lane_idx], 8);
                memcpy(tr->drum_repeat_nudge[dstLane],     tr->drum_repeat_nudge[lane_idx],     8);
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
            }
            return 1;
        }

        /* tN_lL_cut_to "dstLane" — copy then clear src; atomic undo */
        if (!strcmp(p2, "_cut_to")) {
            int dstLane = clamp_i(my_atoi(val), 0, DRUM_LANES - 1);
            if (dstLane == lane_idx) return 1;
            if (drum_clip_grown(tr->drum_clips[(int)tr->active_clip])) return 1;   /* a grown lane: refused, as clip cut */
            {
                drum_lane_t *dst = dl_w(inst, tr->drum_clips[(int)tr->active_clip], dstLane);
                if (!dst) return 1;
                uint8_t dst_midi_note = dst->midi_note;
                uint8_t src_midi_note = dlane->midi_note;
                undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
                memcpy(dst->clip.steps,            dlc->steps,            SEQ_STEPS);
                memcpy(dst->clip.step_notes,       dlc->step_notes,       SEQ_STEPS * 8);
                memcpy(dst->clip.step_note_count,  dlc->step_note_count,  SEQ_STEPS);
                memcpy(dst->clip.step_vel,         dlc->step_vel,         SEQ_STEPS);
                memcpy(dst->clip.step_gate,        dlc->step_gate,        SEQ_STEPS * sizeof(uint16_t));
                memcpy(dst->clip.note_tick_offset, dlc->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
                memcpy(dst->clip.step_iter,    dlc->step_iter,    SEQ_STEPS);
                memcpy(dst->clip.step_random,  dlc->step_random,  SEQ_STEPS);
                memcpy(dst->clip.step_ratchet, dlc->step_ratchet, SEQ_STEPS);
                memcpy(dst->clip.step_xrev, dlc->step_xrev, SEQ_STEPS);
                memcpy(dst->clip.step_xsemi, dlc->step_xsemi, SEQ_STEPS);
                memcpy(dst->clip.step_xstart, dlc->step_xstart, SEQ_STEPS);
                memcpy(dst->clip.step_xlen, dlc->step_xlen, SEQ_STEPS);
                dst->clip.length        = dlc->length;
                dst->clip.loop_start    = dlc->loop_start;
                dst->clip.ticks_per_step = dlc->ticks_per_step;
                dst->clip.playback_dir   = dlc->playback_dir;
                dst->clip.playback_audio_reverse = dlc->playback_audio_reverse;
                dst->clip.pp_dir_state   = initial_pp_dir(dst->clip.playback_dir);
                dst->clip.active        = dlc->active;
                dst->midi_note          = dst_midi_note;
                clip_migrate_to_notes(&dst->clip);
                /* Move repeat groove params */
                tr->drum_repeat_gate[dstLane]     = tr->drum_repeat_gate[lane_idx];
                tr->drum_repeat_gate_len[dstLane] = tr->drum_repeat_gate_len[lane_idx];
                memcpy(tr->drum_repeat_vel_scale[dstLane], tr->drum_repeat_vel_scale[lane_idx], 8);
                memcpy(tr->drum_repeat_nudge[dstLane],     tr->drum_repeat_nudge[lane_idx],     8);
                tr->drum_repeat_gate[lane_idx]     = 0xFF;
                tr->drum_repeat_gate_len[lane_idx] = 8;
                memset(tr->drum_repeat_vel_scale[lane_idx], 255, 8);
                memset(tr->drum_repeat_nudge[lane_idx],     0,   8);
                drum_lane_note_off_imm(inst, tr, src_midi_note);
                lane_release(inst, dlane);
                clip_init(dlc);
                dlane->midi_note = src_midi_note;
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
            }
            return 1;
        }

        /* tN_lL_euclid_stamp  val="prevN newN vel"
         * Atomic Euclid diff: unstamp positions in (prev \ new), stamp positions in (new \ prev).
         * Hand-edits at non-Euclid positions are preserved. */
        if (!strcmp(p2, "_euclid_stamp")) {
            int prevN = 0, newN = 0, vel = SEQ_VEL;
            {
                const char *sp = val;
                prevN = my_atoi(sp);
                while (*sp && *sp != ' ') sp++;
                while (*sp == ' ') sp++;
                newN = my_atoi(sp);
                while (*sp && *sp != ' ') sp++;
                while (*sp == ' ') sp++;
                if (*sp) vel = my_atoi(sp);
            }
            vel = clamp_i(vel, 1, 127);
            int len = (int)dlc->length;
            if (len <= 0) return 1;
            if (prevN < 0) prevN = 0; if (prevN > len) prevN = len;
            if (newN  < 0) newN  = 0; if (newN  > len) newN  = len;
            if (prevN == newN) return 1;
            /* a grown lane's length passes 256: the positions live off the stack */
            static int old_pos[CLIP_CAP_MAX], new_pos[CLIP_CAP_MAX];
            int no = bjorklund_positions(prevN, len, old_pos);
            int nn = bjorklund_positions(newN,  len, new_pos);
            /* Both arrays are ascending. Merge-walk to compute symmetric difference. */
            int io = 0, in_ = 0;
            while (io < no || in_ < nn) {
                int op = (io < no) ? old_pos[io] : CLIP_CAP_MAX;
                int np = (in_ < nn) ? new_pos[in_] : CLIP_CAP_MAX;
                if (op == np) { io++; in_++; continue; }
                if (op < np) {
                    /* old-only: unstamp (clear step) */
                    int s = op;
                    if (dlc->steps[s] || dlc->step_note_count[s]) {
                        dlc->steps[s]           = 0;
                        dlc->step_note_count[s]  = 0;
                        dlc->step_vel[s]         = (uint8_t)SEQ_VEL;
                        dlc->step_gate[s]        = (uint16_t)GATE_TICKS;
                        memset(dlc->note_tick_offset[s], 0, sizeof(dlc->note_tick_offset[s]));
                        memset(dlc->step_notes[s], 0, 8);
                        dlc->step_iter[s]        = 0;
                        dlc->step_random[s]      = 0;
                        dlc->step_ratchet[s]     = 0;
                        drum_lane_note_off_imm(inst, tr, dlane->midi_note);
                    }
                    io++;
                } else {
                    /* new-only: stamp (activate step with lane note) */
                    int s = np;
                    if (dlc->step_note_count[s] == 0) {
                        dlc->step_notes[s][0]      = dlane->midi_note;
                        dlc->step_note_count[s]     = 1;
                        dlc->step_vel[s]            = (uint8_t)vel;
                        dlc->step_gate[s]           = (uint16_t)GATE_TICKS;
                        dlc->note_tick_offset[s][0] = 0;
                        dlc->steps[s]               = 1;
                    } else {
                        /* Has notes (possibly hand-placed): just ensure active */
                        dlc->steps[s] = 1;
                    }
                    in_++;
                }
            }
            { int i, any = 0;
              for (i = 0; i < (int)dlc->length; i++) if (dlc->steps[i]) { any = 1; break; }
              dlc->active = (uint8_t)any; }
            clip_migrate_to_notes(dlc);
            rui_mark(inst, tidx, (int)tr->active_clip);
            inst->state_dirty = 1;
            return 1;
        }

        if (!strncmp(p2, "_step_", 6)) {
            const char *q = p2 + 6;
            int sidx = 0;
            while (*q >= '0' && *q <= '9') { sidx = sidx * 10 + (*q++ - '0'); }
            if (sidx < 0 || sidx >= (int)dlc->cap) return 1;

            if (!strcmp(q, "_toggle")) {
                int vel = clamp_i(my_atoi(val), 1, 127);
                if (vel == 0) vel = SEQ_VEL;
                if (dlc->step_note_count[sidx] == 0) {
                    /* Empty: add lane note and activate */
                    dlc->step_notes[sidx][0]       = dlane->midi_note;
                    dlc->step_note_count[sidx]      = 1;
                    dlc->step_vel[sidx]             = (uint8_t)vel;
                    dlc->step_gate[sidx]            = (uint16_t)GATE_TICKS;
                    dlc->note_tick_offset[sidx][0]  = 0;
                    dlc->steps[sidx]                = 1;
                } else {
                    /* Has note: toggle active/inactive */
                    int was_on = dlc->steps[sidx];
                    dlc->steps[sidx] = was_on ? 0 : 1;
                    if (was_on) drum_lane_note_off_imm(inst, tr, dlane->midi_note);
                }
                { int i, any = 0;
                  for (i = 0; i < (int)dlc->cap; i++) if (dlc->steps[i]) { any = 1; break; }
                  dlc->active = (uint8_t)any; }
                clip_migrate_to_notes(dlc);
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_clear")) {
                /* Undoable, as the melodic step clear is (2026-10-04 review:
                 * Delete + step on a drum lane said NOTHING TO UNDO, or undid
                 * an older edit). */
                undo_begin_drum_clip(inst, tidx, (int)tr->active_clip);
                dlc->steps[sidx]          = 0;
                dlc->step_note_count[sidx] = 0;
                dlc->step_vel[sidx]        = (uint8_t)SEQ_VEL;
                dlc->step_gate[sidx]       = (uint16_t)GATE_TICKS;
                memset(dlc->note_tick_offset[sidx], 0, sizeof(dlc->note_tick_offset[sidx]));
                dlc->step_iter[sidx]       = 0;
                dlc->step_random[sidx]     = 0;
                dlc->step_ratchet[sidx]    = 0;
                { int i, any = 0;
                  for (i = 0; i < (int)dlc->cap; i++) if (dlc->steps[i]) { any = 1; break; }
                  dlc->active = (uint8_t)any; }
                clip_migrate_to_notes(dlc);
                pfx_note_off_imm(inst, tr, dlane->midi_note);
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_vel")) {
                if (dlc->step_note_count[sidx] == 0) return 1;
                dlc->step_vel[sidx] = (uint8_t)clamp_i(my_atoi(val), 0, 127);
                clip_migrate_to_notes(dlc);
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_gate")) {
                if (dlc->step_note_count[sidx] == 0) return 1;
                dlc->step_gate[sidx] = (uint16_t)clamp_i(my_atoi(val), 1, 65535);
                clip_migrate_to_notes(dlc);
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_nudge")) {
                if (dlc->step_note_count[sidx] == 0) return 1;
                { int tps_m1 = dlc->ticks_per_step - 1;
                int new_val = clamp_i(my_atoi(val), -tps_m1, tps_m1);
                int delta = new_val - (int)dlc->note_tick_offset[sidx][0];
                int ni;
                for (ni = 0; ni < (int)dlc->step_note_count[sidx]; ni++) {
                    int o = (int)dlc->note_tick_offset[sidx][ni] + delta;
                    dlc->note_tick_offset[sidx][ni] = (int16_t)clamp_i(o, -tps_m1, tps_m1);
                } }
                clip_migrate_to_notes(dlc);
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_iter")) {
                int raw = clamp_i(my_atoi(val), 0, 255);
                if (raw != 0) {
                    int len = (raw >> 4) & 0xF, idx = raw & 0xF;
                    if (len < 1 || len > 8 || idx < 1 || idx > len) raw = 0;
                }
                dlc->step_iter[sidx] = (uint8_t)raw;
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_rand")) {
                dlc->step_random[sidx] = (uint8_t)clamp_i(my_atoi(val), 0, 100);
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_ratch")) {
                dlc->step_ratchet[sidx] = (uint8_t)clamp_i(my_atoi(val), 0, 4);
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_reassign")) {
                int dstStep = clamp_i(my_atoi(val), 0, (int)dlc->length - 1);
                if (dstStep == sidx) return 1;
                if (dlc->step_note_count[sidx] == 0) return 1;
                {
                    int tps_m1 = dlc->ticks_per_step - 1;
                    int offset_adjust = ((int)sidx - dstStep) * dlc->ticks_per_step;
                    int ni;
                    if (dlc->step_note_count[dstStep] == 0) {
                        for (ni = 0; ni < (int)dlc->step_note_count[sidx]; ni++) {
                            dlc->step_notes[dstStep][ni] = dlc->step_notes[sidx][ni];
                            int new_off = (int)dlc->note_tick_offset[sidx][ni] + offset_adjust;
                            dlc->note_tick_offset[dstStep][ni] =
                                (int16_t)clamp_i(new_off, -tps_m1, tps_m1);
                        }
                        dlc->step_note_count[dstStep] = dlc->step_note_count[sidx];
                        dlc->step_vel[dstStep]        = dlc->step_vel[sidx];
                        dlc->step_gate[dstStep]       = dlc->step_gate[sidx];
                        dlc->step_iter[dstStep]       = dlc->step_iter[sidx];
                        dlc->step_random[dstStep]     = dlc->step_random[sidx];
                        dlc->step_ratchet[dstStep]    = dlc->step_ratchet[sidx];
                        dlc->steps[dstStep]           = dlc->steps[sidx];
                    } else {
                        for (ni = 0; ni < (int)dlc->step_note_count[sidx]; ni++) {
                            uint8_t pitch = dlc->step_notes[sidx][ni];
                            int nj, dup = 0;
                            for (nj = 0; nj < (int)dlc->step_note_count[dstStep]; nj++) {
                                if (dlc->step_notes[dstStep][nj] == pitch) { dup = 1; break; }
                            }
                            if (dup || dlc->step_note_count[dstStep] >= 8) continue;
                            int slot = (int)dlc->step_note_count[dstStep];
                            dlc->step_notes[dstStep][slot] = pitch;
                            int new_off = (int)dlc->note_tick_offset[sidx][ni] + offset_adjust;
                            dlc->note_tick_offset[dstStep][slot] =
                                (int16_t)clamp_i(new_off, -tps_m1, tps_m1);
                            dlc->step_note_count[dstStep]++;
                        }
                        if (dlc->steps[sidx]) dlc->steps[dstStep] = 1;
                    }
                    memset(dlc->step_notes[sidx], 0, 8);
                    memset(dlc->note_tick_offset[sidx], 0, 8 * sizeof(int16_t));
                    dlc->step_note_count[sidx] = 0;
                    dlc->step_vel[sidx]        = (uint8_t)SEQ_VEL;
                    dlc->step_gate[sidx]       = (uint16_t)GATE_TICKS;
                    dlc->step_iter[sidx]       = 0;
                    dlc->step_random[sidx]     = 0;
                    dlc->step_ratchet[sidx]    = 0;
                    dlc->steps[sidx]           = 0;
                }
                {
                    int any = 0, k;
                    for (k = 0; k < (int)dlc->length; k++) if (dlc->steps[k]) { any = 1; break; }
                    dlc->active = (uint8_t)any;
                }
                clip_migrate_to_notes(dlc);
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_copy_to")) {
                /* tN_lL_step_S_copy_to — copy step data to dstStep; src unchanged */
                int dstStep = clamp_i(my_atoi(val), 0, (int)dlc->length - 1);
                if (dstStep == sidx) return 1;
                if (dlc->step_note_count[sidx] == 0) return 1;
                memcpy(dlc->step_notes[dstStep], dlc->step_notes[sidx], 8);
                memcpy(dlc->note_tick_offset[dstStep], dlc->note_tick_offset[sidx], 8 * sizeof(int16_t));
                dlc->step_note_count[dstStep] = dlc->step_note_count[sidx];
                dlc->step_vel[dstStep]        = dlc->step_vel[sidx];
                dlc->step_gate[dstStep]       = dlc->step_gate[sidx];
                dlc->step_iter[dstStep]       = dlc->step_iter[sidx];
                dlc->step_random[dstStep]     = dlc->step_random[sidx];
                dlc->step_ratchet[dstStep]    = dlc->step_ratchet[sidx];
                dlc->steps[dstStep]           = dlc->steps[sidx];
                {
                    int any = 0, k;
                    for (k = 0; k < (int)dlc->length; k++) if (dlc->steps[k]) { any = 1; break; }
                    dlc->active = (uint8_t)any;
                }
                clip_migrate_to_notes(dlc);
                rui_mark(inst, tidx, (int)tr->active_clip);
                inst->state_dirty = 1;
                return 1;
            }
        }

        /* tN_lL_repeat_gate_toggle "step" — toggle gate bit for step 0-7 */
        if (!strcmp(p2, "_repeat_gate_toggle")) {
            int step_r = clamp_i(my_atoi(val), 0, 7);
            tr->drum_repeat_gate[lane_idx] ^= (uint8_t)(1u << step_r);
            inst->state_dirty = 1;
            return 1;
        }
        /* tN_lL_repeat_gate_set "mask" — directly set gate bitmask 0-255 */
        if (!strcmp(p2, "_repeat_gate_set")) {
            tr->drum_repeat_gate[lane_idx] = (uint8_t)clamp_i(my_atoi(val), 0, 255);
            inst->state_dirty = 1;
            return 1;
        }
        /* tN_lL_repeat_gate_len "len" — set gate cycle length 1-8 */
        if (!strcmp(p2, "_repeat_gate_len")) {
            tr->drum_repeat_gate_len[lane_idx] = (uint8_t)clamp_i(my_atoi(val), 1, 8);
            inst->state_dirty = 1;
            return 1;
        }
        /* tN_lL_repeat_gate_and_len "mask len" — atomically set gate bitmask and cycle length */
        if (!strcmp(p2, "_repeat_gate_and_len")) {
            const char *sp_gl = strchr(val, ' ');
            tr->drum_repeat_gate[lane_idx]     = (uint8_t)clamp_i(my_atoi(val), 0, 255);
            tr->drum_repeat_gate_len[lane_idx] = (uint8_t)clamp_i(sp_gl ? my_atoi(sp_gl + 1) : 8, 1, 8);
            inst->state_dirty = 1;
            return 1;
        }
        /* tN_lL_repeat_vel_scale "step vel" — set the step's ABSOLUTE velocity
         * 1-127 (2026-07-18 rework; key name kept for state compat — old 0-200
         * percent values clamp into range) */
        if (!strcmp(p2, "_repeat_vel_scale")) {
            const char *sp_r = val;
            while (*sp_r == ' ') sp_r++;
            int step_r = 0;
            while (*sp_r >= '0' && *sp_r <= '9') { step_r = step_r * 10 + (*sp_r++ - '0'); }
            step_r = clamp_i(step_r, 0, 7);
            while (*sp_r == ' ') sp_r++;
            int pct_r = my_atoi(sp_r);
            pct_r = pct_r > 127 ? 255 : clamp_i(pct_r, 1, 127);   /* >127 = Thru */
            tr->drum_repeat_vel_scale[lane_idx][step_r] = (uint8_t)pct_r;
            inst->state_dirty = 1;
            return 1;
        }
        /* tN_lL_repeat_nudge "step pct" — set nudge -50..50 for step */
        if (!strcmp(p2, "_repeat_nudge")) {
            const char *sp_r = val;
            while (*sp_r == ' ') sp_r++;
            int step_r = 0;
            while (*sp_r >= '0' && *sp_r <= '9') { step_r = step_r * 10 + (*sp_r++ - '0'); }
            step_r = clamp_i(step_r, 0, 7);
            while (*sp_r == ' ') sp_r++;
            int pct_r = clamp_i(my_atoi(sp_r), -50, 50);
            tr->drum_repeat_nudge[lane_idx][step_r] = (int8_t)pct_r;
            inst->state_dirty = 1;
            return 1;
        }
        /* tN_lL_repeat_defaults "step" — reset vel_scale and nudge to defaults (not gate) */
        if (!strcmp(p2, "_repeat_defaults")) {
            int step_r = clamp_i(my_atoi(val), 0, 7);
            tr->drum_repeat_vel_scale[lane_idx][step_r] = 255;   /* Thru */
            tr->drum_repeat_nudge[lane_idx][step_r]     = 0;
            inst->state_dirty = 1;
            return 1;
        }
        /* tN_lL_repeat_groove_reset — reset all groove params for this lane */
        if (!strcmp(p2, "_repeat_groove_reset")) {
            tr->drum_repeat_gate[lane_idx]     = 0xFF;
            tr->drum_repeat_gate_len[lane_idx] = 8;
            { int s; for (s = 0; s < 8; s++) {
                tr->drum_repeat_vel_scale[lane_idx][s] = 255;   /* Thru */
                tr->drum_repeat_nudge[lane_idx][s]     = 0;
            }}
            inst->state_dirty = 1;
            return 1;
        }
        return 1;  /* lane key, unknown sub-op: CONSUME (never leak to pfx catch-all) */
    }

    return 0;  /* not a lane key: fall through to sibling tN_ handlers */
}
