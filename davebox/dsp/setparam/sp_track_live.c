/* FILE-SCOPE HANDLER for set_param()'s tN_ live-monitoring keys -- part of
 * the seq8.c single translation unit; #included at FILE scope by
 * seq8_set_param.c (immediately before set_param), NOT a standalone TU; never
 * compile or lint this file on its own. Seventh Stage B handler (phase 4B
 * group 7): the former mid-function segment is now a real static int
 * sp_track_live(sp_ctx_t *).
 * Covers tN_ track keys: live_notes, live_at, padmap.
 * Returns 1 when it handled the key (caller returns), 0 to fall through to
 * the sibling tN_ handlers. The tN_ guard and the tidx/sub/tr locals live in
 * the parent dispatcher now (seq8_set_param.c). */
/* End one tN_audition note where it started — its drum lane, or the melodic
 * chain — and forget it. */
static void audition_release(seq8_instance_t *inst, seq8_track_t *tr, uint8_t q) {
    tr->audition_held[q >> 3] &= (uint8_t)~(1u << (q & 7));
    uint8_t l = tr->audition_lane[q];
    inst->emit_bypass_swing = 1;
    if (l < DRUM_LANES) drum_pfx_note_off_imm(inst, tr, &tr->drum_lane_pfx[l], q);
    else pfx_note_off_imm(inst, tr, q);
    inst->emit_bypass_swing = 0;
}

static int sp_track_live(sp_ctx_t *cx) {
    seq8_instance_t *inst = cx->inst;
    const char *val = cx->val;
    int tidx = cx->tidx;
    seq8_track_t *tr = cx->tr;
    const char *sub = cx->sub;

    if (!strcmp(sub, "live_notes")) {
        /* tN_live_notes "off p ... on p v ... eon p v ... eoff p ... con p v ... coff p"
         * Batched live note events processed left-to-right. JS queues all
         * note events from one JS turn into pendingLiveNotes and drains
         * them into a single tN_live_notes payload via a microtask at
         * end-of-turn, so chord-press survives the host's same-buffer
         * set_param coalescing (which is per-buffer last-wins regardless
         * of key — distinct keys do NOT defeat it).
         * Routes through pfx_note_on/pfx_note_off_imm so play effects apply.
         *
         * Two token origins, distinguished by the 'e' prefix:
         *   on/off   — PAD-origin fallback. When dsp_inbound_enabled is
         *     set, on_midi already dispatched the pad event on the audio
         *     thread — skip these to avoid double-triggering (and
         *     corrupting tarp_physical). JS always queues them as a
         *     fallback for when the padmap push didn't reach DSP (the
         *     sentinel exists but on_midi can't dispatch without a valid
         *     pad_note_map).
         *   eon/eoff — EXT-origin (external cable-2 MIDI). The shim
         *     BLOCKS non-ROUTE_MOVE cable-2 input, so those notes never
         *     reach on_midi — this JS push is the ONLY live path for
         *     them. Always processed, even under inbound. JS only tags
         *     ext for non-ROUTE_MOVE tracks (ROUTE_MOVE ext is played
         *     natively by Move; the !routeIsMove guards never queue it).
         *   con/coff — CAPTURE-ONLY. External MIDI on a ROUTE_MOVE track:
         *     Move sounds it, so the engine must not, but Capture still
         *     takes it. Goes to the Capture ring and nowhere else. */
        const char *sp = val;
        while (*sp) {
            while (*sp == ' ') sp++;
            if (!*sp) break;
            int ext = 0, cap = 0;
            if (sp[0] == 'e') { ext = 1; sp++; }
            else if (sp[0] == 'c') { cap = 1; sp++; }
            int is_on = -1;
            if (sp[0]=='o' && sp[1]=='n' && (sp[2]==' '||!sp[2]))
                { is_on = 1; sp += 2; }
            else if (sp[0]=='o' && sp[1]=='f' && sp[2]=='f' && (sp[3]==' '||!sp[3]))
                { is_on = 0; sp += 3; }
            else break;
            while (*sp == ' ') sp++;
            int pitch = 0;
            while (*sp >= '0' && *sp <= '9') { pitch = pitch * 10 + (*sp++ - '0'); }
            pitch = clamp_i(pitch, 0, 127);
            int process = ext || !inst->dsp_inbound_enabled;
            if (is_on) {
                while (*sp == ' ') sp++;
                int vel = SEQ_VEL;
                if (*sp >= '0' && *sp <= '9') {
                    vel = 0;
                    while (*sp >= '0' && *sp <= '9') { vel = vel * 10 + (*sp++ - '0'); }
                }
                if (cap)
                    capture_note_only(inst, tr, 1, (uint8_t)pitch, (uint8_t)clamp_i(vel, 1, 127));
                else if (process)
                    live_note_on(inst, tr, (uint8_t)pitch, (uint8_t)clamp_i(vel, 1, 127));
            } else {
                if (cap)
                    capture_note_only(inst, tr, 0, (uint8_t)pitch, 0);
                else if (process)
                    live_note_off(inst, tr, (uint8_t)pitch);
            }
        }
        return 1;
    }

    if (!strcmp(sub, "audclip")) {
        /* tN_audclip "<res_idx> <length_steps> <lane>|…" or "off" — the phrase
         * library's in-time preview.
         *   lane -1   the track's current clip:   "a tick pitch vel gate;…"
         *   lane L    one drum lane:              "a tick vel gate;…"
         *   lane -2   several drum lanes:         "L7;a tick vel gate;…;L9;a …"
         * Each phrase is built on a copy of what it replaces (play effects,
         * direction and lane pitch carry over) and swapped in on the next beat;
         * lanes a previous staging held and this one does not name come back on
         * that same beat. "off" puts every original back. Nothing is saved or
         * undone: see audclip_t. Refused while the track records. */
        audclip_t *a = &inst->aud;
        if (!strncmp(val ? val : "", "off", 3)) {
            a->pending = a->active ? 2 : 0;
            a->sn = 0;
            if (a->pending && !inst->playing) aud_apply(inst);
            return 1;
        }
        if (tr->recording || tr->record_armed) return 1;
        const char *s = val ? val : "";
        int ridx = clamp_i(my_atoi(s), 0, 5);
        while (*s && *s != ' ') s++;
        while (*s == ' ') s++;
        int len = clamp_i(my_atoi(s), 1, SEQ_STEPS);
        while (*s && *s != ' ') s++;
        while (*s == ' ') s++;
        int lane_in = my_atoi(s);
        int multi = (lane_in == -2);
        int lane = (lane_in < 0 || lane_in >= DRUM_LANES) ? 0xFF : lane_in;
        const char *ops = strchr(s, '|');
        ops = ops ? ops + 1 : "";
        int c = (int)tr->active_clip;
        if ((lane != 0xFF || multi) && tr->pad_mode != PAD_MODE_DRUM) return 1;
        if (multi && !tr->drum_clips[c]) return 1;
        /* A preview elsewhere ends first (the screen closes one before it opens
         * another, but a stale one must never be left holding a clip). A move
         * between the melodic clip and drum lanes on one track ends it too. */
        if (a->active && (a->track != tidx || a->clip != c ||
                          ((a->lanes[0] == 0xFF) != (lane == 0xFF && !multi)))) {
            a->pending = 2;
            aud_apply(inst);
        }
        a->track = (uint8_t)tidx;
        a->clip = (uint8_t)c;
        a->sn = 0;
        int cur = -1;                         /* index into staged[], -1 = none yet */
        uint8_t cur_pitch = 0;
        if (!multi) {
            if (!aud_live_r(inst, tidx, c, lane)) return 1;
            cur = 0;
        }
        for (;;) {
            if (cur >= 0 && cur == a->sn) {
                /* open staged[cur] for lane slanes[cur] (set below / above) */
                uint8_t ln = multi ? a->slanes[cur] : (uint8_t)lane;
                const clip_t *orig = aud_live_r(inst, tidx, c, ln);
                int j;
                for (j = 0; j < a->n; j++) if (a->active && a->lanes[j] == ln) { orig = &a->backup[j]; break; }
                clip_t *st = &a->staged[cur];
                if (orig->ext) {       /* a grown original: its settings (a phrase is 256 steps at most) */
                    memcpy(st, orig, offsetof(clip_t, grid));
                    st->ext = NULL;
                    st->note_count = 0;
                    clip_bind(st);
                } else clip_copy(st, orig);   /* built on the ORIGINAL */
                clip_wipe_notes(st);
                clip_import_frame(st, TPS_VALUES[ridx], (uint16_t)len);
                a->slanes[cur] = ln;
                a->sn = (uint8_t)(cur + 1);
                cur_pitch = ln != 0xFF ? dl_r(tr->drum_clips[c], ln)->midi_note : 0;
            }
            while (*ops == ' ' || *ops == ';') ops++;
            if (!*ops) break;
            if (*ops == 'L' && multi) {
                int ln = my_atoi(ops + 1), k, dup = 0;
                if (cur >= 0) { clip_compact_notes(&a->staged[cur]); clip_build_steps_from_notes(&a->staged[cur]); }
                for (k = 0; k < a->sn; k++) if (a->slanes[k] == (uint8_t)ln) dup = 1;
                if (ln < 0 || ln >= DRUM_LANES || dup || a->sn >= AUD_MAX_LANES) {
                    cur = -2;                  /* skip this lane's notes */
                } else {
                    cur = a->sn;
                    a->slanes[cur] = (uint8_t)ln;
                    while (*ops && *ops != ';') ops++;
                    continue;
                }
            } else if (*ops == 'a' && cur >= 0) {
                if (a->slanes[cur] == 0xFF) clip_note_apply_op(&a->staged[cur], 'a', ops + 1);
                else lane_note_apply_op(&a->staged[cur], cur_pitch, 'a', ops + 1);
            }
            while (*ops && *ops != ';') ops++;
        }
        if (cur >= 0 && cur < a->sn) { clip_compact_notes(&a->staged[cur]); clip_build_steps_from_notes(&a->staged[cur]); }
        a->pending = 1;
        if (!inst->playing) aud_apply(inst);
        return 1;
    }

    if (!strcmp(sub, "lanes_import")) {
        /* tN_lanes_import "<flags> <res_idx> <length_steps>|L7;a tick vel gate;…;L9;a …"
         * — a phrase of several drum instruments into several lanes of the
         * active drum clip as ONE undo unit (the whole clip's snapshot). Only
         * the lanes named change; each takes the grid and length given, and
         * its hits take the lane's own pitch. flags bit0 = replace (wipe each
         * named lane first). Refused while the track records. */
        if (tr->recording || tr->pad_mode != PAD_MODE_DRUM) return 1;
        drum_clip_t *dc = tr->drum_clips[tr->active_clip];
        if (!dc) return 1;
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
        int ln = -1;
        uint32_t done = 0;
        for (;;) {
            while (*ops == ' ' || *ops == ';') ops++;
            if (!*ops) break;
            if (*ops == 'L') {
                if (ln >= 0) clip_note_finalize(inst, &dl_w(inst, dc, ln)->clip, tidx, (int)tr->active_clip);
                ln = my_atoi(ops + 1);
                if (ln < 0 || ln >= DRUM_LANES || (done & (1u << ln)) || !dl_w(inst, dc, ln)) ln = -1;
                else {
                    drum_lane_t *dl = dl_w(inst, dc, ln);   /* owned now: no second allocation */
                    done |= 1u << ln;
                    drum_pfx_note_off_imm(inst, tr, &tr->drum_lane_pfx[ln], dl->midi_note);
                    if (flags & 1) clip_wipe_notes(&dl->clip);
                    clip_import_frame(&dl->clip, TPS_VALUES[ridx], (uint16_t)len);
                    if (inst->playing) drum_lane_anchor_playhead(inst, tr, ln, &dl->clip);
                    else { tr->drum_current_step[ln] = 0; tr->drum_tick_in_step[ln] = 0; }
                }
            } else if (*ops == 'a' && ln >= 0) {
                lane_note_apply_op(&dl_w(inst, dc, ln)->clip, dl_r(dc, ln)->midi_note, 'a', ops + 1);
            }
            while (*ops && *ops != ';') ops++;
        }
        if (ln >= 0) clip_note_finalize(inst, &dl_w(inst, dc, ln)->clip, tidx, (int)tr->active_clip);
        return 1;
    }

    if (!strcmp(sub, "audition")) {
        /* tN_audition "[clip C] on p v … off p … alloff" — Import MIDI's preview.
         * Sounds notes through the track's own chain (play effects, route) like
         * a pad would, but is NOT playing: no Retrospective Capture, no TRACK
         * ARP, and nothing while the track is armed or recording (the preview
         * would otherwise be heard mid-take). On a drum track a pitch sounds on
         * the lane that plays it in clip C (default: the active clip) — the
         * import's destination — or not at all. `alloff` releases every pitch
         * this key started and nothing else. */
        const char *sp = val ? val : "";
        int armed = tr->recording || tr->record_armed;
        int mapc = (int)tr->active_clip;
        while (*sp) {
            while (*sp == ' ') sp++;
            if (!*sp) break;
            int kind;   /* 1 on, 0 off, 2 alloff, 3 clip */
            if (!strncmp(sp, "alloff", 6))                     { kind = 2; sp += 6; }
            else if (!strncmp(sp, "clip ", 5))                 { kind = 3; sp += 5; }
            else if (sp[0] == 'o' && sp[1] == 'n' && (sp[2] == ' ' || !sp[2]))  { kind = 1; sp += 2; }
            else if (sp[0] == 'o' && sp[1] == 'f' && sp[2] == 'f' && (sp[3] == ' ' || !sp[3])) { kind = 0; sp += 3; }
            else break;
            int pitch = -1, vel = SEQ_VEL;
            if (kind != 2) {
                while (*sp == ' ') sp++;
                pitch = 0;
                while (*sp >= '0' && *sp <= '9') pitch = pitch * 10 + (*sp++ - '0');
            }
            if (kind == 3) { mapc = clamp_i(pitch, 0, NUM_CLIPS - 1); continue; }
            if (kind != 2) pitch = clamp_i(pitch, 0, 127);
            if (kind == 1) {
                while (*sp == ' ') sp++;
                if (*sp >= '0' && *sp <= '9') { vel = 0; while (*sp >= '0' && *sp <= '9') vel = vel * 10 + (*sp++ - '0'); }
                if (armed) continue;
                int l = 0xFF;
                if (tr->pad_mode == PAD_MODE_DRUM) {
                    drum_clip_t *dc = tr->drum_clips[mapc];
                    if (!dc) continue;
                    for (l = 0; l < DRUM_LANES && dl_r(dc, l)->midi_note != (uint8_t)pitch; l++) {}
                    if (l >= DRUM_LANES) continue;
                }
                if (tr->audition_held[pitch >> 3] & (1u << (pitch & 7)))
                    audition_release(inst, tr, (uint8_t)pitch);        /* re-struck: end it first */
                inst->emit_bypass_swing = 1;
                if (l != 0xFF) drum_pfx_note_on(inst, tr, &tr->drum_lane_pfx[l], (uint8_t)pitch, (uint8_t)clamp_i(vel, 1, 127));
                else pfx_note_on(inst, tr, (uint8_t)pitch, (uint8_t)clamp_i(vel, 1, 127));
                inst->emit_bypass_swing = 0;
                tr->audition_lane[pitch] = (uint8_t)l;
                tr->audition_held[pitch >> 3] |= (uint8_t)(1u << (pitch & 7));
                continue;
            }
            int lo = kind == 2 ? 0 : pitch, hi = kind == 2 ? 127 : pitch, q;
            for (q = lo; q <= hi; q++)
                if (tr->audition_held[q >> 3] & (1u << (q & 7))) audition_release(inst, tr, (uint8_t)q);
        }
        return 1;
    }

    if (!strcmp(sub, "live_at")) {
        /* tN_live_at "<pitch> <pressure> <mode>" — live pad-pressure
         * aftertouch. mode: 1 = poly (0xA0, pitch carries the sounded note),
         * 2 = channel (0xD0, track-wide, pitch ignored). Routed via pfx_send
         * so it reaches the track's output the same as notes (ROUTE_MOVE
         * inject / ROUTE_EXTERNAL USB / ROUTE_SCHWUNG internal). Stateless —
         * no recording/playback here (Phase 2). */
        int pitch = 0, press = 0, mode = 1;
        sscanf(val, "%d %d %d", &pitch, &press, &mode);
        uint8_t ch = tr->channel & 0x0F;
        uint8_t pv = (uint8_t)clamp_i(press, 0, 127);
        if (mode == 2) {
            pfx_send(&tr->pfx, (uint8_t)(0xD0 | ch), pv, 0);
            tr->last_poly_at_press = 0;  /* channel mode: no replay needed */
        } else {
            /* Store latest pressure so arp_fire_step / tarp_fire_step can
             * replay it onto each newly-spawned voice. Without replay the
             * stream stalls between knuckle motions and new arp voices
             * are born at AT=0. */
            tr->last_poly_at_press = pv;
            if (tr->pfx.arp.style != 0 || tr->tarp.style != 0) {
                /* Arp active: fan out across every currently-sounding
                 * output pitch (HARMZ copies, delay echoes, the sounding
                 * arp pitch). Falls back to the pad pitch when nothing
                 * is sounding mid-step. */
                int any = 0, p;
                for (p = 0; p < 128; p++) {
                    if (tr->pfx.pitch_refcount[p] > 0) {
                        pfx_send(&tr->pfx, (uint8_t)(0xA0 | ch),
                                 (uint8_t)p, pv);
                        any = 1;
                    }
                }
                if (!any) {
                    pfx_send(&tr->pfx, (uint8_t)(0xA0 | ch),
                             (uint8_t)clamp_i(pitch, 0, 127), pv);
                }
            } else {
                pfx_send(&tr->pfx, (uint8_t)(0xA0 | ch),
                         (uint8_t)clamp_i(pitch, 0, 127), pv);
            }
        }
        /* Record into the active clip when armed+recording on a melodic track.
         * The live send above runs regardless, so AT is monitored during the
         * count-in (recording=0 then); capture starts at recording proper.
         * Snap to 1/32 (matches CC); lane keyed by pitch (poly) / 255 (chan). */
        if (tr->recording && mode == 2) {
            /* CHANNEL aftertouch records into the PARAM AUTOMATION store as the
             * `at` target (2026-09-03): one lane with everything the store
             * gives — the AUTOMATION list, mute/delete, rate, the macro. The
             * cell is the recorder's (half a step). Poly AT keeps its lanes. */
            clip_t *_pacl = &tr->clips[tr->active_clip];
            uint32_t _tps = _pacl->ticks_per_step ? _pacl->ticks_per_step : 24;
            uint32_t _rec = lead_back(inst, tr->current_clip_tick, (uint32_t)_pacl->loop_start * _tps,
                                      (uint32_t)_pacl->length * _tps);    /* where it was heard (the lead) */
            if (tr->pad_mode == PAD_MODE_DRUM) {
                /* The drum automation clock's one owner — the same playhead
                 * playback and the recorder use. */
                uint32_t _wl, _ws;
                _rec = pa_drum_clip_tick(inst, tr, (int)tr->active_clip, &_tps, &_wl);
                pa_drum_window(tr, (int)tr->active_clip, &_ws, &_wl, &_tps);
                _rec = lead_back(inst, _rec, _ws, _wl);
            }
            uint32_t _cell = _tps / 2; if (_cell < 6) _cell = 6;
            int _pv = clamp_i(press, 0, 127);
            pa_write_cell(inst, tidx, (int)tr->active_clip, "at", _rec, _cell,
                          (uint16_t)((_pv * 16383) / 127));
        } else if (tr->recording) {
            uint8_t  key  = (uint8_t)clamp_i(pitch, 0, 127);
            /* Drum tracks freeze tr->current_clip_tick (only per-lane playheads
             * advance), so derive the record tick from the master clock wrapped
             * to the clip window — AT automation is track-level, not lane-aware. */
            uint32_t _at_rec = tr->current_clip_tick;
            if (tr->pad_mode == PAD_MODE_DRUM) {
                clip_t *_atacl = &tr->clips[tr->active_clip];
                uint32_t _atwl = (uint32_t)_atacl->length * _atacl->ticks_per_step;
                uint32_t _atabs = (uint32_t)inst->global_tick * (uint32_t)TICKS_PER_STEP
                                + (uint32_t)inst->master_tick_in_step;
                _at_rec = (uint32_t)_atacl->loop_start * _atacl->ticks_per_step
                        + (_atwl ? (_atabs % _atwl) : 0);
            }
            {   /* where it was heard (the lead) */
                clip_t *_atcl = &tr->clips[tr->active_clip];
                _at_rec = lead_back(inst, _at_rec, (uint32_t)_atcl->loop_start * _atcl->ticks_per_step,
                                    (uint32_t)_atcl->length * _atcl->ticks_per_step);
            }
            uint32_t snap = (_at_rec / 12) * 12;
            at_auto_t *_atw = at_w_pool(inst, tr, tr->active_clip);
            int lane = _atw ? at_auto_alloc_lane(_atw, key) : -1;
            if (lane >= 0) {
                at_auto_set_point(_atw, lane,
                                  snap,
                                  (uint8_t)clamp_i(press, 0, 127));
                inst->state_dirty = 1;
            }
        }
        return 1;
    }

    if (!strcmp(sub, "chord_revoice")) {
        /* tN_chord_revoice "<pad> <p+p+p>" — the held Chord-layout pad <pad>
         * (0..31) now sounds these pitches: what it no longer has ends, what
         * it gains starts, common notes carry on. A pad not held is left
         * alone (its next press reads the pushed padmap). */
        const char *sp = val;
        while (*sp == ' ') sp++;
        int pad = 0, digits = 0;
        while (*sp >= '0' && *sp <= '9') { pad = pad * 10 + (*sp++ - '0'); digits++; }
        while (*sp == ' ') sp++;
        uint8_t ch[PAD_CHORD_MAX];
        int n = pad_parse_chord(&sp, ch);
        if (digits && n > 0 && ch[0] <= 127 && pad < 32 && tr->pad_mode != PAD_MODE_DRUM)
            pad_revoice(inst, tr, tidx, pad, ch, n);
        return 1;
    }

    if (!strcmp(sub, "padmap")) {
        /* tN_padmap "p0 p1 p2 ... p31" — 32 space-separated resolved
         * MIDI pitches for the 32 pads on track t. Pushed by JS whenever
         * computePadNoteMap recomputes (key / scale / scale-aware /
         * pad octave / layout / pad mode change). 0xFF = unmapped.
         * Consumed on the audio thread by on_midi. */
        const char *sp = val;
        int i;
        for (i = 0; i < 32; i++) {
            while (*sp == ' ') sp++;
            if (!*sp) break;
            /* A token is one pitch, or a Chord-layout pad's "p+p+p". A plain
             * payload parses exactly as it always did. */
            uint8_t ch[PAD_CHORD_MAX];
            int n = pad_parse_chord(&sp, ch);
            if (n == 0) break;
            inst->pad_note_map[tidx][i] = ch[0];
            memcpy(inst->pad_chord[tidx][i], ch, (size_t)n);
            inst->pad_chord_n[tidx][i] = (uint8_t)n;
        }
        /* Anything we didn't read stays at its previous value. JS is
         * expected to always send the full 32-entry payload.
         *
         * JS only ever pushes tN_padmap for the *currently active* track
         * (computePadNoteMap uses S.activeTrack), so the act of pushing
         * signals "this is now the active track." Active-track sync rides
         * here so it lands ATOMICALLY with the pad payload — a standalone
         * global key would arrive on its own mailbox write and could
         * interleave (or lose the single-slot last-write-wins race to the
         * frequent tN_ traffic). ⚠ P6 audit (2026-08-09): the old claim
         * here that "the host drops module-defined global set_param keys"
         * was a MISDIAGNOSIS — the overtake_dsp: path forwards any key
         * verbatim; the mailbox race is the real mechanism. The
         * shadow_inbound_pad_midi_active capability this comment once
         * referenced never existed in any tree.
         *
         * Pushing on every computePadNoteMap recompute (not just init)
         * means the enable below survives DSP instance recreate
         * (state_load destroy/recreate path). */
        /* The active track changed: melodic pads still held on the old one
         * would otherwise never end (their releases arrive for the new
         * track). End them now — a switch lets go of what you were holding. */
        if (inst->active_track < NUM_TRACKS && inst->active_track != (uint8_t)tidx) {
            int ot = inst->active_track;
            seq8_track_t *otr = &inst->tracks[ot];
            if (otr->pad_mode != PAD_MODE_DRUM)
                for (int pi = 0; pi < 32; pi++)
                    if (inst->pad_live_n[ot][pi]) pad_voices_off(inst, otr, ot, pi);
        }
        capture_set_active_track(inst, tidx);
        /* This is the flag the live_notes branch above early-returns on:
         * once padmap enables inbound, on_midi owns live dispatch and a
         * following live_notes push is a no-op. Keep the two in sync. */
        inst->dsp_inbound_enabled = 1;
        /* 33rd token = pad_dispatch_muted. When set, on_midi skips
         * drum_pad_event so modal gestures (Shift+bottom-row track
         * shortcut, Delete/Loop/Mute/Copy/Capture holds, etc.) don't
         * trigger Rpt1/Rpt2 latch on the prior active track. */
        while (*sp == ' ') sp++;
        if (*sp) {
            int pdm = 0;
            while (*sp >= '0' && *sp <= '9') { pdm = pdm * 10 + (*sp++ - '0'); }
            inst->pad_dispatch_muted = (pdm != 0) ? 1 : 0;
        }
        /* 34th token = delete_held. Moved here from the separate
         * t0_delete_held set_param to share the padmap's tick-based
         * self-heal and avoid onMidiMessage coalescing. */
        while (*sp == ' ') sp++;
        if (*sp) {
            int dh = 0;
            while (*sp >= '0' && *sp <= '9') { dh = dh * 10 + (*sp++ - '0'); }
            inst->delete_held = (dh != 0) ? 1 : 0;
        }
        /* 35th token = corun_left_silent. Set when computePadNoteMap
         * intentionally maps the left-column drum pads to 0xFF for
         * Move-native co-run (double-hit suppression). on_midi uses it to
         * exclude these benign 0xFF presses from the pad-drop diagnostic. */
        while (*sp == ' ') sp++;
        if (*sp) {
            int cls = 0;
            while (*sp >= '0' && *sp <= '9') { cls = cls * 10 + (*sp++ - '0'); }
            inst->corun_left_silent = (cls != 0) ? 1 : 0;
        }
        /* 36th token = drum_right_inert (the phrase browser owns the
         * right-hand drum pads). Absent = 0. */
        while (*sp == ' ') sp++;
        {
            int dri = 0;
            while (*sp >= '0' && *sp <= '9') { dri = dri * 10 + (*sp++ - '0'); }
            inst->drum_right_inert = (dri != 0) ? 1 : 0;
        }
        return 1;
    }

    return 0;
}
