/* FILE-SCOPE HANDLER for set_param()'s tN_cC_* per-clip keys -- part of the
 * seq8.c single translation unit; #included at FILE scope by
 * seq8_set_param.c (immediately before set_param), NOT a standalone TU;
 * never compile or lint this file on its own. Fourth Stage B handler
 * (phase 4B group 4): the former mid-function segment is now a real
 * static int sp_track_clip(sp_ctx_t *).
 * Covers the single sub[0]=='c' clip block: remote-UI note ops, the nested
 * _step_ parser, per-clip resolution, playback dir, loop window, CC-lane
 * (_k0.._k7) setters, _pfx_set, conductor fields, and the clears/resets.
 * This block declares and uses its own local `cidx` -- fully self-contained.
 * See also sp_track_misc.c (active-clip-level keys: clip_length, playback
 * dir, nudge, stretch, plus the pfx_set catch-all tail).
 * Returns 1 when the key was a clip key (sub[0]=='c' + digit) -- the clip
 * block CONSUMES it even if the sub-op is unknown, so unmatched tN_cC_*
 * keys never leak to the pfx catch-all in sp_track_misc. Returns 0 only
 * when sub is not a clip key, to fall through to the sibling tN_ handlers.
 * Carries the _length rui_rev freeze-fix (the
 * `if (!tr->recording) rui_mark(inst, tidx, cidx);` guard, pinned by test_rui_rev).
 * The tN_ guard and the tidx/sub/tr locals live in the parent dispatcher
 * now (seq8_set_param.c). */
static int sp_track_clip(sp_ctx_t *cx) {
    seq8_instance_t *inst = cx->inst;
    const char *val = cx->val;
    int tidx = cx->tidx;
    seq8_track_t *tr = cx->tr;
    const char *sub = cx->sub;

    if (sub[0] == 'c' && sub[1] >= '0' && sub[1] <= '9') {
        int cidx = 0;
        const char *p = sub + 1;
        /* Cap while accumulating: a >=10-digit index would overflow int
         * (negative -> clips[] OOB); keep consuming digits so p still
         * lands on the subkey, the bound check below rejects it. */
        while (*p >= '0' && *p <= '9') {
            if (cidx < CLIP_SLOTS) cidx = cidx * 10 + (*p - '0');
            p++;
        }
        if (!clip_idx_ok(cidx)) return 1;
        if (cidx >= CLIP_HID0) hid_row_ensure(inst, cidx - CLIP_HID0);
        clip_t *cl = &tr->clips[cidx];

        /* tN_cC_ruisel "[lane]": select this clip as the remote-UI snapshot
         * target. Optional arg = drum lane index (-1/absent = melodic).
         * MUST bump rev: the snapshot's content is keyed on rui_sel_*, so a
         * selection change changes what "state" returns — without a bump the
         * manager's rev gate never re-reads and the browser shows the OLD
         * clip until an unrelated edit (the browser's own reseed is rejected
         * inside its post-edit suppress window at an unchanged rev). */
        if (!strcmp(p, "_ruisel")) {
            if (tr->pad_mode == PAD_MODE_DRUM) (void)drum_clip_ensure(inst, tr, cidx);
            inst->rui_sel_track = (uint8_t)tidx;
            inst->rui_sel_clip  = (uint8_t)cidx;
            inst->rui_sel_lane  = (val && val[0] && val[0] != '-') ?
                                      (int16_t)clamp_i(my_atoi(val), 0, DRUM_LANES - 1) : -1;
            rui_mark(inst, tidx, cidx);
            return 1;
        }

        /* The active-clip keys, told which clip: a drum lane's keys
         * (tN_cC_lL_<op>), the whole-clip ones (tN_cC_all_lanes_<op>) and the
         * melodic transforms (tN_cC_<op>). The browser edits any clip it
         * shows — a song region's, or a Session clip that is not playing. */
        {
            const int drum = tr->pad_mode == PAD_MODE_DRUM;
            const int lane = p[0] == '_' && p[1] == 'l' && p[2] >= '0' && p[2] <= '9';
            const int all  = !strncmp(p, "_all_lanes_", 11);
            const int xf   = !strcmp(p, "_clock_shift") || !strcmp(p, "_nudge") || !strcmp(p, "_beat_stretch")
                          || !strcmp(p, "_loop_double_fill") || !strcmp(p, "_crop") || !strcmp(p, "_lgto_apply");
            if (lane || all || xf) {
                /* (a lane key never turns another kind of track into a drum
                 * track here, as the bare tN_lL_ form may) */
                if (drum != (lane || all)) return 1;
                if (drum && !drum_clip_ensure(inst, tr, cidx)) return 1;
                sp_ctx_t to = { .inst = inst, .key = cx->key, .val = val, .tidx = tidx, .tr = tr,
                                .sub = p + 1, .clip1 = cidx + 1 };
                return lane ? sp_track_drum(&to) : all ? sp_track_drum2(&to) : sp_track_misc(&to);
            }
        }

        /* Remote-UI piano-roll note edits (melodic clip). Each writes notes[]
         * directly then re-derives steps[] via clip_note_finalize. */
        /* An Audio step holds one slice: an add or move keeps only the note it lands. */
        const int au = pad_mode_sampled(tr->pad_mode);
        if (!strcmp(p, "_note_add"))    { if (clip_note_apply_op(cl, 'a', val)) { if (au) clip_note_keep_one(cl, 'a', val); clip_note_finalize(inst, cl, tidx, cidx); } return 1; }
        if (!strcmp(p, "_note_del"))    { if (clip_note_apply_op(cl, 'd', val)) clip_note_finalize(inst, cl, tidx, cidx); return 1; }
        if (!strcmp(p, "_note_move"))   { if (clip_note_apply_op(cl, 'm', val)) { if (au) clip_note_keep_one(cl, 'm', val); clip_note_finalize(inst, cl, tidx, cidx); } return 1; }
        if (!strcmp(p, "_note_resize")) { if (clip_note_apply_op(cl, 'r', val)) clip_note_finalize(inst, cl, tidx, cidx); return 1; }
        if (!strcmp(p, "_note_vel"))    { if (clip_note_apply_op(cl, 'v', val)) clip_note_finalize(inst, cl, tidx, cidx); return 1; }
        if (!strcmp(p, "_notes_op")) {
            /* batch: "<op> args; <op> args; ..." — one finalize for the lot */
            const char *s = val; int changed = 0;
            while (*s) {
                while (*s == ' ' || *s == ';') s++;
                if (!*s) break;
                char op = *s++;
                while (*s == ' ') s++;
                changed |= clip_note_apply_op(cl, op, s);
                while (*s && *s != ';') s++;   /* advance to next ';' */
            }
            /* Audio: one slice per step, once the whole batch has landed (a
             * nudge of several notes must not drop one that is moving too),
             * walked LAST op first so the last slice placed in a step wins. */
            if (changed && au) {
                const char *end = val + strlen(val);
                while (end > val) {
                    const char *b = end;
                    while (b > val && b[-1] != ';') b--;
                    const char *q = b;
                    while (q < end && *q == ' ') q++;
                    if (q < end) {
                        char op = *q++;
                        while (q < end && *q == ' ') q++;
                        if (op == 'a' || op == 'm') clip_note_keep_one(cl, op, q);
                    }
                    end = (b > val) ? b - 1 : val;
                }
            }
            if (changed) clip_note_finalize(inst, cl, tidx, cidx);
            return 1;
        }

        /* tN_cC_import "<flags> <res_idx> <length_steps>|a tick pitch vel gate;…"
         * — fill clip C from an imported MIDI file in ONE step: one undo unit,
         * one silence, one finalize. flags bit0 = replace (wipe the clip's notes
         * first). A melodic clip's pad-pressure automation is cleared here; the
         * UI clears its parameter automation with `pa_clear` straight after.
         * Sets the clip's resolution (TPS_VALUES[res_idx]) and length, loop
         * from 0. On a DRUM track each note lands on the lane of clip C whose
         * pitch it matches; a pitch no lane plays is dropped. Drum lane note ops
         * elsewhere address only the active clip, which is why this is one key.
         * Refused while the track records. */
        if (!strcmp(p, "_import")) {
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
            uint16_t tps = TPS_VALUES[ridx];
            int is_active = ((int)tr->active_clip == cidx);
            int is_drum = (tr->pad_mode == PAD_MODE_DRUM);

            if (is_drum) {
                /* (a drum clip from the ring, never allocated here; the ring
                 * empty, the import is not taken) */
                if (!drum_clip_ensure(inst, tr, cidx)) return 1;
                drum_clip_t *dc = tr->drum_clips[cidx];
                undo_begin_drum_clip(inst, tidx, cidx);
                if (is_active) silence_track_notes_v2(inst, tr);
                int l;
                for (l = 0; l < DRUM_LANES; l++) {
                    /* An unowned lane has no notes to wipe or rescale: it needs
                     * memory only when the new grid differs from the defaults. */
                    drum_lane_t *wl = (dl_owned(dc, l) || tps != TICKS_PER_STEP
                                       || len != SEQ_STEPS_DEFAULT) ? dl_w(inst, dc, l) : NULL;
                    if (wl) {
                        clip_t *lc = &wl->clip;
                        if (flags & 1) clip_wipe_notes(lc);
                        clip_import_frame(lc, tps, (uint16_t)len);
                    }
                    if (is_active) {
                        if (inst->playing) drum_lane_anchor_dc(inst, tr, dc, l);
                        else { tr->drum_current_step[l] = 0; tr->drum_tick_in_step[l] = 0; }
                    }
                }
                uint32_t touched = 0;
                while (*ops) {
                    while (*ops == ' ' || *ops == ';') ops++;
                    if (*ops != 'a') { while (*ops && *ops != ';') ops++; continue; }
                    ops++;
                    /* "tick pitch vel gate" → lane of `pitch`, then "tick vel gate" */
                    long a[4] = {0, 0, SEQ_VEL, GATE_TICKS}; int na = 0;
                    while (na < 4) {
                        while (*ops == ' ') ops++;
                        if (!*ops || *ops == ';') break;
                        a[na++] = my_atoi(ops);
                        while (*ops && *ops != ' ' && *ops != ';') ops++;
                    }
                    if (na < 2) continue;
                    for (l = 0; l < DRUM_LANES; l++) {
                        if (tr->drum_lane_note[l] != (uint8_t)a[1]) continue;
                        char buf[48];
                        snprintf(buf, sizeof buf, "%ld %ld %ld", a[0], a[2], a[3]);
                        drum_lane_t *wl = dl_w(inst, dc, l);
                        if (wl && lane_note_apply_op(&wl->clip, tr->drum_lane_note[l], 'a', buf))
                            touched |= (1u << l);
                        break;
                    }
                }
                for (l = 0; l < DRUM_LANES; l++) {
                    drum_lane_t *wl = dl_rt(dc, l);
                    if (!((touched & (1u << l)) || (flags & 1))) continue;
                    if (wl) clip_note_finalize(inst, &wl->clip, tidx, cidx);
                    else { rui_mark(inst, tidx, cidx); inst->state_dirty = 1; }   /* unowned: nothing to rebuild */
                }
            } else {
                undo_begin_single(inst, tidx, cidx);
                /* An import replaces the clip's automation too (Josh, 2026-09-23):
                 * its pad-pressure lanes here, its parameter automation by the
                 * `pa_clear` the UI queues right behind this key — both after
                 * the snapshot above, so one Undo brings them back. */
                at_clear(tr, cidx);
                memset(tr->at_last_sent, 0xFF, AT_MAX_LANES);
                if (is_active) { silence_track_notes_v2(inst, tr); pfx_sync_from_clip(tr); }
                if (flags & 1) clip_wipe_notes(cl);
                clip_import_frame(cl, tps, (uint16_t)len);
                if (is_active) {
                    /* Playing: land in phase with the master clock, as a mid-play
                     * clip switch does. Stopped: the playhead stays inside the clip. */
                    if (inst->playing) melodic_anchor_playhead(inst, tr, cl);
                    else {
                        if (tr->tick_in_step >= tps) tr->tick_in_step = 0;
                        if (tr->current_step >= cl->length) tr->current_step = 0;
                    }
                }
                while (*ops) {
                    while (*ops == ' ' || *ops == ';') ops++;
                    if (*ops != 'a') { while (*ops && *ops != ';') ops++; continue; }
                    clip_note_apply_op(cl, 'a', ops + 1);
                    while (*ops && *ops != ';') ops++;
                }
                clip_note_finalize(inst, cl, tidx, cidx);
            }
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }

        /* tN_cC_resolution "idx" (0-5): change THIS clip's ticks_per_step and
         * rescale its notes proportionally — remote-UI per-clip variant of
         * clip_resolution (which only targets the active clip). */
        if (!strcmp(p, "_resolution")) {
            if (tr->recording) return 1;
            int ridx = clamp_i(my_atoi(val), 0, 5);
            uint16_t new_tps = TPS_VALUES[ridx];
            uint16_t old_tps = cl->ticks_per_step;
            if (new_tps == old_tps || old_tps == 0) return 1;
            uint32_t gmax_res = (uint32_t)cl->cap * new_tps;
            if (gmax_res > 65535) gmax_res = 65535;
            for (uint16_t ni = 0; ni < cl->note_count; ni++) {
                note_t *n = &cl->notes[ni];
                n->tick = (uint32_t)((uint64_t)n->tick * new_tps / old_tps);
                uint32_t ng = (uint32_t)((uint64_t)n->gate * new_tps / old_tps);
                if (ng < 1) ng = 1;
                if (ng > gmax_res) ng = gmax_res;
                n->gate = (uint16_t)ng;
            }
            cl->ticks_per_step = new_tps;
            if (cidx == tr->active_clip && old_tps > 0) {
                tr->tick_in_step = (uint32_t)((uint64_t)tr->tick_in_step * new_tps / old_tps);
                if (tr->tick_in_step >= new_tps) tr->tick_in_step = 0;
            }
            clip_build_steps_from_notes(cl);
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }

        if (!strcmp(p, "_undo_checkpoint")) {
            /* tN_cC_undo_checkpoint — snapshot this clip as the undo unit for a
             * SESSION of edits that follows. The per-step entry ops (_toggle,
             * _add, _gate) deliberately take no snapshot of their own, so one
             * checkpoint here makes an entire step-record session (or any
             * multi-op gesture that adopts it) a single undo/redo unit: the
             * next undo_restore returns the clip to this moment. */
            undo_begin_single(inst, tidx, cidx);
            return 1;
        }

        if (!strncmp(p, "_step_", 6)) {
            const char *q = p + 6;
            int sidx = 0;
            while (*q >= '0' && *q <= '9') { sidx = sidx * 10 + (*q++ - '0'); }
            if (sidx < 0 || sidx >= (int)cl->cap) return 1;

            if (!strcmp(q, "_toggle")) {
                /* tN_cC_step_S_toggle val="note [velocity [0..127]]"
                 * If note present: remove it. If absent and room: add it.
                 * Activates/deactivates step as count crosses 0.
                 * On first note added to empty step: sets step_vel from optional field. */
                const char *tp = val;
                int note = clamp_i(my_atoi(tp), 0, 127);
                while (*tp && *tp != ' ') tp++;
                int tvel = (*tp == ' ') ? clamp_i(my_atoi(tp + 1), 0, 127) : SEQ_VEL;
                int has_tvel = (*tp == ' ');
                int n, found = -1;
                for (n = 0; n < (int)cl->step_note_count[sidx]; n++) {
                    if (cl->step_notes[sidx][n] == (uint8_t)note) { found = n; break; }
                }
                if (found >= 0) {
                    /* remove: shift remaining notes and offsets down */
                    for (n = found; n < (int)cl->step_note_count[sidx] - 1; n++) {
                        cl->step_notes[sidx][n] = cl->step_notes[sidx][n + 1];
                        cl->note_tick_offset[sidx][n] = cl->note_tick_offset[sidx][n + 1];
                    }
                    cl->step_notes[sidx][cl->step_note_count[sidx] - 1] = 0;
                    cl->note_tick_offset[sidx][cl->step_note_count[sidx] - 1] = 0;
                    cl->step_note_count[sidx]--;
                    if (cl->step_note_count[sidx] == 0) {
                        cl->steps[sidx] = 0;
                        /* The step is empty now: its conditions go with its
                         * last note, as a step tap (`_clear`) takes them (Josh,
                         * 2026-10-05). Kept, they sat invisible on a dark step
                         * and came back on the next note added there. */
                        cl->step_iter[sidx]    = 0;
                        cl->step_random[sidx]  = 0;
                        cl->step_ratchet[sidx] = 0;
                        cl->step_xrev[sidx] = 0;
                        cl->step_xsemi[sidx] = 0;
                        cl->step_xstart[sidx] = 0;
                        cl->step_xlen[sidx] = 0;
                    }
                } else if (cl->step_note_count[sidx] < 8) {
                    /* Audio: a step holds one slice — the new one replaces it. */
                    if (pad_mode_sampled(tr->pad_mode)) cl->step_note_count[sidx] = 0;
                    int was_empty = (cl->step_note_count[sidx] == 0);
                    int ni2 = (int)cl->step_note_count[sidx];
                    cl->step_notes[sidx][ni2] = (uint8_t)note;
                    cl->note_tick_offset[sidx][ni2] = 0;
                    cl->step_note_count[sidx]++;
                    if (cl->step_note_count[sidx] == 1)
                        cl->steps[sidx] = 1;
                    if (was_empty && has_tvel)
                        cl->step_vel[sidx] = (uint8_t)tvel;
                }
                /* else: 8-note limit reached — silent no-op */
                {
                    int i, any = 0;
                    for (i = 0; i < (int)cl->cap; i++) if (cl->steps[i]) { any = 1; break; }
                    cl->active = (uint8_t)any;
                }
                clip_migrate_to_notes(cl);
                rui_mark(inst, tidx, cidx);
                inst->state_dirty = 1;   /* step _toggle: a saved edit */
                return 1;
            }

            if (!strcmp(q, "_add")) {
                /* tN_cC_step_S_add val="p1 o1 v1 [p2 o2 v2 ...]"
                 * One or more space-separated note triplets (pitch offset velocity).
                 * Add-only per note; vel on first note of empty step sets step_vel. */
                const char *p = val;
                int any_added = 0;
                while (*p) {
                    while (*p == ' ') p++;
                    if (!*p) break;
                    int note = clamp_i(my_atoi(p), 0, 127);
                    while (*p && *p != ' ') p++;
                    int offset_val = 0, vel_val = SEQ_VEL, has_vel = 0;
                    if (*p == ' ') {
                        p++;
                        offset_val = clamp_i(my_atoi(p), -(cl->ticks_per_step-1), (cl->ticks_per_step-1));
                        while (*p && *p != ' ') p++;
                        if (*p == ' ') {
                            p++;
                            vel_val = clamp_i(my_atoi(p), 0, 127);
                            has_vel = 1;
                            while (*p && *p != ' ') p++;
                        }
                    }
                    int n, found = 0;
                    for (n = 0; n < (int)cl->step_note_count[sidx]; n++) {
                        if (cl->step_notes[sidx][n] == (uint8_t)note) { found = 1; break; }
                    }
                    if (!found && cl->step_note_count[sidx] < 8) {
                        int ni2 = (int)cl->step_note_count[sidx];
                        int was_empty = (ni2 == 0);
                        cl->step_notes[sidx][ni2] = (uint8_t)note;
                        cl->note_tick_offset[sidx][ni2] = (int16_t)offset_val;
                        cl->step_note_count[sidx]++;
                        if (cl->step_note_count[sidx] == 1) cl->steps[sidx] = 1;
                        if (was_empty && has_vel) cl->step_vel[sidx] = (uint8_t)vel_val;
                        any_added = 1;
                    }
                }
                if (any_added) {
                    int i, any = 0;
                    for (i = 0; i < (int)cl->cap; i++) if (cl->steps[i]) { any = 1; break; }
                    cl->active = (uint8_t)any;
                    if (tr->recording) LRS_SET(tr, sidx);
                    clip_migrate_to_notes(cl);
                    rui_mark(inst, tidx, cidx);
                    inst->state_dirty = 1;   /* step _add: a saved edit */
                }
                return 1;
            }

            if (!strcmp(q, "_clear")) {
                /* tN_cC_step_S_clear — atomically deactivate step and wipe all step data */
                undo_begin_single(inst, tidx, cidx);
                cl->steps[sidx] = 0;
                memset(cl->step_notes[sidx], 0, 8);
                cl->step_note_count[sidx] = 0;
                cl->step_vel[sidx]        = (uint8_t)SEQ_VEL;
                cl->step_gate[sidx]       = (uint16_t)GATE_TICKS;
                memset(cl->note_tick_offset[sidx], 0, 8 * sizeof(int16_t));
                cl->step_iter[sidx]       = 0;
                cl->step_random[sidx]     = 0;
                cl->step_ratchet[sidx]    = 0;
                cl->step_xrev[sidx]    = 0;
                cl->step_xsemi[sidx]    = 0;
                cl->step_xstart[sidx]    = 0;
                cl->step_xlen[sidx]    = 0;
                {
                    int i, any = 0;
                    for (i = 0; i < (int)cl->cap; i++) if (cl->steps[i]) { any = 1; break; }
                    cl->active = (uint8_t)any;
                }
                clip_migrate_to_notes(cl);
                rui_mark(inst, tidx, cidx);
                inst->state_dirty = 1;   /* step _clear: a saved edit */
                return 1;
            }
            if (!strcmp(q, "_vel")) {
                if (cl->step_note_count[sidx] == 0) return 1;
                cl->step_vel[sidx] = (uint8_t)clamp_i(my_atoi(val), 0, 127);
                clip_migrate_to_notes(cl);
                rui_mark(inst, tidx, cidx);
                if (!tr->recording) inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_gate")) {
                if (cl->step_note_count[sidx] == 0) return 1;
                { int gmax = (int)cl->cap * cl->ticks_per_step; if (gmax > 65535) gmax = 65535;
                cl->step_gate[sidx] = (uint16_t)clamp_i(my_atoi(val), 1, gmax); }
                clip_migrate_to_notes(cl);
                rui_mark(inst, tidx, cidx);
                if (!tr->recording) inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_nudge")) {
                if (cl->step_note_count[sidx] == 0) return 1;
                { int tps_m1 = cl->ticks_per_step - 1;
                int new_val = clamp_i(my_atoi(val), -tps_m1, tps_m1);
                int delta = new_val - (int)cl->note_tick_offset[sidx][0];
                int ni;
                for (ni = 0; ni < (int)cl->step_note_count[sidx]; ni++) {
                    int o = (int)cl->note_tick_offset[sidx][ni] + delta;
                    cl->note_tick_offset[sidx][ni] = (int16_t)clamp_i(o, -tps_m1, tps_m1);
                } }
                clip_migrate_to_notes(cl);
                rui_mark(inst, tidx, cidx);
                if (!tr->recording) inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_iter")) {
                /* val: 0 = default, else (cycle_len<<4) | cycle_idx */
                int raw = clamp_i(my_atoi(val), 0, 255);
                if (raw != 0) {
                    int len = (raw >> 4) & 0xF, idx = raw & 0xF;
                    if (len < 1 || len > 8 || idx < 1 || idx > len) raw = 0;
                }
                cl->step_iter[sidx] = (uint8_t)raw;
                rui_mark(inst, tidx, cidx);
                if (!tr->recording) inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_rand")) {
                cl->step_random[sidx] = (uint8_t)clamp_i(my_atoi(val), 0, 100);
                rui_mark(inst, tidx, cidx);
                if (!tr->recording) inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_ratch")) {
                cl->step_ratchet[sidx] = (uint8_t)clamp_i(my_atoi(val), 0, 4);
                rui_mark(inst, tidx, cidx);
                if (!tr->recording) inst->state_dirty = 1;
                return 1;
            }
            /* a Slicer step's own reverse (0/1) and pitch (-24..+24 st) */
            if (!strcmp(q, "_xrev") || !strcmp(q, "_xsemi") || !strcmp(q, "_xstart") || !strcmp(q, "_xlen")) {
                undo_begin_single(inst, tidx, cidx);
                if (!strcmp(q, "_xrev")) cl->step_xrev[sidx] = (uint8_t)clamp_i(my_atoi(val), AU_SDIR_SLICE, AU_SDIR_REV);   /* a Slicer step's Dir */
                else if (!strcmp(q, "_xsemi")) cl->step_xsemi[sidx] = (uint8_t)(int8_t)clamp_i(my_atoi(val), -24, 24);
                else if (!strcmp(q, "_xstart")) cl->step_xstart[sidx] = (uint8_t)clamp_i(my_atoi(val), 0, 99);
                else { int v = clamp_i(my_atoi(val), 1, 100); cl->step_xlen[sidx] = (uint8_t)(v >= 100 ? 0 : v); }
                if (cl->xs_n)
                    clip_xs_step_set(cl, (uint16_t)sidx, !strcmp(q, "_xrev") ? 0 : !strcmp(q, "_xsemi") ? 1 : !strcmp(q, "_xstart") ? 2 : 3,
                                     !strcmp(q, "_xrev") ? cl->step_xrev[sidx] : !strcmp(q, "_xsemi") ? cl->step_xsemi[sidx]
                                     : !strcmp(q, "_xstart") ? cl->step_xstart[sidx] : cl->step_xlen[sidx]);
                rui_mark(inst, tidx, cidx);
                if (!tr->recording) inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_reassign")) {
                /* Move notes from step sidx to dstStep, adjusting offsets.
                 * If dstStep is empty: simple move. If occupied: merge; dst notes
                 * take precedence (duplicate pitches from src are dropped).
                 * The offsets keep each note where it was IN TIME, so automation
                 * (Note link) has nothing to follow. */
                int dstStep = clamp_i(my_atoi(val), 0, (int)cl->length - 1);
                if (dstStep == sidx) return 1;
                if (cl->step_note_count[sidx] == 0) return 1;
                {
                    int tps_m1 = cl->ticks_per_step - 1;
                    int offset_adjust = ((int)sidx - dstStep) * cl->ticks_per_step;
                    int ni;
                    if (cl->step_note_count[dstStep] == 0) {
                        /* Empty dst: move everything */
                        for (ni = 0; ni < (int)cl->step_note_count[sidx]; ni++) {
                            cl->step_notes[dstStep][ni] = cl->step_notes[sidx][ni];
                            int new_off = (int)cl->note_tick_offset[sidx][ni] + offset_adjust;
                            cl->note_tick_offset[dstStep][ni] =
                                (int16_t)clamp_i(new_off, -tps_m1, tps_m1);
                        }
                        cl->step_note_count[dstStep] = cl->step_note_count[sidx];
                        cl->step_vel[dstStep]        = cl->step_vel[sidx];
                        cl->step_gate[dstStep]       = cl->step_gate[sidx];
                        cl->step_iter[dstStep]       = cl->step_iter[sidx];
                        cl->step_random[dstStep]     = cl->step_random[sidx];
                        cl->step_ratchet[dstStep]    = cl->step_ratchet[sidx];
                        cl->step_xrev[dstStep]    = cl->step_xrev[sidx];
                        cl->step_xsemi[dstStep]    = cl->step_xsemi[sidx];
                        cl->step_xstart[dstStep]    = cl->step_xstart[sidx];
                        cl->step_xlen[dstStep]    = cl->step_xlen[sidx];
                        cl->steps[dstStep]           = cl->steps[sidx];
                    } else {
                        /* Occupied dst: merge; dst notes take precedence on pitch collision */
                        for (ni = 0; ni < (int)cl->step_note_count[sidx]; ni++) {
                            uint8_t pitch = cl->step_notes[sidx][ni];
                            int nj, dup = 0;
                            for (nj = 0; nj < (int)cl->step_note_count[dstStep]; nj++) {
                                if (cl->step_notes[dstStep][nj] == pitch) { dup = 1; break; }
                            }
                            if (dup || cl->step_note_count[dstStep] >= 8) continue;
                            int slot = (int)cl->step_note_count[dstStep];
                            cl->step_notes[dstStep][slot] = pitch;
                            int new_off = (int)cl->note_tick_offset[sidx][ni] + offset_adjust;
                            cl->note_tick_offset[dstStep][slot] =
                                (int16_t)clamp_i(new_off, -tps_m1, tps_m1);
                            cl->step_note_count[dstStep]++;
                        }
                        /* dst vel/gate unchanged; activate if src was active */
                        if (cl->steps[sidx]) cl->steps[dstStep] = 1;
                    }
                    memset(cl->step_notes[sidx], 0, 8);
                    memset(cl->note_tick_offset[sidx], 0, 8 * sizeof(int16_t));
                    cl->step_note_count[sidx] = 0;
                    cl->step_vel[sidx]        = (uint8_t)SEQ_VEL;
                    cl->step_gate[sidx]       = (uint16_t)GATE_TICKS;
                    cl->step_iter[sidx]       = 0;
                    cl->step_random[sidx]     = 0;
                    cl->step_ratchet[sidx]    = 0;
                    cl->step_xrev[sidx]    = 0;
                    cl->step_xsemi[sidx]    = 0;
                    cl->step_xstart[sidx]    = 0;
                    cl->step_xlen[sidx]    = 0;
                    cl->steps[sidx]           = 0;
                }
                {
                    int any = 0, k;
                    for (k = 0; k < (int)cl->length; k++) if (cl->steps[k]) { any = 1; break; }
                    cl->active = (uint8_t)any;
                }
                clip_migrate_to_notes(cl);
                rui_mark(inst, tidx, cidx);
                if (!tr->recording) inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_copy_to")) {
                /* tN_cC_step_S_copy_to — copy all step data to dstStep (overwrite); src unchanged */
                int dstStep = clamp_i(my_atoi(val), 0, (int)cl->length - 1);
                if (dstStep == sidx) return 1;
                if (cl->step_note_count[sidx] == 0) return 1;
                undo_begin_single(inst, tidx, cidx);
                memcpy(cl->step_notes[dstStep], cl->step_notes[sidx], 8);
                memcpy(cl->note_tick_offset[dstStep], cl->note_tick_offset[sidx], 8 * sizeof(int16_t));
                cl->step_note_count[dstStep] = cl->step_note_count[sidx];
                cl->step_vel[dstStep]        = cl->step_vel[sidx];
                cl->step_gate[dstStep]       = cl->step_gate[sidx];
                cl->step_iter[dstStep]       = cl->step_iter[sidx];
                cl->step_random[dstStep]     = cl->step_random[sidx];
                cl->step_ratchet[dstStep]    = cl->step_ratchet[sidx];
                cl->step_xrev[dstStep]    = cl->step_xrev[sidx];
                cl->step_xsemi[dstStep]    = cl->step_xsemi[sidx];
                cl->step_xstart[dstStep]    = cl->step_xstart[sidx];
                cl->step_xlen[dstStep]    = cl->step_xlen[sidx];
                cl->steps[dstStep]           = cl->steps[sidx];
                {
                    int any = 0, k;
                    for (k = 0; k < (int)cl->length; k++) if (cl->steps[k]) { any = 1; break; }
                    cl->active = (uint8_t)any;
                }
                /* ⚠ NO Note link here (RULED by Josh, 2026-09-11): Link means the
                 * automation is TRANSFORMED the way the whole sequence is —
                 * scaled, stretched, shifted — not that locks ride along with
                 * individual notes. Copying a step copies notes, not automation. */
                clip_migrate_to_notes(cl);
                rui_mark(inst, tidx, cidx);
                inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_pitch")) {
                if (!cl->steps[sidx]) return 1;
                int delta = my_atoi(val), n;
                for (n = 0; n < (int)cl->step_note_count[sidx]; n++)
                    cl->step_notes[sidx][n] = (uint8_t)clamp_i(
                        (int)cl->step_notes[sidx][n] + delta, 0, 127);
                clip_migrate_to_notes(cl);
                rui_mark(inst, tidx, cidx);
                if (!tr->recording) inst->state_dirty = 1;
                return 1;
            }
            if (!strcmp(q, "_set_notes")) {
                if (!cl->steps[sidx]) return 1;
                int notes[8], cnt = 0;
                const char *np = val;
                while (*np && cnt < 8) {
                    while (*np == ' ') np++;
                    if (!*np) break;
                    int note = 0;
                    while (*np >= '0' && *np <= '9') note = note * 10 + (*np++ - '0');
                    notes[cnt++] = clamp_i(note, 0, 127);
                }
                if (cnt > 0) {
                    int i;
                    cl->step_note_count[sidx] = (uint8_t)cnt;
                    for (i = 0; i < cnt; i++) {
                        cl->step_notes[sidx][i] = (uint8_t)notes[i];
                        /* Reset sub-step offset too — a replaced note must
                         * not inherit the previous note's InQ-Off timing. */
                        cl->note_tick_offset[sidx][i] = 0;
                    }
                    for (i = cnt; i < 8; i++) {
                        cl->step_notes[sidx][i] = 0;
                        cl->note_tick_offset[sidx][i] = 0;
                    }
                    clip_migrate_to_notes(cl);
                    rui_mark(inst, tidx, cidx);
                    if (!tr->recording) inst->state_dirty = 1;
                }
                return 1;
            }
            return 1;
        }
        /* tN_cC_dir "0..3": per-clip playback direction (remote UI). Unlike the
         * active-clip tN_clip_playback_dir sub, this targets the named clip. */
        /* tN_cC_program / _bank_msb / _bank_lsb "-1..127": per-clip Program
         * change and Bank select (2026-09-03). -1 unsets. Sent now when this
         * is the active clip, and on every launch of it. */
        if (!strcmp(p, "_program") || !strcmp(p, "_bank_msb") || !strcmp(p, "_bank_lsb")) {
            int v = clamp_i(my_atoi(val), -1, 127);
            if (p[1] == 'p') cl->program = (int16_t)v;
            else if (p[6] == 'm') cl->bank_msb = (int16_t)v;
            else cl->bank_lsb = (int16_t)v;
            if (cidx == (int)tr->active_clip) clip_send_program(tr, cl);
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strcmp(p, "_dir")) {
            cl->playback_dir = (uint8_t)clamp_i(my_atoi(val), 0, 3);
            cl->pp_dir_state = initial_pp_dir(cl->playback_dir);
            if (cidx == (int)tr->active_clip) silence_track_from_set_param(inst, tr);
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }

        if (!strncmp(p, "_length", 7) && p[7] == '\0') {
            int max_len = (int)cl->cap - (int)cl->loop_start;
            if (max_len < 1) max_len = 1;
            cl->length = (uint16_t)clamp_i(my_atoi(val), 1, max_len);
            if (cidx == (int)tr->active_clip) {
                uint16_t le = (uint16_t)(cl->loop_start + cl->length);
                if (tr->current_step < cl->loop_start || tr->current_step >= le)
                    tr->current_step = cl->loop_start;
                /* Anchor playhead to global tick during playback so phase
                 * stays consistent when length changes mid-playback (same
                 * idea as drum_lane_anchor_playhead). */
                if (inst->playing) {
                    uint16_t mtps  = cl->ticks_per_step > 0 ? cl->ticks_per_step
                                                             : (uint16_t)TICKS_PER_STEP;
                    uint32_t elapsed = (uint32_t)inst->global_tick * (uint32_t)TICKS_PER_STEP
                                       + (uint32_t)inst->master_tick_in_step;
                    uint32_t steps = elapsed / mtps;
                    tr->current_step = (uint16_t)(cl->loop_start + (steps % cl->length));
                    tr->tick_in_step = (uint16_t)(elapsed % mtps);
                }
            }
            clip_migrate_to_notes(cl);
            /* No rui bump while this track is live-recording: the adaptive
             * record path grows/locks the clip through this key, and each
             * rev bump makes the on-device JS run a full syncClipsFromDsp
             * (~1,540 sequential get_params at one per SPI frame ≈ 4.3 s of
             * frozen UI — the 2026-07-06 record-disarm hang). A remote
             * length edit on a track that is actively recording loses its
             * rev bump too; accepted (recorded notes never bumped rev
             * either, so live takes are already rev-invisible until the
             * next edit). */
            if (!tr->recording) rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;   /* persist the length edit (was missing) */
            return 1;
        }
        /* tN_cC_page_copy "src dst cut" — page copy (clip_page_copy). A paste
         * that cannot run changes nothing and takes no undo snapshot; one
         * Undo restores the pages and the window. Refused while recording. */
        if (!strcmp(p, "_page_copy")) {
            int src, dst, cut;
            if (tr->recording) return 1;
            if (!page_copy_args(val, &src, &dst, &cut)) return 1;
            if (!clip_page_copy_ok(cl, src, dst)) return 1;
            undo_begin_single(inst, tidx, cidx);
            const uint16_t ols = cl->loop_start, olen = cl->length;
            clip_page_copy(cl, src, dst, cut);
            if (cidx == (int)tr->active_clip
                    && (cl->loop_start != ols || cl->length != olen)) {
                uint16_t le = (uint16_t)(cl->loop_start + cl->length);
                if (tr->current_step < cl->loop_start || tr->current_step >= le)
                    tr->current_step = cl->loop_start;
                if (inst->playing)
                    melodic_anchor_playhead(inst, tr, cl);
            }
            clip_migrate_to_notes(cl);
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strncmp(p, "_loop_set", 9) && p[9] == '\0') {
            /* tN_cC_loop_set "packed" — atomic loop window write.
             * packed = loop_start * 65536 + length (both 1..256, sum <= SEQ_STEPS).
             * Single set_param to avoid the per-buffer coalescing hazard
             * that two separate keys would hit. */
            long packed = 0;
            const char *vp = val;
            while (*vp == ' ') vp++;
            while (*vp >= '0' && *vp <= '9') packed = packed * 10 + (*vp++ - '0');
            int ls  = (int)((packed >> 16) & 0xFFFF);
            int len = (int)(packed & 0xFFFF);
            if (len < 1) len = 1;
            if (ls  < 0) ls  = 0;
            if (ls > (int)cl->cap - 1) ls = (int)cl->cap - 1;
            if (ls + len > (int)cl->cap) len = (int)cl->cap - ls;
            cl->loop_start = (uint16_t)ls;
            cl->length     = (uint16_t)len;
            if (cidx == (int)tr->active_clip) {
                uint16_t le = (uint16_t)(cl->loop_start + cl->length);
                if (tr->current_step < cl->loop_start || tr->current_step >= le)
                    tr->current_step = cl->loop_start;
                if (inst->playing) {
                    uint16_t mtps  = cl->ticks_per_step > 0 ? cl->ticks_per_step
                                                             : (uint16_t)TICKS_PER_STEP;
                    uint32_t elapsed = (uint32_t)inst->global_tick * (uint32_t)TICKS_PER_STEP
                                       + (uint32_t)inst->master_tick_in_step;
                    uint32_t steps = elapsed / mtps;
                    tr->current_step = (uint16_t)(cl->loop_start + (steps % cl->length));
                    tr->tick_in_step = (uint16_t)(elapsed % mtps);
                }
            }
            clip_migrate_to_notes(cl);
            /* an Audio Loop clip needs nothing here: what it plays of the
             * sample is read from this window (au_range) */
            /* Mirror the _length freeze-fix guard (same adaptive record-path
             * hazard: no rev bump while this track is live-recording). */
            if (!tr->recording) rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strncmp(p, "_pfx_set", 8) && p[8] == '\0') {
            /* tN_cC_pfx_set "key value" — apply pfx param to this clip's
             * pfx_params (any clip, not just active). Mirrors drum-lane
             * pfx_set but targets melodic per-clip pfx_params. */
            const char *sp = val;
            char pfx_key[64]; int ki = 0;
            while (*sp && *sp != ' ' && ki < 63) pfx_key[ki++] = *sp++;
            pfx_key[ki] = '\0';
            while (*sp == ' ') sp++;
            pfx_set(inst, tr, &cl->pfx_params, pfx_key, sp);
            /* pfx_set writes the track's LIVE effects as well as this clip's
             * stored ones. Re-deriving the live set from the ACTIVE clip makes
             * the edit audible when this is the playing clip — and takes it
             * back out when it is not (editing clip D's delay used to change
             * the delay of the clip that was playing). */
            pfx_sync_from_clip(tr);
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        /* Conductor per-clip control banks. Payload "<trackIdx> <value>".
         * Phase 2: storage only — no transposition behavior yet. */
        if (!strcmp(p, "_cond_resp")) {
            int ti = my_atoi(val);
            const char *vp = val;
            while (*vp && *vp != ' ') vp++;
            int vv = (*vp == ' ') ? my_atoi(vp + 1) : 0;
            if (ti >= 0 && ti < NUM_TRACKS)
                cl->cond_resp[ti] = (uint8_t)(vv ? 1 : 0);
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strcmp(p, "_cond_lock")) {
            cl->cond_lock = (uint8_t)(my_atoi(val) ? 1 : 0);
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strcmp(p, "_cond_oct")) {
            int ti = my_atoi(val);
            const char *vp = val;
            while (*vp && *vp != ' ') vp++;
            int vv = (*vp == ' ') ? my_atoi(vp + 1) : 0;
            if (ti >= 0 && ti < NUM_TRACKS)
                cl->cond_oct[ti] = (int8_t)clamp_i(vv, -4, 4);
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strcmp(p, "_cond_when")) {
            int ti = my_atoi(val);
            const char *vp = val;
            while (*vp && *vp != ' ') vp++;
            int vv = (*vp == ' ') ? my_atoi(vp + 1) : 0;
            if (ti >= 0 && ti < NUM_TRACKS)
                cl->cond_when[ti] = (uint8_t)(vv ? 1 : 0);
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strncmp(p, "_clear", 6) && p[6] == '\0') {
            /* tN_cC_clear — wipe step data in clip AND reset length/loop_start to
             * the fresh-clip default so the emptied clip records adaptively again
             * (adaptive = empty + length-not-manually-set; JS mirrors this by
             * clearing clipLengthManuallySet). Preserves ticks_per_step,
             * stretch_exp, clock_shift_pos, nudge_pos, and pfx_params. Hard Reset
             * (_hard_reset) additionally wipes those. */
            int i;
            undo_begin_single(inst, tidx, cidx);
            for (i = 0; i < (int)cl->cap; i++) {
                cl->steps[i] = 0;
                memset(cl->step_notes[i], 0, 8);
                cl->step_note_count[i] = 0;
                cl->step_vel[i]  = (uint8_t)SEQ_VEL;
                cl->step_gate[i] = (uint16_t)GATE_TICKS;
                memset(cl->note_tick_offset[i], 0, 8 * sizeof(int16_t));
            }
            /* An Audio clip keeps its length: it is the sample's, not the
             * sequence's (Josh, 2026-10-28: "delete + track button shouldn't
             * clear the sample - only clear the sequence") */
            if (tr->pad_mode != PAD_MODE_AUDIO) {
                cl->length     = SEQ_STEPS_DEFAULT;   /* back to adaptive length */
                cl->loop_start = 0;
            }
            clip_clear_conds(cl);   /* clip clear: conditions go too */
            cl->active     = 0;
            cl->note_count = 0;
            memset(cl->notes, 0, (size_t)cl->note_cap * sizeof(note_t));
            cl->occ_dirty = 1;
            /* Clip clear also removes the clip's aftertouch automation. */
            at_clear(tr, cidx);
            memset(tr->at_last_sent, 0xFF, AT_MAX_LANES);
            /* An Audio clip keeps its sample and settings: only the sequence
             * goes (Shift + Delete, `_hard_reset`, takes the sample too). */
            /* Deactivate track if the cleared clip is active or queued */
            undo_note_stopped(inst, tidx, cidx);
            if ((int)tr->active_clip == cidx) {
                silence_track_notes_v2(inst, tr);
                pfx_sync_from_clip(tr);
                tr->clip_playing      = 0;
                tr->will_relaunch     = 0;
                tr->queued_clip       = -1;
                tr->pending_page_stop = 0;
                tr->record_armed      = 0;
                tr->recording         = 0;
            } else if (tr->queued_clip == cidx) {
                tr->queued_clip = -1;
            }
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strncmp(p, "_clear_keep", 11) && p[11] == '\0') {
            /* tN_cC_clear_keep — wipe step data + reset length/loop_start (same
             * adaptive-reset as _clear; tps/stretch/clock_shift/nudge/pfx
             * preserved). The difference vs _clear is that clip_playing / queued
             * / armed state stay put so the focused clip keeps ticking through. */
            int i;
            undo_begin_single(inst, tidx, cidx);
            for (i = 0; i < (int)cl->cap; i++) {
                cl->steps[i] = 0;
                memset(cl->step_notes[i], 0, 8);
                cl->step_note_count[i] = 0;
                cl->step_vel[i]  = (uint8_t)SEQ_VEL;
                cl->step_gate[i] = (uint16_t)GATE_TICKS;
                memset(cl->note_tick_offset[i], 0, 8 * sizeof(int16_t));
            }
            /* An Audio clip keeps its length: it is the sample's, not the
             * sequence's (Josh, 2026-10-28: "delete + track button shouldn't
             * clear the sample - only clear the sequence") */
            if (tr->pad_mode != PAD_MODE_AUDIO) {
                cl->length     = SEQ_STEPS_DEFAULT;   /* back to adaptive length */
                cl->loop_start = 0;
            }
            clip_clear_conds(cl);   /* clip clear: conditions go too */
            cl->active     = 0;
            cl->note_count = 0;
            memset(cl->notes, 0, (size_t)cl->note_cap * sizeof(note_t));
            cl->occ_dirty = 1;
            /* Clip clear also removes the clip's aftertouch automation. */
            at_clear(tr, cidx);
            memset(tr->at_last_sent, 0xFF, AT_MAX_LANES);
            silence_track_notes_v2(inst, tr);
            pfx_sync_from_clip(tr);
            tr->rec_pending_count = 0;
            tr->recording = 0;
            if (tr->queued_clip == cidx) tr->queued_clip = -1;
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strncmp(p, "_hard_reset", 11) && p[11] == '\0') {
            /* tN_cC_hard_reset — full factory reset: undo snapshot, silence, clip_init.
             * "j": the snapshot was taken already (tN_au_undo) — this joins it */
            if (!val || strcmp(val, "j")) undo_begin_single(inst, tidx, cidx);
            silence_track_notes_v2(inst, tr);
            clip_init(cl);
            if (tr->pad_mode == PAD_MODE_AUDIO) au_clip_reset(inst, tidx, cidx);   /* its sample and every setting go too */
            at_clear(tr, cidx);
            if ((int)tr->active_clip == cidx)
                pfx_sync_from_clip(tr);
            tr->rec_pending_count = 0;
            tr->recording = 0;
            if (tr->queued_clip == cidx) tr->queued_clip = -1;
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strncmp(p, "_at_clear", 9) && p[9] == '\0') {
            /* tN_cC_at_clear — wipe this clip's pad-pressure aftertouch automation. */
            undo_begin_single(inst, tidx, cidx);
            at_clear(tr, cidx);
            memset(tr->at_last_sent, 0xFF, AT_MAX_LANES);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strncmp(p, "_drum_clear", 11) && p[11] == '\0') {
            /* tN_cC_drum_clear val="0"=deactivate|"1"=keep transport
             * Clears all lane step data in clip C AND resets each lane's
             * length/loop_start to the fresh default so the emptied drum clip
             * records adaptively again (JS mirrors via drumLaneLengthManuallySet).
             * tps/pfx preserved (the lane notes are the track's). */
            int keep = my_atoi(val);
            int l, s;
            drum_clip_t *dc = tr->drum_clips[cidx];
            if (!dc) return 1;
            /* Undoable, like _clear / _hard_reset / tN_lL_clear (2026-10-04 review). */
            undo_begin_drum_clip(inst, tidx, cidx);
            for (l = 0; l < DRUM_LANES; l++) {
                drum_lane_t *wl = dl_rt(dc, l);
                if (!wl) continue;               /* unowned: already exactly this */
                clip_t *lc = &wl->clip;
                for (s = 0; s < (int)lc->cap; s++) {       /* every step it holds (a grown lane: past 256) */
                    lc->steps[s] = 0;
                    memset(lc->step_notes[s], 0, 8);
                    lc->step_note_count[s] = 0;
                    lc->step_vel[s] = (uint8_t)SEQ_VEL;
                    lc->step_gate[s] = (uint16_t)GATE_TICKS;
                    memset(lc->note_tick_offset[s], 0, 8 * sizeof(int16_t));
                }
                clip_clear_conds(lc);   /* drum clip clear: conditions go too */
                lc->length     = SEQ_STEPS_DEFAULT;   /* back to adaptive length */
                lc->loop_start = 0;
                lc->active = 0;
                lc->note_count = 0;
                memset(lc->notes, 0, (size_t)lc->note_cap * sizeof(note_t));
                lc->occ_dirty = 1;
            }
            if (!keep) {
                undo_note_stopped(inst, tidx, cidx);
                silence_track_notes_v2(inst, tr);
                if (tr->active_clip == (uint8_t)cidx) {
                    tr->clip_playing = 0;
                    tr->will_relaunch = 0;
                }
                if (tr->queued_clip == cidx) tr->queued_clip = -1;
                tr->recording = 0;
                tr->rec_pending_count = 0;
            }
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        if (!strncmp(p, "_drum_reset", 11) && p[11] == '\0') {
            /* tN_cC_drum_reset — factory reset all lanes in clip C
             * clip_init on each lane's clip_t; pfx kept (the lane notes are the track's) */
            int l;
            drum_clip_t *dc = tr->drum_clips[cidx];
            if (!dc) return 1;
            undo_begin_drum_clip(inst, tidx, cidx);   /* undoable, as drum_clear */
            undo_note_stopped(inst, tidx, cidx);
            silence_track_notes_v2(inst, tr);
            drum_clip_clips_init(inst, dc);
            for (l = 0; l < DRUM_LANES; l++) {
                tr->drum_current_step[l] = 0;
                tr->drum_tick_in_step[l] = 0;
            }
            if (tr->active_clip == (uint8_t)cidx) {
                tr->clip_playing = 0;
                tr->will_relaunch = 0;
                tr->recording = 0;
                tr->rec_pending_count = 0;
            }
            if (tr->queued_clip == cidx) tr->queued_clip = -1;
            rui_mark(inst, tidx, cidx);
            inst->state_dirty = 1;
            return 1;
        }
        return 1;  /* clip key, unknown sub-op: CONSUME (never leak to pfx catch-all) */
    }

    return 0;  /* not a clip key: fall through to sibling tN_ handlers */
}
