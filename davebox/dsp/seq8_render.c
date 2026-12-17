/* seq8_render.c — render_block (the audio-callback driver) + master-clock seam.
 * Contents: seq8_clock_advance, seq8_tick_due, seq8_stopped_advance,
 * seq8_stopped_tick_due, clock_send_raw, clock_send_f8_tick,
 * seq8_clock_follow_tick, render_block. #include'd into seq8.c's single TU at
 * the original position (just before the API table that references
 * render_block); never compiled standalone. */
/* ------------------------------------------------------------------ */
/* render_block                                                         */
/* ------------------------------------------------------------------ */

/* ---- Master-clock seam --------------------------------------------------
 * The two halves of the "tick_accum += tick_delta; while (accum >= threshold)"
 * idiom, abstracted so the three render_block tick sites (count-in, stopped/
 * ARP, playing) and all per-tick body code stay byte-identical regardless of
 * clock source. Internal mode advances the sample accumulator; follow mode
 * consumes ticks queued from Move's 0xF8 by on_midi. clock_follow_on is the only
 * mode discriminator here — a future 3-way Internal/Sync/Auto enum drops in by
 * widening it without touching the call sites. */
static inline void seq8_clock_advance(seq8_instance_t *inst) {
    if (inst->follow_solo)                 /* clock-follow + Move never started: scratch internal clock */
        inst->solo_tick_accum += inst->solo_tick_delta;
    else if (!inst->clock_follow_on)
        inst->tick_accum += inst->tick_delta;
    /* follow mode (non-solo): ticks were queued into ext_tick_pending by on_midi */
}

/* Returns 1 and consumes one master tick when one is due, else 0. */
static inline int seq8_tick_due(seq8_instance_t *inst) {
    if (inst->follow_solo) {               /* scratch solo clock — never touches db's tempo fields */
        if (inst->solo_tick_accum >= inst->tick_threshold) {
            inst->solo_tick_accum -= inst->tick_threshold;
            return 1;
        }
        return 0;
    }
    if (inst->clock_follow_on) {
        if (inst->ext_tick_pending > 0) { inst->ext_tick_pending--; return 1; }
        return 0;
    }
    if (inst->tick_accum >= inst->tick_threshold) {
        inst->tick_accum -= inst->tick_threshold;
        return 1;
    }
    return 0;
}

/* The frame of this block a tick just consumed by seq8_tick_due fell on.
 * The block's whole tick_delta was added at its start, so the accumulator
 * left over says how far past the tick the block runs. Followed clocks
 * (Move's 0xF8) carry no position inside a block: frame 0. */
static inline uint8_t seq8_tick_frame(const seq8_instance_t *inst, int frames) {
    double past;
    if (inst->follow_solo || inst->clock_follow_on || !inst->tick_delta || frames <= 0) return 0;
    past = (double)inst->tick_accum / (double)inst->tick_delta * frames;
    if (past >= frames) return 0;              /* more than a block behind: due at once */
    {
        int f = (int)((double)frames - past);
        return (uint8_t)(f > frames - 1 ? frames - 1 : f);
    }
}

/* Stopped-state clock for the free-running arp/delay/repeat tick site (live
 * input arpeggiates / echoes while db transport is stopped). Distinct from the
 * main sequencer seam above: in follow mode while Move is STOPPED (no incoming
 * clock), this falls back to db's internal tick_delta so live noodling keeps a
 * tempo (Move's captured tempo, via the tempo-capture estimate) instead of
 * freezing. When Move IS running, it locks to Move's queued ext ticks. In
 * internal mode it always free-runs. The main transport (playing path) never
 * uses this — it stays a hard follow (Move stops → db stops). */
static inline void seq8_stopped_advance(seq8_instance_t *inst) {
    if (!inst->clock_follow_on || !inst->ext_transport_running)
        inst->tick_accum += inst->tick_delta;   /* internal free-run / follow-fallback */
    /* else: follow + Move running → ticks arrive via ext_tick_pending (no-op here) */
}
static inline int seq8_stopped_tick_due(seq8_instance_t *inst) {
    if (inst->clock_follow_on && inst->ext_transport_running) {
        if (inst->ext_tick_pending > 0) { inst->ext_tick_pending--; return 1; }
        return 0;
    }
    if (inst->tick_accum >= inst->tick_threshold) {
        inst->tick_accum -= inst->tick_threshold;
        return 1;
    }
    return 0;
}

/* Clock OUT: emit a single realtime status byte (0xF8/0xFA/0xFB/0xFC) to
 * external gear on cable 2 (USB-A) via the shim's audio-thread SPSC ring. MUST
 * be called only from the render/audio thread (single producer for the ring).
 * Byte 0 = USB-MIDI header (cable<<4 | CIN); for single-byte realtime, CIN =
 * 0x0F, so 0x20 | (rt>>4) = 0x2F. Requires Schwung 0.9.16+ (the audio-thread-safe
 * midi_send_external SPSC ring). */
static void clock_send_raw(seq8_instance_t *inst, uint8_t rt) {
    if (lead_hold_clock(inst, 1, rt)) return;          /* in time with the notes (LEAD_BLOCKS) */
    if (g_host && g_host->midi_send_external) {
        const uint8_t pkt[4] = { (uint8_t)(0x20 | ((rt >> 4) & 0x0F)), rt, 0, 0 };
        g_host->midi_send_external(pkt, 4);
    }
}
/* A click from this tick: heard with the notes, LEAD_FRAMES on (the lead). */
static inline void metro_click_start(seq8_instance_t *inst) {
    inst->metro_click_pos = 0;
    inst->metro_wait = lead_active(inst) ? LEAD_FRAMES : 0;
}

/* Per-master-tick 0xF8 emit: 96 PPQN / 4 = 24 PPQN. Self-gates: only emits when
 * clock-out is on and db is free-running (Move owns external sync when following). */
static inline void clock_send_f8_tick(seq8_instance_t *inst) {
    if (!inst->clock_send_on || inst->clock_follow_on) return;
    if (++inst->clock_send_phase >= 4) {
        inst->clock_send_phase = 0;
        clock_send_raw(inst, 0xF8);
    }
}

/* Transport to the instrument slots. The host broadcasts a realtime status
 * sent this way to every slot and counts it as the internal transport, which
 * is where a slot's MIDI FX and synced LFOs read Start, clock and Stop from.
 * Same message form as a note ([type, status, d1, d2]). Audio thread only. */
static void slot_clock_send(uint8_t rt) {
    if (lead_hold_clock(g_inst, 0, rt)) return;        /* in time with the notes (LEAD_BLOCKS) */
    if (g_host && g_host->midi_send_internal) {
        const uint8_t msg[4] = { 0x0F, rt, 0, 0 };
        g_host->midi_send_internal(msg, 4);
    }
}
/* Once per block: tell the host db's tempo when it changes. */
static inline void slot_tempo_declare(seq8_instance_t *inst) {
    const float bpm = inst->clock_follow_on ? 0.0f : (float)inst->tracks[0].pfx.cached_bpm;
    if (bpm == inst->declared_bpm) return;
    inst->declared_bpm = bpm;
    if (g_ext && g_ext->set_tempo) g_ext->set_tempo(bpm);
}
/* The names published for dAVEBOx's scales (SCALE_IVLS order). Move's own
 * spelling where the scale is also one of Move's, so one name means one
 * scale everywhere; the JS SCALE_NAMES table is the same list
 * (test_move_info_publish.c pins the two together). */
static const char *const MI_SCALE_NAMES[14] = {
    "Major", "Minor", "Dorian", "Phrygian", "Lydian", "Mixolydian",
    "Locrian", "Harmonic Minor", "Melodic Minor",
    "Pentatonic Major", "Pentatonic Minor", "Blues", "Whole Tone", "Diminished",
};
/* Once per block: publish db's key, scale, tempo and transport for modules
 * that read the host's (move_info.h, schwung_move_info()), when any of them
 * changes. The key and scale are the EFFECTIVE ones -- a transpose preview's
 * candidate while it is up -- as for db's own scale-aware effects, so a
 * module harmonizes with what is heard. What db does not know reads as
 * move_info's explicit unknown. */
static void move_info_publish(seq8_instance_t *inst) {
    if (!g_ext || !g_ext->set_move_info) return;
    const int     key  = eff_pad_key(inst);
    const int     scl  = eff_pad_scale(inst);
    const uint8_t play = inst->playing ? 1 : 0;
    const float   bpm  = (float)inst->tracks[0].pfx.cached_bpm;
    if (inst->mi_published && key == inst->mi_key && scl == inst->mi_scale &&
            play == inst->mi_playing && bpm == inst->mi_bpm) return;
    inst->mi_published = 1;
    inst->mi_key = (int8_t)key; inst->mi_scale = (uint8_t)scl;
    inst->mi_playing = play;    inst->mi_bpm = bpm;
    move_info_t mi;
    int i;
    memset(&mi, 0, sizeof mi);
    mi.size = sizeof mi;
    mi.version = MOVE_INFO_VERSION;
    mi.valid = 1;
    mi.playing = play;
    mi.metronome_on = mi.midi_clock_sync = mi.input_monitoring = 255;
    mi.root_note = (key >= 0 && key < 12) ? (int8_t)key : -1;
    mi.selected_track = -1;
    mi.global_quant = -1;
    mi.tempo = bpm > 0 ? bpm : -1.0f;
    mi.groove = -1.0f;
    mi.master_db = -1000.0f;
    if (scl >= 0 && scl < 14) snprintf(mi.scale, sizeof mi.scale, "%s", MI_SCALE_NAMES[scl]);
    mi.song_beats = -1.0;
    for (i = 0; i < MOVE_INFO_TRACKS; i++) {
        mi.track[i].color_id = -1;
        mi.track[i].type = -1;
        mi.track[i].muted = mi.track[i].soloed = mi.track[i].selected = 255;
        mi.track[i].volume_db = -1000.0f;
    }
    g_ext->set_move_info(&mi, sizeof mi);
}
/* Once per block, before the tick loops: Start on the play edge, Stop on the
 * stop edge (and when follow takes over mid-play). */
static inline void slot_clock_edges(seq8_instance_t *inst) {
    const uint8_t run = (inst->playing && !inst->clock_follow_on) ? 1 : 0;
    if (run == inst->slot_clock_running) return;
    slot_clock_send(run ? 0xFA : 0xFC);
    inst->slot_clock_phase = 0;
    inst->slot_clock_running = run;
}
/* Per master tick while playing: 96 PPQN / 4 = 24 PPQN. */
static inline void slot_clock_f8_tick(seq8_instance_t *inst) {
    if (!inst->slot_clock_running) return;
    if (++inst->slot_clock_phase >= 4) {
        inst->slot_clock_phase = 0;
        slot_clock_send(0xF8);
    }
}

/* Switch track t to `clip`: THE launch body, for every launch wherever it
 * lands — a hand launch at its boundary, at a page stop, at once (Now), and a
 * song section. `elapsed` says which:
 *   TRACK_LAUNCH_HAND  a quantized hand launch at its boundary: the clip comes
 *                      in where a launch puts it (the master clock; its top at
 *                      Launch 1-bar or for a one-shot)
 *   TRACK_LAUNCH_PAGE  the same at a page stop (the caller has stopped the
 *                      track and silenced it)
 *   TRACK_LAUNCH_NOW   launch_quant Now, the moment it is asked (the SPI
 *                      thread: tN_launch_clip, a scene launch)
 *   a tick count       a song section: the clip comes in that many ticks from
 *                      its top, and its Iter count, lanes and automation
 *                      restart with it: the song's rule, phase = f(section,
 *                      ticks since its start).
 * Now grew apart from the boundary launch as a copy of its own; where they
 * still differ it is marked (now), each difference kept as it was.
 * A hand launch waiting on this track is the caller's to keep (a song's). */
static void track_launch_at(seq8_instance_t *inst, int t, int clip, uint32_t elapsed) {
    seq8_track_t *tr = &inst->tracks[t];
    const int now  = elapsed == TRACK_LAUNCH_NOW;
    const int page = elapsed == TRACK_LAUNCH_PAGE;
    const int song = !now && !page && elapsed != TRACK_LAUNCH_HAND;
    const uint32_t mt = inst->global_tick * (uint32_t)TICKS_PER_STEP + inst->master_tick_in_step;
    clip_t *cl;
    /* the song has settled its own notes (song_enter); a page stop's caller too */
    if (!song && !page) silence_track_notes_v2(inst, tr);
    if (now) {
        /* (now) Where the new clip comes in, decided against the clip
         * playing (Josh, 2026-10-28, on a 1-bar and a 4-bar clip: "it's not
         * switching at the right spot" → song position; "we should fix there
         * too" — every clip type). Same length (and both forward) as the
         * playing clip: it takes over that clip's phase, as it always did (a
         * clip launched on a bar runs from its own start, not the song's).
         * Otherwise, or with nothing playing: where it would be had it
         * played since the transport started, in any direction — the song
         * position, as a quantized launch and a drum lane (below) already
         * do. A one-shot clip always plays from its top (Josh, 2026-11-10). */
        clip_t *ncl = &tr->clips[clip];
        const clip_t *ocl = &tr->clips[tr->active_clip];
        const uint16_t newlen = ncl->length, nls = ncl->loop_start;
        const uint32_t ntps = ncl->ticks_per_step ? ncl->ticks_per_step : TICKS_PER_STEP;
        const uint32_t otps = ocl->ticks_per_step ? ocl->ticks_per_step : TICKS_PER_STEP;
        if (au_shot(inst, t, clip)) {
            tr->current_step = initial_clip_step(nls, newlen, ncl->playback_dir);
            ncl->pp_dir_state = initial_pp_dir(ncl->playback_dir);
            tr->tick_in_step = 0;
            tr->rec_origin = mt;                 /* (from its top, now) */
        } else if (tr->clip_playing && ncl->playback_dir == 0 && ocl->playback_dir == 0 &&
                   otps == ntps && ocl->length == newlen)
            tr->current_step = (uint16_t)(nls + tr->current_step % newlen);   /* (the old clip's place: its origin) */
        else {
            melodic_anchor_playhead(inst, tr, ncl);
            tr->rec_origin = 0;                  /* (the song position: the clock's 0) */
        }
    }
    /* The OLD clip's automation lets go before the new clip takes over (Josh,
     * 2026-09-04: "an empty clip loads with the same automation" — the
     * parameters sat where the old clip's lanes left them). ONE decision for
     * both halves — see pa_switch_track. Audio thread: direct (not on the
     * recorder's copy: notes only). (now) The SPI thread REQUESTS it — the
     * ring keeps its one producer — and the audio thread serves both halves
     * next block (Josh, device 2026-09-12: "clip B with no automation picks
     * up where clip A's automation left off and stays there"). */
    if (now) pa_switch_request(inst, t, (int)tr->active_clip, clip);
    else if (page || !inst->rec_on) pa_switch_track(inst, t, (int)tr->active_clip, clip);
    tr->active_clip  = (uint8_t)clip;
    inst->au_trk[t].shot_cut = 0;
    if (!song) tr->queued_clip = -1;
    tr->clip_playing = 1;
    if (now) {
        /* (now) cycled lanes stay in step with the song (a 1-bar launch's
         * origin must not survive into this clip); the lane clock's cycle
         * count is left as it was. One aligned 32-bit store, read by the
         * audio thread. */
        tr->pa_origin = 0;
    } else {
        PA_LANE_CLOCK_RESET(tr);
        PA_LANE_ORIGIN_AT_LAUNCH(inst, tr);
    }
    if (song) tr->pa_origin = inst->global_tick * (uint32_t)TICKS_PER_STEP
                              + inst->master_tick_in_step - elapsed;
    if (song) tr->rec_origin = mt - elapsed;
    if (!page) tr->song_origin = song ? tr->pa_origin : 0;   /* (a page stop leaves it as it was) */
    if (now) pfx_sync_from_clip(tr);   /* (now) before the program, on every kind of track */
    /* The incoming clip's program / bank (for Now too: ruled 2026-11-21). */
    clip_send_program(tr, &tr->clips[tr->active_clip]);
    if (now) {
        /* (never true today: each placement above leaves the tick inside
         * the new clip's step; kept as the copy had it) */
        if (tr->tick_in_step >= tr->clips[clip].ticks_per_step) tr->tick_in_step = 0;
        clip_clear_suppress(&tr->clips[clip]);   /* (now) the clip itself, on every kind of track */
    }
    /* Clear any lingering recording-suppressor flags on the
     * newly-active clip. Without this, notes recorded in a
     * prior session that never saw a loop wrap (because the
     * user switched clips before the cycle completed) stay
     * suppressed and miss their first cycle on re-launch. */
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[tr->active_clip]) {
        drum_clip_t *dc = tr->drum_clips[tr->active_clip];
        int _dl;
        if (song) pfx_sync_from_clip(tr);    /* each lane's effects are the clip's */
        for (_dl = 0; _dl < DRUM_LANES; _dl++) {
            const clip_t *_nc = &dl_r(dc, _dl)->clip;
            drum_lane_t *_nc_w = dl_rt(dc, _dl);
            if (_nc_w) clip_clear_suppress(&_nc_w->clip);   /* unowned: no notes */
            if (song) {
                drum_lane_anchor_dc_at(tr, dc, _dl, elapsed);
                if (_nc_w) _nc_w->clip.loop_cycle = 0;
            /* Launch 1-bar restarts EVERYTHING from its beginning,
             * drum lanes included (Josh, 2026-09-26); every other
             * setting keeps each lane in step with the song. (Now is
             * launch_quant 0: in step.) */
            } else if (!now && inst->launch_quant == 5) {
                tr->rec_origin = mt;
                tr->drum_current_step[_dl] = initial_clip_step(_nc->loop_start, _nc->length, _nc->playback_dir);
                if (_nc_w) _nc_w->clip.pp_dir_state = initial_pp_dir(_nc->playback_dir);   /* unowned: already +1 */
                tr->drum_tick_in_step[_dl] = 0;
            } else {
                tr->rec_origin = 0;
                drum_lane_anchor_dc(inst, tr, dc, _dl);
            }
        }
        if (song) dc->empty_loop_cycle = 0;
    } else if (tr->pad_mode != PAD_MODE_DRUM && !now) {   /* ((now) placed above) */
        pfx_sync_from_clip(tr);
        cl = &tr->clips[tr->active_clip];
        clip_clear_suppress(cl);
        if (song) {
            melodic_anchor_at(tr, cl, elapsed);
            cl->loop_cycle = 0;
        /* a one-shot clip always plays from its top */
        } else if (inst->launch_quant < 5 && !au_shot(inst, t, tr->active_clip)) {
            melodic_anchor_playhead(inst, tr, cl);
            tr->rec_origin = 0;
        } else {
            tr->current_step = initial_clip_step(cl->loop_start, cl->length, cl->playback_dir);
            cl->pp_dir_state = initial_pp_dir(cl->playback_dir);
            tr->tick_in_step = 0;
            tr->rec_origin = mt;
        }
    }
    if (song) {
        /* What a wrap clears, and a groove claim made for the old pass. An
         * Audio clip's own engine reads "just started" from these. */
        memset(tr->live_recorded_steps, 0, 32);
        tr->early_tok_n = 0;
        if (tr->pad_mode == PAD_MODE_AUDIO) {
            inst->au_trk[t].free_on = 0;
            inst->au_trk[t].last_tick = -1;
            inst->au_trk[t].ent_pass = 0;
            /* (a Free Shot's time is from its top, as its region's offset
             * is: a split's second half goes on where the first stops) */
            inst->au_trk[t].ent_t = au_shot(inst, t, clip) ? elapsed : 0;
            if (au_shot_over(inst, t, clip, elapsed)) tr->clip_playing = 0;   /* (nothing of it left to play) */
        }
    } else if (now) {
        tr->pending_page_stop = 0;
        tr->will_relaunch     = 0;
        rui_mark(inst, t, clip);   /* rui_index ac/qc/pl */
    } else if (tr->record_armed) {
        /* a take armed for this launch starts with it */
        memset(tr->drum_last_rec_step, 0xFF, sizeof(tr->drum_last_rec_step));
        tr->recording    = 1;
        tr->record_armed = 0;
    }
    song_track_launched(inst, t, clip, elapsed);   /* (every kind lands here) */
}

/* Clock-follow housekeeping run once per block from render_block: advance the
 * staleness time base, drain the MovePlay inject toward the desired Move
 * transport, and apply the start-timeout fallback. RT-safe (no alloc / IO). */
static void seq8_clock_follow_tick(seq8_instance_t *inst, int frames) {
    if (!inst->clock_follow_on) return;
    inst->ext_sample_clock += (uint32_t)frames;

    /* Hybrid stop detection: Move was running but its clock went stale. */
    if (inst->ext_transport_running && inst->ext_clock_seen) {
        uint32_t since = inst->ext_sample_clock - inst->ext_clock_last_sample;
        if (since > (uint32_t)CLKFOLLOW_STALE_SAMPLES) {
            inst->ext_transport_running = 0;
            inst->ext_tick_pending      = 0;
            if (inst->playing || inst->count_in_ticks > 0) ext_transport_stop(inst);
        }
    }

    /* Tempo capture: track Move's tempo (measured from the inter-0xF8 sample
     * period EMA, accumulated in on_midi) into db's internal tick_delta +
     * per-pfx cached_bpm. Keeps the stopped-state fallback running at Move's
     * tempo and the BPM readout (get_param "bpm" reads cached_bpm) honest with
     * no manual matching. The estimate persists when Move stops (last value
     * holds), so the fallback inherits Move's last tempo. Change-gated to avoid
     * per-block churn across all tracks/lanes. */
    if (inst->ext_clock_period_ema > 0.0f) {
        double bpm = (double)inst->sample_rate * 60.0
                     / ((double)inst->ext_clock_period_ema * 24.0);
        if (bpm >= 30.0 && bpm <= 300.0
                && (inst->clock_follow_bpm_applied <= 0.0
                    || bpm > inst->clock_follow_bpm_applied + 0.1
                    || bpm < inst->clock_follow_bpm_applied - 0.1)) {
            inst->clock_follow_bpm_applied = bpm;
            inst->tick_delta = (uint32_t)((double)MOVE_FRAMES_PER_BLOCK * bpm * (double)PPQN);
            int tb, tbl;
            for (tb = 0; tb < NUM_TRACKS; tb++) {
                inst->tracks[tb].pfx.cached_bpm = bpm;
                for (tbl = 0; tbl < DRUM_LANES; tbl++)
                    inst->tracks[tb].drum_lane_pfx[tbl].cached_bpm = bpm;
            }
        }
    }

    /* Drain the MovePlay (CC 85) toggle: press one block, release after a gap.
     * Fired from here (render_block) — a set_param-context inject is unreliable. */
    if (inst->move_play_inject_phase == 1) {
        if (g_host && g_host->midi_inject_to_move) {
            uint8_t pkt[4] = { 0x0B, 0xB0, MOVE_PLAY_CC, 127 };
            g_host->midi_inject_to_move(pkt, 4);
        }
        inst->move_play_inject_phase = 2;
        inst->move_play_inject_wait  = MOVE_PLAY_RELEASE_SAMPLES;
    } else if (inst->move_play_inject_phase == 2) {
        inst->move_play_inject_wait -= frames;
        if (inst->move_play_inject_wait <= 0) {
            if (g_host && g_host->midi_inject_to_move) {
                uint8_t pkt[4] = { 0x0B, 0xB0, MOVE_PLAY_CC, 0 };
                g_host->midi_inject_to_move(pkt, 4);
            }
            inst->move_play_inject_phase = 0;
            /* a cancelled start's 0xFA came while the release was going out:
             * now toggle Move off (case 0xFA) */
            if (inst->follow_start_cancelled == 2) { inst->follow_start_cancelled = 0; inst->move_play_inject_phase = 1; }
        }
    }
    if (inst->follow_start_cancelled == 1 && inst->follow_cancel_left > 0) {
        inst->follow_cancel_left -= frames;
        if (inst->follow_cancel_left <= 0) { inst->follow_cancel_left = 0; inst->follow_start_cancelled = 0; }
    }

    /* Start-timeout fallback: we injected a start but Move's clock never came in
     * time (the window is sized to cover Move's Link transport-sync, ~1 bar). If
     * Move genuinely never starts, DON'T drop the count-in — run this take on a
     * scratch internal clock at the last-known tempo (follow_solo) so the user
     * still gets their count-in. db's real tempo state is NOT written (we only
     * read cached_bpm to size solo_tick_delta); follow_solo is cleared on stop /
     * real Move start, so it evaporates after this take. A one-shot flag raises a
     * JS popup. RT-safe: no logging, no get_bpm (cached_bpm only). */
    if (inst->follow_start_timeout > 0) {
        inst->follow_start_timeout -= frames;
        if (inst->follow_start_timeout <= 0) {
            uint8_t kind = inst->follow_start_kind;
            inst->follow_start_timeout = 0;
            inst->follow_start_kind    = 0;
            if (!inst->ext_transport_running) {
                double _bpm = (double)inst->tracks[0].pfx.cached_bpm;
                if (_bpm < 20.0 || _bpm > 400.0) _bpm = 120.0;
                inst->solo_tick_delta       = (uint32_t)((double)MOVE_FRAMES_PER_BLOCK * _bpm * (double)PPQN);
                inst->solo_tick_accum       = 0;
                inst->follow_solo           = 1;
                inst->solo_fallback_pending = 1;   /* JS popup one-shot */
                /* kind==2: keep count_in_ticks — the count-in now drains on the
                 * solo clock, then fires transport+recording as normal. kind==1
                 * (plain play): start immediately on the solo clock. */
                if (kind != 2 && !inst->playing) ext_transport_start(inst);
            }
        }
    }
}

/* The remote session grid's live state — transport, and each track's active,
 * queued and playing clip, mute, solo and route — changes without an edit: a
 * launch, the switch at the bar line, a stop, a mute from the device. None of
 * those bumped rui_content_rev, and the browser only re-reads the snapshot
 * (rui_index) on a rev change; the host also serves that snapshot from a cache
 * refreshed only on a rev change. So the grid's playing / queued highlights
 * lagged until some unrelated edit, and a later full read (a reconnect, a
 * return to the tab) could be served the state of minutes ago. One check per
 * block over the fields rui_index carries covers every path that changes them.
 * RT-safe: a few dozen byte loads, no allocation. */
static void rui_live_check(seq8_instance_t *inst) {
    uint32_t h = 2166136261u;
#define RUI_LIVE_MIX(v) (h = (h ^ (uint32_t)(v)) * 16777619u)
    RUI_LIVE_MIX(inst->playing ? 1 : 0);
    for (int t = 0; t < NUM_TRACKS; t++) {
        const seq8_track_t *tr = &inst->tracks[t];
        RUI_LIVE_MIX(tr->active_clip);
        RUI_LIVE_MIX((uint8_t)tr->queued_clip);
        RUI_LIVE_MIX(tr->clip_playing ? 1 : 0);
        RUI_LIVE_MIX(inst->mute[t]);
        RUI_LIVE_MIX(inst->solo[t]);
        RUI_LIVE_MIX(tr->pad_mode);
        RUI_LIVE_MIX(tr->pfx.route);
        RUI_LIVE_MIX(tr->channel);
        RUI_LIVE_MIX(tr->pfx.slot);
        RUI_LIVE_MIX(tr->pfx.midi_to);
    }
    h = song_remote_sig(inst, h);
#undef RUI_LIVE_MIX
    if (h != inst->rui_live_sig) {
        inst->rui_live_sig = h;
        rui_content(inst);
    }
}

/* The order tracks play a tick in: the Conductor first, then the others in
 * index order (ruled 2026-11-21). Its note-on / note-off / mute-clear set the
 * shift for the tick, so every responder hears the same shift whatever its
 * track number. The Conductor emits no MIDI, so moving it first reorders
 * nothing on the wire. */
static inline int track_play_order(const seq8_instance_t *inst, int i) {
    int c = (int)inst->conductor_track;
    if (c < 0 || c >= NUM_TRACKS) return i;
    if (i == 0) return c;                /* A1-first */
    return (i <= c) ? i - 1 : i;
}

/* One master tick of track t's playback, before any track advances: its
 * gate countdown, ratchet sub-hits, a queued launch, automation, the notes
 * due, the input engines, SEQ ARP and pad pressure. Also run, on a scratch
 * copy of a track, by the song's recorder (seq8_record.c: inst->rec_on). */
static void track_play_tick(seq8_instance_t *inst, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    clip_t *cl = &tr->clips[tr->active_clip];

    /* Safety net: snap playhead into window before emission. Catches
     * any OOB write that slips past per-handler clamps so out-of-window
     * notes can never fire. Logs once per snap event as a breadcrumb. */
    if (tr->clip_playing) {
        if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[tr->active_clip]) {
            int _dl;
            for (_dl = 0; _dl < DRUM_LANES; _dl++) {
                const clip_t *_dlc = &dl_r(tr->drum_clips[tr->active_clip], _dl)->clip;
                drum_lane_t *_dlc_w = dl_rt(tr->drum_clips[tr->active_clip], _dl);
                uint16_t _dle = (uint16_t)(_dlc->loop_start + _dlc->length);
                if (tr->drum_current_step[_dl] < _dlc->loop_start
                        || tr->drum_current_step[_dl] >= _dle) {
#if SEQ8_DEBUG_PROBES
                    char _msg[160];
                    snprintf(_msg, sizeof(_msg),
                        "WINDOW SNAP: t%d lane%d playhead %u -> %u (window [%u,%u))",
                        t, _dl, (unsigned)tr->drum_current_step[_dl],
                        (unsigned)_dlc->loop_start,
                        (unsigned)_dlc->loop_start, (unsigned)_dle);
                    seq8_ilog(inst, _msg);
#endif
                    tr->drum_current_step[_dl] = initial_clip_step(_dlc->loop_start, _dlc->length, _dlc->playback_dir);
                    if (_dlc_w) _dlc_w->clip.pp_dir_state = initial_pp_dir(_dlc->playback_dir);   /* unowned: already +1 */
                }
            }
        } else {
            uint16_t _le = (uint16_t)(cl->loop_start + cl->length);
            if (tr->current_step < cl->loop_start || tr->current_step >= _le) {
#if SEQ8_DEBUG_PROBES
                char _msg[160];
                snprintf(_msg, sizeof(_msg),
                    "WINDOW SNAP: t%d melodic playhead %u -> %u (window [%u,%u))",
                    t, (unsigned)tr->current_step,
                    (unsigned)cl->loop_start,
                    (unsigned)cl->loop_start, (unsigned)_le);
                seq8_ilog(inst, _msg);
#endif
                tr->current_step = initial_clip_step(cl->loop_start, cl->length, cl->playback_dir);
                cl->pp_dir_state = initial_pp_dir(cl->playback_dir);
            }
        }
    }

    /* a written-in copy's echoes and arpeggios; coming round (its region
     * made longer than it), they end, so each pass sounds as the span did */
    if (tr->own_pending_count && tr->clip_playing && cl->loop_cycle > 0 && tr->current_step == cl->loop_start && tr->tick_in_step == 0
            && tr->pad_mode != PAD_MODE_DRUM)
        own_silence(tr);
    if (tr->own_pending_count) own_tick(tr);
    /* Gate countdown: decrement each play_pending slot; fire note-off at 0.
     * Runs before note-on so a gate expiring at step boundary doesn't double-fire. */
    {
        int pp;
        for (pp = 0; pp < (int)tr->play_pending_count; ) {
            if (tr->play_pending[pp].ticks_remaining > 0)
                tr->play_pending[pp].ticks_remaining--;
            if (tr->play_pending[pp].ticks_remaining == 0) {
                if (tr->pad_mode == PAD_MODE_DRUM && tr->play_pending[pp].lane_idx != 0xFF)
                    drum_pfx_note_off(inst, tr, &tr->drum_lane_pfx[tr->play_pending[pp].lane_idx], tr->play_pending[pp].pitch);
                else
                    pfx_note_off(inst, tr, tr->play_pending[pp].pitch);
                tr->play_pending[pp] = tr->play_pending[tr->play_pending_count - 1];
                tr->play_pending_count--;
            } else {
                pp++;
            }
        }
        tr->note_active = (tr->play_pending_count > 0) ? 1 : 0;
    }
    if (tr->carry_count) song_carry_tick(inst, tr);

    /* v=34 Ratchet sub-hit fire: any ratchet_pending slot whose
     * ticks_until_fire reaches 0 fires its note-on now and is moved
     * into play_pending for its own gate countdown. Same-pitch
     * play_pending entries are silenced first to avoid stuck voices
     * when the previous sub-hit's gate hasn't elapsed yet. Runs
     * after the gate countdown above so a clean note-off at the
     * sub-hit boundary fires before the next sub-hit's note-on. */
    {
        int rp;
        for (rp = 0; rp < (int)tr->ratchet_pending_count; ) {
            if (tr->ratchet_pending[rp].ticks_until_fire > 0)
                tr->ratchet_pending[rp].ticks_until_fire--;
            if (tr->ratchet_pending[rp].ticks_until_fire == 0) {
                uint8_t  _rp_pitch = tr->ratchet_pending[rp].pitch;
                uint8_t  _rp_vel   = tr->ratchet_pending[rp].vel;
                uint16_t _rp_gate  = tr->ratchet_pending[rp].gate;
                uint8_t  _rp_lane  = tr->ratchet_pending[rp].lane_idx;
                const uint8_t _rp_pk = inst->rec_pre;   /* (the recorder: the hit is its strike's) */
                if (inst->rec_on) inst->rec_pre = tr->ratchet_pending[rp].pre;
                /* Silence any same-pitch play_pending entry first: live, any
                 * lane's (two lanes on one note cut each other, as a hit
                 * does: pp_cut_lane); a written-in copy's strike, its own */
                int _pp2;
                for (_pp2 = 0; _pp2 < (int)tr->play_pending_count; _pp2++) {
                    const uint8_t _pl = tr->play_pending[_pp2].lane_idx;
                    if (tr->play_pending[_pp2].pitch == _rp_pitch && (!tr->ratchet_pending[rp].wri || _pl == _rp_lane)) {
                        if (_pl < DRUM_LANES)
                            drum_pfx_note_off(inst, tr, &tr->drum_lane_pfx[_pl], _rp_pitch);
                        else
                            pfx_note_off(inst, tr, _rp_pitch);
                        tr->play_pending[_pp2] = tr->play_pending[tr->play_pending_count - 1];
                        tr->play_pending_count--;
                        break;
                    }
                }
                /* Fire note-on (melodic/drum split by lane_idx). Under a
                 * table groove the sub-hit waits as long as the step's
                 * first hit did, not as long as the slot it happens to
                 * fire in says. */
                uint64_t _rp_held = inst->swing_step_delay;
                uint8_t  _rp_held_x = inst->park_explicit;
                if (tr->ratchet_pending[rp].has_park && inst->groove.kind == GROOVE_TABLE) {
                    inst->swing_step_delay = tr->ratchet_pending[rp].park;
                    inst->park_explicit = 1;
                }
                if (_rp_lane != 0xFF)
                    drum_pfx_note_on(inst, tr, &tr->drum_lane_pfx[_rp_lane], _rp_pitch, _rp_vel);
                else {
                    /* a Slicer step's sub-hit: its sound again */
                    if (tr->ratchet_pending[rp].xon && _rp_pitch >= AU_NOTE_BASE && _rp_pitch - AU_NOTE_BASE < AU_MAX_SLICES) {
                        au_track_t *_at = &inst->au_trk[t];
                        int _sl = _rp_pitch - AU_NOTE_BASE;
                        _at->nm_on[_sl] = 1; _at->nm_rev[_sl] = tr->ratchet_pending[rp].xrev;
                        _at->nm_semi[_sl] = tr->ratchet_pending[rp].xsemi;
                        _at->nm_start[_sl] = tr->ratchet_pending[rp].xstart;
                        _at->nm_len[_sl] = tr->ratchet_pending[rp].xlen;
                        _at->nm_vg[_sl] = (float)tr->ratchet_pending[rp].xvg / 100.0f;
                    }
                    pfx_note_on(inst, tr, _rp_pitch, _rp_vel);
                    pfx_set_gate_override(inst, tr, _rp_pitch,
                        pfx_ticks_to_smp(inst, tr, (uint32_t)_rp_gate));
                }
                inst->swing_step_delay = _rp_held; inst->park_explicit = _rp_held_x;
                inst->rec_pre = _rp_pk;
                /* Push to play_pending for the sub-hit's own gate countdown */
                pp_push(inst, tr, _rp_pitch, _rp_pitch, _rp_gate, _rp_lane);
                /* Drop the slot, keeping the rest in the order queued: the
                 * sub-hits due on one tick then strike the step's notes in
                 * its order every time, as the first hit did (a swap-and-pop
                 * reversed them, and the lane's echoes follow the hit struck
                 * last) */
                {
                    const int _rn = (int)tr->ratchet_pending_count - 1 - rp;
                    if (_rn > 0)
                        memmove(&tr->ratchet_pending[rp], &tr->ratchet_pending[rp + 1],
                                (size_t)_rn * sizeof tr->ratchet_pending[0]);
                }
                tr->ratchet_pending_count--;
            } else {
                rp++;
            }
        }
    }

    if (inst->master_tick_in_step == 0) {
        /* Quantized boundary: launch queued clip (only if not waiting for page stop) */
        if (tr->queued_clip >= 0 && !tr->pending_page_stop &&
            inst->global_tick % QUANT_STEPS[inst->launch_quant] == 0) {
            track_launch_at(inst, t, (int)tr->queued_clip, TRACK_LAUNCH_HAND);
            cl = &tr->clips[tr->active_clip];
        }

        /* Press-Record during playback: arm at next bar boundary so
         * recording starts at the top of the next 16-step page rather
         * than mid-page. Adaptive arms additionally reset the clip's
         * playhead to loop_start so the boundary becomes the new step 0
         * (avoids the "empty leading page" in adaptive mode). Fixed-mode
         * arms never enter this path — JS sends recording=1 directly
         * for them since the existing clip grid is the meaningful frame. */
        if (tr->recording_pending_page && inst->global_tick % 16 == 0) {
            tr->recording_pending_page = 0;
            tr->recording              = 1;
            if (tr->recording_adaptive_arm) {
                tr->recording_adaptive_arm = 0;
                if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[tr->active_clip]) {
                    int _dl;
                    for (_dl = 0; _dl < DRUM_LANES; _dl++) {
                        const clip_t *_dlc = &dl_r(tr->drum_clips[tr->active_clip], _dl)->clip;
                        drum_lane_t *_dlc_w = dl_rt(tr->drum_clips[tr->active_clip], _dl);
                        tr->drum_current_step[_dl] = initial_clip_step(_dlc->loop_start, _dlc->length, _dlc->playback_dir);
                        if (_dlc_w) _dlc_w->clip.pp_dir_state = initial_pp_dir(_dlc->playback_dir);   /* unowned: already +1 */
                        tr->drum_tick_in_step[_dl] = 0;
                    }
                } else if (tr->pad_mode != PAD_MODE_DRUM) {
                    clip_t *_mcl = &tr->clips[tr->active_clip];
                    tr->current_step = initial_clip_step(_mcl->loop_start, _mcl->length, _mcl->playback_dir);
                    _mcl->pp_dir_state = initial_pp_dir(_mcl->playback_dir);
                    tr->tick_in_step = 0;
                }
            }
        }

        /* Page stop: silence at next main clock bar boundary (global_tick % 16). */
        if (tr->pending_page_stop && inst->global_tick % 16 == 0) {
            tr->pending_page_stop = 0;
            tr->clip_playing      = 0;
            silence_track_notes_v2(inst, tr);
            if (tr->queued_clip >= 0) {
                track_launch_at(inst, t, (int)tr->queued_clip, TRACK_LAUNCH_PAGE);
                if (tr->pad_mode != PAD_MODE_DRUM) cl = &tr->clips[tr->active_clip];
            }
        }
    }

    /* PARAMETER AUTOMATION, BEFORE THIS TICK'S NOTES. A step's lock is
     * the value its note is meant to be played with, so it has to
     * reach the instrument first: a chain parameter written here (see
     * pa_emit_chain) precedes the note-on below in the same render
     * call, and the synth voices that note with it. Evaluated after
     * the notes — as this was until 2026-10-06 — the value trailed
     * its own step. After the launch block above, which decides
     * active_clip. Not on the recorder's copy (seq8_record.c): it plays
     * notes only, and its lanes stay what they are. */
    if (tr->clip_playing && !inst->rec_on &&
        (tr->pad_mode != PAD_MODE_DRUM || tr->drum_clips[tr->active_clip])) {
        clip_t    *_acl = &tr->clips[tr->active_clip];
        uint32_t   _tps = _acl->ticks_per_step;
        /* Playhead: melodic uses the track step counter. On drum that is
         * frozen (only per-lane counters advance), and automation is one
         * timeline for the whole clip — the master clock wrapped to the
         * LONGEST LANE's window (pa_drum_clip_tick, the one owner). */
        uint32_t   _winlen = (uint32_t)_acl->length * _tps;
        uint32_t   _ct  = (tr->pad_mode == PAD_MODE_DRUM)
                          ? pa_drum_clip_tick(inst, tr, (int)tr->active_clip, &_tps, &_winlen)
                          : ((uint32_t)tr->current_step * _tps + tr->tick_in_step);
        /* Per-parameter automation (Front 3). It reads its own store and
         * emits the MIDI targets itself, writes the chain parameters it
         * has been told how to address, and stages the rest for JS.
         * pa_playback_scan is audio-thread safe — it allocates nothing
         * and discards any pass a concurrent edit overlapped. */
        uint64_t _hold;
        uint32_t _lead = groove_track_lead(inst, tr, &_hold);
        pa_playback_scan_lead(inst, tr, t, (int)tr->active_clip, _ct,
                              _winlen, _lead, _hold, pa_emit_midi);
        /* And the knobs under a hand while Record is on: written along
         * the same playhead, one cell at a time. */
        pa_record_tick(inst, tr, t, (int)tr->active_clip, _ct, _tps, _winlen);
    }

    /* Note-on: drum and melodic paths share the same note-firing logic but
     * drum iterates all 32 lanes, applying each lane's pfx params before scanning. */
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[tr->active_clip]) {
        if (tr->clip_playing && !note_mute(inst, t)) {
            int l, _gn_t = -1;   /* the track's early slots: asked once a tick, by the first lane that plays */
            for (l = 0; l < DRUM_LANES; l++) {
                /* an unowned lane has no notes: nothing to fire */
                drum_lane_t *lane = dl_rt(tr->drum_clips[tr->active_clip], l);
                if (!lane) continue;
                clip_t      *dlc  = &lane->clip;
                drum_pfx_t  *dpx  = &tr->drum_lane_pfx[l];
                if (dlc->note_count == 0) continue;
                if (effective_drum_mute(tr, l)) continue;
                uint8_t  lane_note = tr->drum_lane_note[l];
                if (_gn_t < 0) _gn_t = groove_track_early_n(inst, tr);
                int _gp, _gn = _gn_t;
                for (_gp = 0; _gp <= _gn; _gp++) {
                groove_pass_t _g;
                if (!groove_pass(inst, tr, dlc, tr->drum_current_step[l], tr->drum_tick_in_step[l], _gp, &_g)) continue;
                uint32_t cct = _g.cct;
                uint16_t ni2, _dk, _dn = 0;
                /* a grown lane: only the notes listed for cct's section */
                const uint16_t *_dcand = nidx_for_x(&lane->nidx, dlc, cct,
                        inst->note_epoch + inst->note_epoch_t[t], lane->pfx_params.quantize, &_dn);
                const uint16_t _dlim = _dcand ? _dn : dlc->note_count;
                for (_dk = 0; _dk < _dlim; _dk++) {
                    ni2 = _dcand ? _dcand[_dk] : _dk;
                    note_t *n = &dlc->notes[ni2];
                    /* a suppressed note comes back at the wrap; an
                     * early pass past the wrap is already there */
                    if (!n->active || (n->suppress_until_wrap && !_g.crossed)) continue;
                    if (note_audio_reverse_cmp_tick(n, dlc, lane->pfx_params.quantize) != cct) continue;
                    if (!groove_pass_claims(inst, tr, &_g, (uint8_t)l, ni2)) continue;
                    /* v=34 trig conditions (Iter + Random) — per-note */
                    uint16_t _sidx = note_step(n->tick, dlc->cap, dlc->ticks_per_step);
                    if (!step_trig_pass(dlc, _sidx, _g.cycle, &dpx->rng)) continue;
                    uint8_t _gvel = groove_note(inst, tr, &_g, n->vel, &inst->swing_step_delay);
                    inst->groove_ahead = _g.ahead; inst->park_explicit = 1;
                    if ((n->pad[1] & (uint8_t)~FL_PAD_WAIT) == FL_PAD_OWN) {
                        /* a written-in copy's echo: from the lane's echo queue,
                         * as live — it does not cut the hit still sounding on
                         * the lane (drum_pfx_note_on would), and a Retrig there
                         * took it out of the copy already (fl_echo_drop); parked
                         * as a hit of the tick is (the groove: an early pass's
                         * the time still to its own tick) */
                        drum_echo_queue(inst, tr, dpx, dpx->sample_counter + inst->swing_step_delay, lane_note, n->vel, n->gate, n->pad[1] & FL_PAD_WAIT);
                        continue;
                    }
                    /* a note of this pitch still pending ends first. Live, two
                     * lanes on one note cut each other (as on main): any
                     * lane's, ended through THAT lane's effects, so its record
                     * closes and its note-off goes out. A written-in copy's
                     * note (pad[1]) ends only this lane's: the copy holds
                     * where each one ended. */
                    { int pp; for (pp = 0; pp < (int)tr->play_pending_count; pp++) {
                        const uint8_t pl = tr->play_pending[pp].lane_idx;
                        if (tr->play_pending[pp].pitch == lane_note && (!n->pad[1] || pl == (uint8_t)l)) {
                            if (pl < DRUM_LANES) drum_pfx_note_off(inst, tr, &tr->drum_lane_pfx[pl], lane_note);
                            else pfx_note_off(inst, tr, lane_note);
                            tr->play_pending[pp] = tr->play_pending[tr->play_pending_count - 1];
                            tr->play_pending_count--;
                            break;
                        }
                    }}
                    /* a written-in copy's note (FL_PAD_*): its gate is what it
                     * sounded, its Gate already in it; the lane's Gate is still
                     * its floor (drum_pfx_note_off) */
                    int eff_gate = (n->pad[1] & (FL_PAD_KEY | FL_PAD_OWN)) ? (int)n->gate : (int)compute_effective_gate_ticks(
                        dlc->ticks_per_step, n->gate,
                        lane->pfx_params.note_length_mode,
                        lane->pfx_params.gate_time);
                    if (eff_gate < 1) eff_gate = 1;
                    /* v=34 Ratchet: r evenly-spaced sub-hits tiling exactly one
                     * step (Elektron-style). Sub-interval = TPS / r, regardless
                     * of the step's Leng. Sub-hit 0 fires now (below); 1..r-1
                     * are scheduled. ratchet < 2 = no ratchet (single emit). */
                    uint8_t  _ratch    = dlc->step_ratchet[_sidx];
                    if (_ratch < 2) _ratch = 1;
                    uint16_t _sub_gate = (_ratch > 1)
                        ? (uint16_t)(dlc->ticks_per_step / _ratch)
                        : (uint16_t)eff_gate;
                    if (_sub_gate < 1) _sub_gate = 1;
                    pp_push(inst, tr, lane_note, lane_note, _sub_gate, (uint8_t)l);
                    inst->note_slane = n->pad[1];   /* (a written-in copy's note: the lane it played on) */
                    drum_pfx_note_on(inst, tr, dpx, lane_note, _gvel);
                    if (_ratch > 1) {
                        int _k;
                        for (_k = 1; _k < _ratch; _k++) {
                            if (tr->ratchet_pending_count >= 24) break;
                            int _ri = (int)tr->ratchet_pending_count++;
                            tr->ratchet_pending[_ri].pitch            = lane_note;
                            tr->ratchet_pending[_ri].vel              = _gvel;
                            tr->ratchet_pending[_ri].ticks_until_fire = (uint16_t)(_k * _sub_gate);
                            tr->ratchet_pending[_ri].gate             = _sub_gate;
                            tr->ratchet_pending[_ri].lane_idx         = (uint8_t)l;
                            tr->ratchet_pending[_ri].pre              = inst->rec_pre;
                            tr->ratchet_pending[_ri].wri              = (uint8_t)(n->pad[1] != 0);
                            tr->ratchet_pending[_ri].has_park = (uint8_t)(inst->groove.kind == GROOVE_TABLE);
                            tr->ratchet_pending[_ri].park     = inst->swing_step_delay;
                        }
                    }
                }
                inst->swing_step_delay = _g.saved; inst->park_explicit = _g.saved_x; inst->groove_ahead = 0;
                }
            }
        }
    } else {
        /* Melodic note-centric note-on: scan active clip's notes[]. */
        /* REMIX on a Slicer: the clip's notes remixed, rebuilt at each
         * bar line of the loop window (au_rmx_slicer_build) */
        const note_t *_notes = cl->notes;
        uint16_t _nn = cl->note_count;
        int _rmx = 0;
        if (tr->pad_mode == PAD_MODE_SLICER) {
            au_track_t *_at = &inst->au_trk[t];
            if (!tr->clip_playing) {
                if (_at->rmx_sclip != 0xFF) { _at->rmx_sclip = 0xFF; _at->rmx_slive = 0; }
            } else {
                uint32_t _tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
                uint32_t _rel = (uint32_t)((int)tr->current_step - (int)cl->loop_start) * _tps + tr->tick_in_step;
                if (_at->rmx_sclip != tr->active_clip || _rel % AU_RMX_BAR == 0)
                    au_rmx_slicer_build(inst, t, (int)tr->active_clip);
                if (_at->rmx_slive) { _notes = inst->rmx_sn[t]; _nn = _at->rmx_sn_n; _rmx = 1; }
            }
        }
        if (tr->clip_playing && !note_mute(inst, t)) {
            int _gp, _gn = groove_track_early_n(inst, tr);
            for (_gp = 0; _gp <= _gn; _gp++) {
            groove_pass_t _g;
            if (!groove_pass(inst, tr, cl, tr->current_step, tr->tick_in_step, _gp, &_g)) continue;
            uint32_t cct = _g.cct;
            uint16_t ni2, _k, _cn = 0;
            /* only the notes listed for cct's section (a long clip) */
            const uint16_t *_cand = _rmx ? NULL : nidx_for(inst, tr, cl, cct, &_cn);
            uint16_t _lim = _cand ? _cn : _nn;
            uint8_t _kstruck[16] = { 0 };          /* (the written-in keys struck this pass) */
            int _seen = 0;                         /* (notes on this tick so far: own_due) */
            for (_k = 0; _k < _lim; _k++) {
                ni2 = _cand ? _cand[_k] : _k;
                const note_t *n = &_notes[ni2];
                if (!n->active || (n->suppress_until_wrap && !_g.crossed)) continue;
                if (note_audio_reverse_cmp_tick(n, cl, tr->pfx.quantize) != cct) continue;
                if (!groove_pass_claims(inst, tr, &_g, 0xFF, ni2)) continue;
                if (tr->own_pending_count) own_due(tr, _seen);   /* (a copy's echo ending between its notes) */
                _seen++;
                /* v=34 trig conditions (Iter + Random) — per-note; a
                 * remixed note answers to the step it came from */
                uint32_t _stk = n->tick;
                if (_rmx) {
                    uint16_t _id = (uint16_t)(n->pad[0] | (n->pad[1] << 8));
                    if (_id < cl->note_count) _stk = cl->notes[_id].tick;
                }
                uint16_t _sidx = note_step(_stk, cl->cap, cl->ticks_per_step);
                if (!step_trig_pass(cl, _sidx, _g.cycle, &tr->pfx.rng)) continue;
                uint8_t _gvel = groove_note(inst, tr, &_g, n->vel, &inst->swing_step_delay);
                    inst->groove_ahead = _g.ahead; inst->park_explicit = 1;
                /* Transpose preview: emit the remapped pitch, but key the
                 * "kill the previous instance of this note" check on the RAW
                 * source pitch (stable across LUT changes) and turn off the
                 * note at its STORED emitted pitch. If we matched on emit_pitch
                 * instead, a LUT change mid-sweep would orphan the old pending
                 * (its mapped pitch no longer matches), accumulating un-killed
                 * pendings until play_pending overflows → stuck notes. With raw
                 * matching, each clip note kills its own prior instance on
                 * re-fire; held notes ring at their old pitch until they
                 * naturally re-trigger. When preview is off emit_pitch == raw,
                 * so normal playback is unchanged. */
                /* A written-in copy's note (Flatten, Combine) is struck as
                 * the note it was baked from was: keyed on that note's key
                 * (pad[1], FL_PAD_KEY), every copy that one strike made
                 * sounding together — so the same key struck again ends
                 * them, and a pitch another key sounds is not struck again,
                 * as live. The others of its strike on this tick go with
                 * it (skipped when their turn comes). */
                const uint8_t _pk = _rmx ? 0 : n->pad[1];
                if (_pk == FL_PAD_OFF || (_pk == FL_PAD_OWN && tr->pad_mode != PAD_MODE_SLICER)) {
                    /* a written-in copy's note of no strike (an echo's, an
                     * arpeggio's): out as the queue or the arpeggiator sent
                     * it (own_push); a stray off as its span sent it */
                    uint8_t _og[MAX_GEN_NOTES];
                    const int _osa = inst->scale_aware && (tr->pad_mode == PAD_MODE_MELODIC_SCALE || tr->pad_mode == PAD_MODE_CONDUCT);
                    if (pfx_build_gen_notes(inst, _osa, &tr->pfx, (int)n->pitch, (int)tr->transpose, _og) > 0) {
                        if (_pk == FL_PAD_OFF && (n->pad[0] & OWN_ONQ)) own_queue(tr, 0x80, _og[0], 0, ((n->pad[0] >> 5) & 3) + 1);
                        else if (_pk == FL_PAD_OFF) pfx_emit(&tr->pfx, (uint8_t)(0x80 | tr->channel), _og[0], 0);
                        else own_push(tr, _og[0], n->vel, n->gate, n->pad[0]);
                    }
                    continue;
                }
                uint8_t _np = n->pitch;
                /* a key / scale preview moves a keyed note as its commit
                 * will: the key, and each pitch it strikes */
                const int _xpv = inst->xpose_preview_active && !pad_mode_sampled(tr->pad_mode);
                if (_pk & FL_PAD_KEY) {
                    const uint8_t _key = _pk & 0x7F;
                    if ((_kstruck[_key >> 3] >> (_key & 7)) & 1u) continue;
                    _kstruck[_key >> 3] |= (uint8_t)(1u << (_key & 7));
                    inst->note_gen_n = 0;
                    for (int _q = 0; _q < _lim && inst->note_gen_n < MAX_GEN_NOTES; _q++) {
                        const note_t *_m = &_notes[_cand ? _cand[_q] : _q];
                        if (!_m->active || _m->pad[1] != _pk || note_audio_reverse_cmp_tick(_m, cl, tr->pfx.quantize) != cct) continue;
                        inst->note_gen[inst->note_gen_n++] = _xpv ? inst->xpose_lut[_m->pitch] : _m->pitch;
                    }
                    _np = _key;
                }
                uint8_t emit_pitch = _xpv ? inst->xpose_lut[_np] : _np;
                { int pp; for (pp = 0; pp < (int)tr->play_pending_count; pp++) {
                    if (tr->play_pending[pp].src_pitch == _np) {
                        pfx_note_off(inst, tr, tr->play_pending[pp].pitch);
                        tr->play_pending[pp] = tr->play_pending[tr->play_pending_count - 1];
                        tr->play_pending_count--;
                        break;
                    }
                }}
                int eff_gate = (int)compute_effective_gate_ticks(
                    cl->ticks_per_step, n->gate,
                    cl->pfx_params.note_length_mode,
                    tr->pfx.gate_time);
                if (eff_gate < 1) eff_gate = 1;
                /* v=34 Ratchet: r evenly-spaced sub-hits tiling exactly one
                 * step (Elektron-style). Sub-interval = TPS / r, regardless
                 * of the step's Leng. Sub-hit 0 fires now (below); 1..r-1
                 * scheduled. ratchet < 2 = no ratchet (single emit). */
                uint8_t  _ratch    = cl->step_ratchet[_sidx];
                if (_ratch < 2) _ratch = 1;
                uint16_t _sub_gate = (_ratch > 1)
                    ? (uint16_t)(cl->ticks_per_step / _ratch)
                    : (uint16_t)eff_gate;
                if (_sub_gate < 1) _sub_gate = 1;
                pp_push(inst, tr, emit_pitch, _np, _sub_gate, 0xFF);
                /* A Slicer's hit carries its step's own Dir / pitch,
                 * a remix's on top, and a remixed ROLL repeat's level —
                 * to the chop's next hit (au_track_t.nm_*) */
                uint8_t _xon = 0, _xrev = 0, _xvg = 100, _xst = 0, _xln = 0;
                int8_t  _xsemi = 0;
                if (tr->pad_mode == PAD_MODE_SLICER && emit_pitch >= AU_NOTE_BASE && emit_pitch - AU_NOTE_BASE < AU_MAX_SLICES) {
                    int _xs = (int)(int8_t)cl->step_xsemi[_sidx];
                    /* the step's Dir (AU_SDIR_*) and REMIX's flip, packed
                     * apart (AU_NM_*): the Dir overrides the slice's Revrs,
                     * the flip then turns the result (Josh, 2026-11-15) */
                    _xrev = (uint8_t)(cl->step_xrev[_sidx] <= AU_SDIR_REV ? cl->step_xrev[_sidx] : AU_SDIR_SLICE);
                    _xst = cl->step_xstart[_sidx]; _xln = cl->step_xlen[_sidx];
                    /* a written copy's note with a sound of its own (clip_t.xs) */
                    if (!_rmx && n->pad[0] && n->pad[0] <= cl->xs_n) {
                        const uint8_t *_xn = cl->xs[n->pad[0] - 1];
                        _xrev = _xn[0] <= AU_SDIR_REV ? _xn[0] : AU_SDIR_SLICE;
                        _xs = (int)(int8_t)_xn[1]; _xst = _xn[2]; _xln = _xn[3];
                        if (_xn[4]) _xvg = _xn[4];
                    }
                    if (_rmx) {
                        if (inst->rmx_sr[t][ni2]) _xrev ^= AU_NM_RMX;
                        _xs += inst->rmx_ss[t][ni2];
                        if (inst->rmx_sv[t][ni2]) _xvg = inst->rmx_sv[t][ni2];
                    }
                    _xsemi = (int8_t)(_xs < -48 ? -48 : _xs > 48 ? 48 : _xs);
                    _xon = 1;
                    {
                        au_track_t *_at = &inst->au_trk[t];
                        int _sl = emit_pitch - AU_NOTE_BASE;
                        _at->nm_on[_sl] = 1; _at->nm_rev[_sl] = _xrev; _at->nm_semi[_sl] = _xsemi;
                        _at->nm_start[_sl] = _xst; _at->nm_len[_sl] = _xln;
                        _at->nm_vg[_sl] = (float)_xvg / 100.0f;
                    }
                }
                inst->note_skey = (_pk & FL_PAD_KEY) ? 1 : 0;   /* (its key known: pfx_active_t.skey) */
                inst->note_own = _pk == FL_PAD_OWN;
                pfx_note_on(inst, tr, emit_pitch, _gvel);
                pfx_set_gate_override(inst, tr, emit_pitch,
                    pfx_ticks_to_smp(inst, tr, (uint32_t)_sub_gate));
                if (_ratch > 1) {
                    int _k;
                    for (_k = 1; _k < _ratch; _k++) {
                        if (tr->ratchet_pending_count >= 24) break;
                        int _ri = (int)tr->ratchet_pending_count++;
                        tr->ratchet_pending[_ri].pitch            = emit_pitch;
                        tr->ratchet_pending[_ri].vel              = _gvel;
                        tr->ratchet_pending[_ri].xon   = _xon;
                        tr->ratchet_pending[_ri].xrev  = _xrev;
                        tr->ratchet_pending[_ri].xsemi = _xsemi;
                        tr->ratchet_pending[_ri].xvg   = _xvg;
                        tr->ratchet_pending[_ri].xstart = _xst;
                        tr->ratchet_pending[_ri].xlen   = _xln;
                        tr->ratchet_pending[_ri].ticks_until_fire = (uint16_t)(_k * _sub_gate);
                        tr->ratchet_pending[_ri].gate             = _sub_gate;
                        tr->ratchet_pending[_ri].lane_idx         = 0xFF;
                        tr->ratchet_pending[_ri].pre              = inst->rec_pre;
                        tr->ratchet_pending[_ri].wri              = (uint8_t)(_pk != 0);
                            tr->ratchet_pending[_ri].has_park = (uint8_t)(inst->groove.kind == GROOVE_TABLE);
                            tr->ratchet_pending[_ri].park     = inst->swing_step_delay;
                    }
                }
            }
            inst->swing_step_delay = _g.saved; inst->park_explicit = _g.saved_x; inst->groove_ahead = 0;
            }
        }
    }

    /* Conductor offset is now driven from the Conductor's own
     * pfx_note_on / pfx_note_off (covers sequenced + live pad). This
     * per-tick safety only handles MUTE: a muted Conductor snaps to
     * zero immediately, even mid-gate (no note-off fires when muted).
     * Solo elsewhere never counts (effective_mute). */
    if (t == inst->conductor_track && tr->pad_mode == PAD_MODE_CONDUCT &&
            effective_mute(inst, t)) {
        conductor_clear_offset(inst);
        inst->conductor_held = 0;
    }

    /* Drum Repeat: fire held-rate-pad retriggers independent of sequencer. */
    drum_repeat_tick(inst, tr);
    drum_repeat2_tick(inst, tr);
    /* TRACK ARP + SEQ ARP: tarp fires first (live arp → pfx chain →
     * SEQ ARP held buffer), then SEQ ARP fires from combined buffer. */
    if (tr->own_pending_count) own_due(tr, -1);
    tarp_tick(inst, tr);
    arp_tick(inst, tr);

    /* Aftertouch automation playback. AFTER the notes, unlike the
     * parameter automation above: pressure belongs to a note that is
     * already sounding. */
    if (tr->clip_playing &&
        (tr->pad_mode != PAD_MODE_DRUM || tr->drum_clips[tr->active_clip])) {
        clip_t    *_acl = &tr->clips[tr->active_clip];
        uint32_t   _tps = _acl->ticks_per_step;
        uint32_t   _winlen = (uint32_t)_acl->length * _tps;
        uint32_t   _ct  = (tr->pad_mode == PAD_MODE_DRUM)
                          ? pa_drum_clip_tick(inst, tr, (int)tr->active_clip, &_tps, &_winlen)
                          : ((uint32_t)tr->current_step * _tps + tr->tick_in_step);

        /* Pad-pressure aftertouch automation playback (interpolated;
         * independent of the live AftTch toggle — recorded AT always
         * plays). Per-lane emit-on-change; cache reset on clip change. */
        {
            const at_auto_t *_at = at_r(tr, tr->active_clip);
            if (tr->at_last_clip != tr->active_clip) {
                at_auto_release(tr);   /* the old clip's pressure back to 0 */
                tr->at_last_clip = tr->active_clip;
            }
            uint8_t _ach = tr->channel & 0x0F;
            int _al;
            for (_al = 0; _al < AT_MAX_LANES; _al++) {
                uint8_t _ak = _at->pitch[_al];
                if (_ak == AT_LANE_FREE) continue;
                int _adef;
                int _av = at_auto_eval(_at, _al, _at->loop_len ? _ct % _at->loop_len : _ct, &_adef);
                if (!_adef) continue;
                if ((uint8_t)_av == tr->at_last_sent[_al]) continue;
                tr->at_last_sent[_al] = (uint8_t)_av;
                if (_ak == AT_LANE_CHAN)
                    pfx_send(&tr->pfx, (uint8_t)(0xD0 | _ach), (uint8_t)_av, 0);
                else
                    pfx_send(&tr->pfx, (uint8_t)(0xA0 | _ach), _ak, (uint8_t)_av);
            }
        }
    }
}

/* ...and its tick and step advance, after every track has played the tick. */
static void track_advance_tick(seq8_instance_t *inst, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[tr->active_clip]) {
        /* Drum: advance per-lane tick counters independently. */
        /* Lazy lanes: an unowned lane still advances its playhead
         * from the shared default geometry, but keeps no state of its
         * own — its pingpong direction never changes (Forward), and
         * its Iter count is the container's empty_loop_cycle, bumped
         * ONCE per tick pass however many unowned lanes wrap. */
        drum_clip_t *adc = tr->drum_clips[tr->active_clip];
        int l, empty_wrapped = 0;
        for (l = 0; l < DRUM_LANES; l++) {
            const clip_t *dlc = &dl_r(adc, l)->clip;
            drum_lane_t *dlc_w = dl_rt(adc, l);
            tr->drum_tick_in_step[l]++;
            if (tr->drum_tick_in_step[l] >= dlc->ticks_per_step) {
                tr->drum_tick_in_step[l] = 0;
                if (tr->clip_playing) {
                    uint16_t ns2; int8_t pp_new; uint8_t wrapped;
                    advance_clip_step(tr->drum_current_step[l],
                                      dlc->loop_start, dlc->length,
                                      dlc->playback_dir, dlc->playback_audio_reverse,
                                      dlc->pp_dir_state,
                                      &ns2, &pp_new, &wrapped);
                    if (dlc_w) {
                        clip_t *wc = &dlc_w->clip;
                        wc->pp_dir_state = pp_new;
                        if (wrapped) {
                            uint16_t ni2;
                            for (ni2 = 0; ni2 < wc->note_count; ni2++)
                                wc->notes[ni2].suppress_until_wrap = 0;
                            wc->loop_cycle++;   /* v=34 Iter counter */
                        }
                    } else if (wrapped) {
                        empty_wrapped = 1;
                    }
                    tr->drum_current_step[l] = ns2;
                }
            }
        }
        if (empty_wrapped) adc->empty_loop_cycle++;   /* v=34 Iter counter, unowned lanes */
    } else {
        clip_t *cl = &tr->clips[tr->active_clip];
        tr->tick_in_step++;
        if (tr->tick_in_step >= cl->ticks_per_step) {
            tr->tick_in_step = 0;
            if (tr->clip_playing) {
                uint16_t ns2; int8_t pp_new; uint8_t wrapped;
                advance_clip_step(tr->current_step,
                                  cl->loop_start, cl->length,
                                  cl->playback_dir, cl->playback_audio_reverse,
                                  cl->pp_dir_state,
                                  &ns2, &pp_new, &wrapped);
                cl->pp_dir_state = pp_new;
                if (wrapped) {
                    uint16_t ni2;
                    for (ni2 = 0; ni2 < cl->note_count; ni2++)
                        cl->notes[ni2].suppress_until_wrap = 0;
                    memset(tr->live_recorded_steps, 0, 32);
                    /* SEQ ARP retrigger=1: restart pattern on clip wrap. */
                    if (tr->pfx.arp.style != 0 && tr->pfx.arp.retrigger)
                        tr->pfx.arp.pending_retrigger = 1;
                    cl->loop_cycle++;   /* v=34 Iter counter */
                    /* One-shot (an Audio clip's): its length once per
                     * launch, then the clip stops (Josh, 2026-11-10) —
                     * on the grid; a Free one stops when its own pass
                     * ends (au_render) */
                    if (au_shot(inst, t, tr->active_clip)
                        && (!inst->au_store[t][tr->active_clip].freerun || au_org_on(&inst->au_store[t][tr->active_clip]))) {
                        if (au_shot_is_cut(inst, t, tr->active_clip)) inst->au_trk[t].shot_cut = 1;
                        else {
                            tr->clip_playing = 0;
                            silence_track_notes_v2(inst, tr);
                        }
                    }
                }
                tr->current_step = ns2;
            }
        }
        /* (a song region's copy of a Shot is as long as the region: it stops
         * where its source did, inside it) */
        if (tr->clip_playing && !inst->au_trk[t].shot_cut && au_shot(inst, t, tr->active_clip) && au_org_on(&inst->au_store[t][tr->active_clip])
            && au_shot_over(inst, t, tr->active_clip, (uint32_t)(tr->current_step - cl->loop_start) * cl->ticks_per_step + tr->tick_in_step)) {
            tr->clip_playing = 0;
            silence_track_notes_v2(inst, tr);
        }
        tr->current_clip_tick = playback_audible_cct(cl, tr->current_step, tr->tick_in_step);
    }
}

static void render_block_body(void *instance, int16_t *out_lr, int frames) {
    seq8_instance_t *inst = (seq8_instance_t *)instance;
    if (!inst) return;

    if (out_lr && frames > 0)
        memset(out_lr, 0, (size_t)frames * 2 * sizeof(int16_t));

    inst->block_count++;
    /* What the lead held for this block goes first, ahead of anything this
     * block plays (see LEAD_BLOCKS). */
    lead_drain(inst, 0, 0);
    inst->pa_host_writes = 0;          /* this block's direct parameter writes (pa_emit_chain) */
    if (frames > 0) inst->rui_frames += (uint64_t)frames;  /* device clock (remote UI) */
    if (inst->playing) inst->rui_play_ms = inst->rui_frames * 1000ULL / 44100ULL;
    resample_render_start(inst, frames);   /* arms / counts a scene resample's take */
    merge_stems_render_start(inst);        /* a merge's Audio tracks (seq8_merge_audio.c) */
    /* Stopped: there is no beat to wait for. */
    if (inst->aud.pending && !inst->playing) aud_apply(inst);

    /* Advance sample counters and fire queued events for all tracks. */
    int t;
    for (t = 0; t < NUM_TRACKS; t++) {
        int _l;
        inst->tracks[t].pfx.sample_counter += (uint64_t)frames;
        for (_l = 0; _l < DRUM_LANES; _l++)
            inst->tracks[t].drum_lane_pfx[_l].sample_counter += (uint64_t)frames;
    }

    /* Locks held back for a swung step, ahead of the notes parked with them. */
    pa_defer_fire(inst);
    for (t = 0; t < NUM_TRACKS; t++) {
        int _l;
        pfx_q_fire(&inst->tracks[t].pfx, inst->tracks[t].pfx.sample_counter);
        for (_l = 0; _l < DRUM_LANES; _l++)
            drum_pfx_q_fire(&inst->tracks[t].drum_lane_pfx[_l], inst->tracks[t].drum_lane_pfx[_l].sample_counter);
    }
    /* POST tracks: the notes due into their modules, and the closes left by
     * a stop / panic / switch-off / route change. */
    post_raw_service(inst);
    post_flush_service(inst);

    /* Clock-follow housekeeping: staleness, MovePlay inject drain, start timeout. */
    seq8_clock_follow_tick(inst, frames);
    /* Transport-stop automation releases, requested from either thread and
     * done here so the staging ring keeps its one producer. */
    pa_release_service(inst);

    /* The slots' transport follows db's own, and the host knows its tempo. */
    slot_tempo_declare(inst);
    move_info_publish(inst);
    slot_clock_edges(inst);

    /* Clock OUT transport edges (0xFA/0xFC). Emitted once per block from the
     * audio thread (single producer for the shim ext ring) on the db transport
     * edge — and on enable/disable of clock-out mid-play so external gear starts
     * /stops cleanly. Active only when free-running (clock_send_on && !follow);
     * while following, Move's own MIDI Clock Out owns external sync. The 0xF8
     * stream itself is emitted per-tick inside the loops below. */
    if (inst->clock_send_on && !inst->clock_follow_on) {
        uint8_t pl = inst->playing ? 1 : 0;
        if (!inst->clock_send_was_active) {
            if (pl) { clock_send_raw(inst, 0xFA); inst->clock_send_phase = 0; }
            inst->clock_send_was_playing = pl;
            inst->clock_send_was_active  = 1;
        } else if (pl != inst->clock_send_was_playing) {
            clock_send_raw(inst, pl ? 0xFA : 0xFC);
            if (pl) inst->clock_send_phase = 0;  /* align 0xF8 phase to the downbeat */
            inst->clock_send_was_playing = pl;
        }
    } else if (inst->clock_send_was_active) {
        /* Clock-out just disabled (or follow turned on): stop external gear. */
        if (inst->clock_send_was_playing) clock_send_raw(inst, 0xFC);
        inst->clock_send_was_active  = 0;
        inst->clock_send_was_playing = 0;
    }

    /* DSP-side count-in: tick down using same accumulator; fire transport+rec when done */
    if (inst->count_in_ticks > 0) {
        if (inst->tick_threshold > 0 || inst->clock_follow_on) {
            seq8_clock_advance(inst);
            /* count_in_ticks checked first so the guard short-circuits before
             * seq8_tick_due consumes a tick (matters in follow mode: a consumed
             * ext tick at the count-in→play edge would shift bar-1 phase). */
            while (inst->count_in_ticks > 0 && seq8_tick_due(inst)) {
                if (inst->metro_on >= 1) {
                    int old_q = (int)(inst->count_in_ticks / PPQN);
                    inst->count_in_ticks--;
                    if (inst->count_in_ticks > 0) {
                        int new_q = (int)(inst->count_in_ticks / PPQN);
                        if (new_q != old_q) { inst->metro_beat_count++; metro_click_start(inst); }
                    }
                } else {
                    inst->count_in_ticks--;
                }
                /* TARP + drum repeats: input-side engines tick during count-in
                 * so live presses are audible through the click. Looper and
                 * SEQ ARP stay dormant (playback-side; no clip playback during
                 * count-in). */
                { int _tt, _oi;
                  for (_oi = 0; _oi < NUM_TRACKS; _oi++) {   /* A1-order-countin */
                      _tt = track_play_order(inst, _oi);
                      tarp_tick(inst, &inst->tracks[_tt]);
                      drum_repeat_tick(inst, &inst->tracks[_tt]);
                      drum_repeat2_tick(inst, &inst->tracks[_tt]);
                  }
                }
                inst->arp_master_tick++;
                clock_send_f8_tick(inst);  /* keep external clock running through the count-in */
            }
            if (inst->count_in_ticks == 0) {
                inst->tick_accum          = 0;
                inst->master_tick_in_step = 0;
                inst->global_tick         = 0;
                inst->arp_master_tick     = 0;
                reset_all_loop_cycles(inst);
                for (t = 0; t < NUM_TRACKS; t++) inst->tracks[t].rec_origin = 0;
                for (t = 0; t < NUM_TRACKS; t++) {
                    seq8_track_t *_tr = &inst->tracks[t];
                    /* Start each track inside its window: melodic at the active
                     * clip's loop_start, drum per-lane at each lane's loop_start.
                     * Backward / PPBwd directions start at the last step instead. */
                    {
                        clip_t *_mcl = &_tr->clips[_tr->active_clip];
                        _tr->current_step = initial_clip_step(_mcl->loop_start, _mcl->length, _mcl->playback_dir);
                        _mcl->pp_dir_state = initial_pp_dir(_mcl->playback_dir);
                        /* Per-lane drum init too (this loop runs for all tracks,
                         * not just the active-pad-mode one). */
                        if (_tr->drum_clips[_tr->active_clip]) {
                        int _li;
                        for (_li = 0; _li < DRUM_LANES; _li++) {
                            const clip_t *_dlc = &dl_r(_tr->drum_clips[_tr->active_clip], _li)->clip;
                            drum_lane_t *_dlc_w = dl_rt(_tr->drum_clips[_tr->active_clip], _li);
                            _tr->drum_current_step[_li] = initial_clip_step(_dlc->loop_start, _dlc->length, _dlc->playback_dir);
                            if (_dlc_w) _dlc_w->clip.pp_dir_state = initial_pp_dir(_dlc->playback_dir);   /* unowned: already +1 */
                            _tr->drum_tick_in_step[_li] = 0;
                        }
                        }
                    }
                    _tr->tick_in_step       = 0;
                    _tr->note_active        = 0;
                    /* ⚠ Release the TRACK ARP's sounding note HERE, before the
                     * sample clock resets: the reset below cleared
                     * sounding_active with no note-off, so a chord held
                     * through the count-in left that note stuck (its pitch
                     * refcount never fell back, so the arp's later hits on it
                     * were dropped too) (2026-10-04 review). Before the clock
                     * reset so any delay-echo offs it schedules are re-pegged
                     * with the rest of the queue just below. */
                    if (_tr->tarp_on)
                        tarp_end_all(inst, _tr);   /* the current note and any tail */
                    post_raw_rebase(_tr, _tr->pfx.sample_counter);
                    _tr->pfx.sample_counter = 0;
                    /* Prime current_clip_tick to match the direction-aware
                     * current_step set above — so the first post-fire
                     * tarp_fire_step (which reads current_clip_tick *before*
                     * the per-track tick advance recomputes it) sees a value
                     * consistent with the visual playhead position. For
                     * Backward / PPBwd this is (loop_start + length - 1) * tps
                     * rather than loop_start * tps. */
                    _tr->current_clip_tick  = (uint32_t)_tr->current_step
                                              * _tr->clips[_tr->active_clip].ticks_per_step;
                    /* Reschedule any pfx events the count-in TARP queued to fire
                     * immediately on next pfx_q_fire. Their original fire_at was
                     * pegged to count-in's high sample_counter, which we just
                     * zeroed — without this they'd never fire (or fire seconds
                     * later when sample_counter catches up), stranding the
                     * queued note-offs and leaving stuck voices on Move/Schwung. */
                    {
                        play_fx_t *_fx = &_tr->pfx;
                        int _ei;
                        for (_ei = 0; _ei < _fx->event_count; _ei++)
                            _fx->events[_ei].fire_at = 0;
                    }
                    /* TARP runtime reset: re-anchor pattern position to step 0 of
                     * the new arp_master_tick. master_anchor was set during the
                     * count-in TARP ticks and would underflow `master_pos =
                     * arp_master_tick - master_anchor` after the reset above. */
                    if (_tr->tarp_on) {
                        arp_engine_t *_a = &_tr->tarp;
                        _a->sounding_active     = 0;
                        _a->sounding_pitch      = 0;
                        _a->gate_remaining      = 0;
                        _a->tail_active         = 0;
                        _a->tail_remaining      = 0;
                        _a->ticks_until_next    = 0;
                        _a->master_anchor       = 0;
                        _a->pending_first_note  = (_a->held_count > 0) ? 1 : 0;
                    }
                    /* Drum repeat fire reset — re-anchor phase to the new
                     * arp_master_tick=0. Pending bits clear because Repeat
                     * Sync will re-evaluate (arp_master_tick=0 is always on
                     * the rate grid). Drain play_pending[] entries queued
                     * by count-in repeats so note-offs land on the first
                     * audio buffer post-fire instead of being stranded. */
                    if (_tr->drum_repeat_active) {
                        _tr->drum_repeat_phase   = 0;
                        _tr->drum_repeat_step    = 0;
                        _tr->drum_repeat_pending = 0;
                    }
                    if (_tr->drum_repeat2_active | _tr->drum_repeat2_pending) {
                        int _l2;
                        for (_l2 = 0; _l2 < DRUM_LANES; _l2++) {
                            uint32_t _bit = 1u << (unsigned)_l2;
                            if (_tr->drum_repeat2_pending & _bit) {
                                _tr->drum_repeat2_active |= _bit;
                                _tr->drum_repeat2_pending &= ~_bit;
                            }
                            if (_tr->drum_repeat2_active & _bit) {
                                _tr->drum_repeat2_phase[_l2] = 0;
                                _tr->drum_repeat2_step[_l2]  = 0;
                            }
                        }
                    }
                    /* Drain play_pending[] note-offs so they fire on the first
                     * post-count-in tick rather than waiting for their original
                     * gate countdown (those tick at count-in's high sample_counter,
                     * which has been zeroed by the reset above). */
                    {
                        int _pp;
                        for (_pp = 0; _pp < (int)_tr->play_pending_count; _pp++)
                            _tr->play_pending[_pp].ticks_remaining = 0;
                    }
                    /* Drop stale ratchet sub-hits alongside the other queued-
                     * engine drains — matches silence_track_notes_v2, which
                     * clears them for the same "don't ghost-fire after a
                     * position reset" reason (audit dsp-clock-1, defensive). */
                    _tr->ratchet_pending_count = 0;
                    if (_tr->drum_clips[_tr->active_clip]) {
                        int _dl;
                        for (_dl = 0; _dl < DRUM_LANES; _dl++) {
                            const clip_t *_dlc = &dl_r(_tr->drum_clips[_tr->active_clip], _dl)->clip;
                            drum_lane_t *_dlc_w = dl_rt(_tr->drum_clips[_tr->active_clip], _dl);
                            _tr->drum_current_step[_dl] = initial_clip_step(_dlc->loop_start, _dlc->length, _dlc->playback_dir);
                            if (_dlc_w) _dlc_w->clip.pp_dir_state = initial_pp_dir(_dlc->playback_dir);   /* unowned: already +1 */
                        }
                    }
                    memset(_tr->drum_tick_in_step, 0, sizeof(_tr->drum_tick_in_step));
                    if (inst->tracks[t].will_relaunch) {
                        inst->tracks[t].clip_playing      = 1;
                        inst->tracks[t].will_relaunch     = 0;
                        inst->tracks[t].pending_page_stop = 0;
                    }
                }
                inst->playing = 1;
                PA_LANE_CLOCK_RESET_ALL(inst);
                const int _song_took = song_count_in_done(inst);   /* the region clip editor: its region, looping */
                if (inst->count_in_merge) {
                    /* Live Merge count-in: do NOT arm recording. The will_relaunch
                     * clips launched in the loop above are now playing; merge_state
                     * stays ARMED so the main sequencer's ARMED→CAPTURING check
                     * (below, at master_tick_in_step==0) begins capture at bar 1. */
                    inst->count_in_merge = 0;
                } else if (_song_took == 2) {
                    /* a recording from Session into the song: no track
                     * arms; the song started with the transport */
                } else {
                    /* an Audio track's take records sound, not notes (seq8_audio_rec.c):
                     * its clip starts, its take with it */
                    if (!(inst->tracks[inst->count_in_track].pad_mode == PAD_MODE_AUDIO
                          && inst->ar_state == AR_ARMED && inst->ar_track == inst->count_in_track))
                        inst->tracks[inst->count_in_track].recording   = 1;
                    memset(inst->tracks[inst->count_in_track].drum_last_rec_step, 0xFF,
                           sizeof(inst->tracks[inst->count_in_track].drum_last_rec_step));
                    inst->tracks[inst->count_in_track].clip_playing = 1;
                    PA_LANE_CLOCK_RESET(&inst->tracks[inst->count_in_track]);
                    if (!_song_took)   /* (the song's placement sent it) */
                        clip_send_program(&inst->tracks[inst->count_in_track], &inst->tracks[inst->count_in_track].clips[inst->tracks[inst->count_in_track].active_clip]);
                }
            }
        }
        goto mix_click; /* skip main sequencer but still mix any pending click audio */
    }

    if (inst->tick_threshold == 0 && !inst->clock_follow_on) return;

    /* When stopped: free-running clock for SEQ ARP only, so live input
     * arpeggiates even with transport off. arp_master_tick advances; no
     * sequencer work runs. Uses the stopped-state seam: in follow mode it locks
     * to Move's queued ext ticks while Move is running, but falls back to db's
     * internal tick_delta (Move's captured tempo) when Move is stopped, so live
     * arp/delay/repeat keep running instead of freezing. */
    if (!inst->playing) {
        seq8_stopped_advance(inst);
        while (seq8_stopped_tick_due(inst)) {
            /* Free-running swing parity: derive step parity from arp_master_tick
             * so ARP IN, SEQ ARP, and drum Rpt1/Rpt2 pick up swing even with
             * transport off. Mirrors the playing-block computation below. */
            if ((inst->arp_master_tick % groove_slot_ticks(&inst->groove)) == 0)
                groove_recompute_step_delay(inst, (uint64_t)inst->arp_master_tick);
            looper_tick(inst);
            for (int _oi = 0; _oi < NUM_TRACKS; _oi++) {   /* A1-order-stopped */
                t = track_play_order(inst, _oi);
                seq8_track_t *tr_s = &inst->tracks[t];
                /* Gate countdown: needed for repeat note-offs while stopped */
                { int pp;
                  for (pp = 0; pp < (int)tr_s->play_pending_count; ) {
                      if (tr_s->play_pending[pp].ticks_remaining > 0)
                          tr_s->play_pending[pp].ticks_remaining--;
                      if (tr_s->play_pending[pp].ticks_remaining == 0) {
                          if (tr_s->pad_mode == PAD_MODE_DRUM && tr_s->play_pending[pp].lane_idx != 0xFF)
                              drum_pfx_note_off(inst, tr_s, &tr_s->drum_lane_pfx[tr_s->play_pending[pp].lane_idx], tr_s->play_pending[pp].pitch);
                          else
                              pfx_note_off(inst, tr_s, tr_s->play_pending[pp].pitch);
                          tr_s->play_pending[pp] = tr_s->play_pending[tr_s->play_pending_count - 1];
                          tr_s->play_pending_count--;
                      } else pp++;
                  }
                }
                if (tr_s->carry_count) song_carry_tick(inst, tr_s);
                drum_repeat_tick(inst, tr_s);
                drum_repeat2_tick(inst, tr_s);
                tarp_tick(inst, tr_s);
                arp_tick(inst, tr_s);
            }
            inst->arp_master_tick++;
            clock_send_f8_tick(inst);  /* continuous 24-PPQN clock out while stopped (free-run master) */
        }
        return;
    }

    seq8_clock_advance(inst);
    while (seq8_tick_due(inst)) {
        inst->in_tick = 1;
        /* Where in this block the tick fell, so an Audio slice it plays
         * starts on its frame rather than the block's (au_slice_on). */
        inst->au_tick_off = seq8_tick_frame(inst, frames);
        inst->au_last_tick_off = inst->au_tick_off;

        /* Scene resample: start / end-of-pass decisions see the tick before
         * any track plays it. */
        resample_tick(inst);

        /* Looper: tick state machine + emit captured events for current pos.
         * Runs before track logic so arp_emit captures land at the same
         * pos that looper_tick just established. */
        looper_tick(inst);

        /* The song, before any track plays this step: a section change is a
         * launch on this tick. Its end stops the transport here. */
        if (song_ticks(inst) && inst->master_tick_in_step == 0) {
            song_tick(inst);
            if (!inst->playing) break;
        }
        /* a song copy's Shot that its region's end cut, its region not left:
         * it has been heard (au_shot_is_cut) */
        for (t = 0; t < NUM_TRACKS; t++) {
            if (!inst->au_trk[t].shot_cut) continue;
            inst->au_trk[t].shot_cut = 0;
            inst->tracks[t].clip_playing = 0;
            silence_track_notes_v2(inst, &inst->tracks[t]);
        }
        ar_tick(inst);   /* an input take starts / ends on this tick's frame (seq8_audio_rec.c) */

        /* Swing: recompute step delay at each 1/16 boundary. Even steps get a
         * sample-domain delay applied in pfx_send; odd steps get no delay. */
        if (inst->tick_delta > 0) {
            uint64_t mt = (uint64_t)inst->global_tick * (uint64_t)TICKS_PER_STEP
                          + (uint64_t)inst->master_tick_in_step;
            if (mt % groove_slot_ticks(&inst->groove) == 0)
                groove_recompute_step_delay(inst, mt);
        }
        groove_scan_early(inst);

        /* Merge: ARMED → CAPTURING at first step boundary; STOPPING → finalize at
         * next 16-step page boundary so the captured clip is an exact page length. */
        if (inst->merge_state == MERGE_STATE_ARMED && inst->master_tick_in_step == 0) {
            int _mt;
            inst->merge_state     = MERGE_STATE_CAPTURING;
            inst->merge_start_abs = inst->global_tick * TICKS_PER_STEP;
            for (_mt = 0; _mt < NUM_TRACKS; _mt++) inst->merge_pending_count[_mt] = 0;
            if (inst->print_state == 1) inst->print_state = 2;
            merge_stems_first_tick(inst);
        }
        /* PRINT: the take ends itself after its laps, to the tick. */
        if (inst->print_state == 2 && inst->merge_state == MERGE_STATE_CAPTURING) {
            uint32_t _abs = inst->global_tick * TICKS_PER_STEP + inst->master_tick_in_step;
            /* the transport stops; its bake job writes the take (seq8_print_live.c) */
            if (_abs >= inst->merge_start_abs + inst->print_end) lp_finish(inst);
        }
        if (inst->merge_state == MERGE_STATE_STOPPING && inst->master_tick_in_step == 0
                && inst->global_tick % 16 == 0) {
            merge_finalize(inst);
        }

        /* Metro beat: mode 2 (On) = while recording; mode 3 (Rec+Ply) = always */
        if (inst->metro_on >= 2 && inst->master_tick_in_step == 0 && inst->global_tick % 4 == 0) {
            if (inst->metro_on == 3) {
                inst->metro_beat_count++;
                metro_click_start(inst);
            } else {
                int _tt;
                for (_tt = 0; _tt < NUM_TRACKS; _tt++)
                    if (inst->tracks[_tt].recording) {
                        inst->metro_beat_count++;
                        metro_click_start(inst);
                        break;
                    }
            }
        }

        for (int _oi = 0; _oi < NUM_TRACKS; _oi++)   /* A1-order */
            track_play_tick(inst, track_play_order(inst, _oi));
        /* a recording from Session: what each track plays this step */
        if (inst->master_tick_in_step == 0) song_sq_step(inst);

        /* Conductor "Now": retrigger sounding responder notes at the new pitch
         * when the offset changed. Runs once here, AFTER the note-processing
         * loop above has settled the conductor offset for this tick (the
         * conductor's pfx_note_on sets it, pfx_note_off / per-tick mute-clear
         * clear it). ~1-tick lag is fine. */
        conductor_apply_now_retrigger(inst);

        /* Per-track tick advance and step advance */
        for (t = 0; t < NUM_TRACKS; t++) track_advance_tick(inst, t);
        /* Master tick advance: drives global_tick and launch-quant boundary */
        inst->master_tick_in_step++;
        if (inst->master_tick_in_step >= TICKS_PER_STEP) {
            inst->master_tick_in_step = 0;
            inst->global_tick++;
            /* A phrase preview swaps on the beat (phrase library). */
            if (inst->aud.pending && inst->global_tick % 4 == 0) aud_apply(inst);
        }
        inst->arp_master_tick++;
        clock_send_f8_tick(inst);  /* continuous 24-PPQN clock out while playing (free-run master) */
        slot_clock_f8_tick(inst);  /* ...and the slots' clock, only while playing */
    }
    inst->in_tick = 0;
    inst->au_tick_off = 0;         /* a pad played between ticks starts at once */

mix_click:
    /* Mix metro click into output */
    /* ...never into a scene resample: the click is mixed before Master FX,
     * so it cannot be taken back out of the file. A beat that falls in a take
     * is DROPPED, not held — held, it played the moment the take ended, and
     * the take ends on a bar line. Silent until the UI has read the outcome. */
    if (inst->resample_state != RS_IDLE) inst->metro_click_pos = UINT32_MAX;
    if (out_lr && frames > 0 && inst->metro_wav_data
            && inst->metro_click_pos != UINT32_MAX && inst->metro_vol > 0) {
        float gain = inst->metro_vol / 100.0f;
        int _ci = 0;
        if (inst->metro_wait) {              /* the lead's wait first (metro_click_start) */
            uint32_t w = inst->metro_wait < (uint32_t)frames ? inst->metro_wait : (uint32_t)frames;
            inst->metro_wait -= w;
            _ci = (int)w;
        }
        for (; _ci < frames && inst->metro_click_pos < inst->metro_wav_frames; _ci++) {
            float s = (float)inst->metro_wav_data[inst->metro_click_pos] / 32768.0f * gain;
            int32_t v = (int32_t)(s * 32767.0f);
            if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
            out_lr[_ci * 2]     += (int16_t)v;
            out_lr[_ci * 2 + 1] += (int16_t)v;
            inst->metro_click_pos++;
        }
        if (inst->metro_click_pos >= inst->metro_wav_frames)
            inst->metro_click_pos = UINT32_MAX;
    }
}

/* The block, then the grid check: a launch, the bar-line switch or a stop that
 * happens INSIDE the block is seen in the same block (the body has several
 * early returns, so the check sits outside it). */
static void render_block(void *instance, int16_t *out_lr, int frames) {
    if (instance) CLIP_VERIFY((seq8_instance_t *)instance, "render");
    render_block_body(instance, out_lr, frames);
    if (instance) CLIP_VERIFY((seq8_instance_t *)instance, "render end");
    if (instance) {
        rui_live_check((seq8_instance_t *)instance);
        amute_apply((seq8_instance_t *)instance);
    }
}
