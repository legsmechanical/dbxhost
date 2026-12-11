/* seq8_drum.c — drum per-lane play-effects engine (monophonic; no harmony/arp).
 * Contents: drum_pfx_emit, drum_pfx_q_insert, drum_pfx_send, drum_pfx_q_fire,
 * drum_pfx_spc, drum_pfx_gate_smp, drum_pfx_sched_delay_ons/offs,
 * drum_pfx_note_on/off/off_imm, drum_lane_note_off_imm. #include'd into
 * seq8.c's single TU at the original position; never compiled standalone.
 * NOTE: drum_pad_event is NOT here — it lives near on_midi in core; relocating
 * it would reorder the TU (it depends on later definitions). */
/* ------------------------------------------------------------------ */
/* Drum per-lane play effects (monophonic, no harmony/arp)             */
/* ------------------------------------------------------------------ */

static void drum_pfx_emit_now(drum_pfx_t *px, uint8_t status, uint8_t d1, uint8_t d2);

static void drum_pfx_emit(drum_pfx_t *px, uint8_t status, uint8_t d1, uint8_t d2) {
    if (!g_host) return;
    /* Conductor track emits NO MIDI. The drum playback path (drum_pfx_send →
     * swing-defer queue → drum_pfx_q_fire → drum_pfx_send → here) bypasses
     * pfx_emit and calls the host MIDI routes directly, so the Conductor guard
     * must be mirrored here. Drop at emit only — drum step-advance/playhead in
     * the render path is untouched, exactly like the melodic pfx_emit guard. */
    if (g_inst && px->track_idx < NUM_TRACKS &&
            g_inst->tracks[px->track_idx].pad_mode == PAD_MODE_CONDUCT)
        return;
    if (g_inst && px->track_idx < NUM_TRACKS &&
            lead_hold(px->route, px->slot, px->midi_to, px->track_idx, LEAD_DRUM,
                      (int)(px - g_inst->tracks[px->track_idx].drum_lane_pfx), status, d1, d2))
        return;
    drum_pfx_emit_now(px, status, d1, d2);
}

/* What drum_pfx_emit sends, when it goes: at once, or out of the lead's hold. */
static void drum_pfx_emit_now(drum_pfx_t *px, uint8_t status, uint8_t d1, uint8_t d2) {
    /* Same destination resolution as pfx_emit — a drum lane follows
     * `MIDI to Track N` exactly as a melodic track does. */
    {
    midi_dest_t dst = midi_dest_resolve(px->route, px->slot, px->midi_to);
    if (!dst.emit) return;
    if (dst.channel != MIDI_DEST_KEEP_CH)
        status = (uint8_t)((status & 0xF0) | dst.channel);
    post_out_count(px->track_idx, &dst, status, d1, d2);
    if (via_slot_divert(px->track_idx, &dst, status, d1, d2)) return;
    if (dst.route == ROUTE_MOVE) {
        if (!g_host->midi_inject_to_move) return;
        uint8_t pkt[4] = { (uint8_t)(0x20 | (status >> 4)), status, d1, d2 };
        g_host->midi_inject_to_move(pkt, 4);
        return;
    }
    if (dst.route == ROUTE_EXTERNAL) {
        /* See pfx_emit ROUTE_EXTERNAL branch. Cable-2 nibble for USB-A out. */
        if (g_host->midi_send_external) {
            const uint8_t pkt[4] = { (uint8_t)(0x20 | ((status >> 4) & 0x0F)), status, d1, d2 };
            g_host->midi_send_external(pkt, 4);
        }
        return;
    }
    {
        const uint8_t msg[4] = { (uint8_t)(status >> 4), status, d1, d2 };
        if (g_host->midi_send_internal_slot)
            g_host->midi_send_internal_slot((int)dst.slot, msg, 4);
    }
    }
}

static void drum_pfx_send(drum_pfx_t *px, uint8_t status, uint8_t d1, uint8_t d2);
static void drum_pfx_q_insert(drum_pfx_t *px, uint64_t fire_at,
                              uint8_t s, uint8_t d1, uint8_t d2, uint8_t flags) {
    if (px->event_count >= DRUM_PFX_MAX_EVENTS) {
        /* see pfx_q_insert: an echo gives up its place for the lane's own */
        if (pfx_ev_echo_on(s, d2, flags) || pfx_ev_echo_off(s, d2, flags)) return;
        pfx_active_t *rec[1] = { &px->active_note };
        if (!pfx_q_evict_echo(px->events, &px->event_count, rec, px->active_note.active ? 1 : 0)) {
            if (flags & PFX_EV_BYPASS_SWING) { drum_pfx_emit(px, s, d1, d2); return; }
            const uint8_t drain = g_inst ? g_inst->in_queue_drain : 0;
            if (g_inst) g_inst->in_queue_drain = 1;
            drum_pfx_send(px, s, d1, d2);
            if (g_inst) g_inst->in_queue_drain = drain;
            return;
        }
    }
    int lo = 0, hi = px->event_count;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (px->events[mid].fire_at <= fire_at) lo = mid + 1;
        else hi = mid;
    }
    if (lo < px->event_count)
        memmove(&px->events[lo + 1], &px->events[lo],
                (size_t)(px->event_count - lo) * sizeof(pfx_event_t));
    px->events[lo].fire_at = fire_at;
    px->events[lo].msg[0]  = s;
    px->events[lo].msg[1]  = d1;
    px->events[lo].msg[2]  = d2;
    px->events[lo].flags   = flags;
    px->event_count++;
}

static void drum_pfx_send(drum_pfx_t *px, uint8_t status, uint8_t d1, uint8_t d2) {
    /* Global MIDI Looper hook */
    if (g_inst && px->looper_on && !g_inst->looper_emitting) {
        uint8_t st = status & 0xF0;
        if (g_inst->looper_state == LOOPER_STATE_CAPTURING &&
                (st == 0x90 || st == 0x80) &&
                g_inst->looper_event_count < LOOPER_MAX_EVENTS) {
            /* Sorted in, at the tick it was HEARD: a live pad hit steps back by
             * the output lead, as a melodic note does (it kept the raw
             * position, so a looped drum pad replayed ~3 blocks late). */
            int ei = looper_capture_store(g_inst, looper_heard_pos(g_inst), px->track_idx, status, d1, d2);   /* B7 */
            /* Apply perf mods to live emit so mods kick in immediately during
             * the first capture cycle. perf_apply skips pitch transforms for
             * drum tracks (gated on tr_idx pad_mode==DRUM); vel/gate/cycle
             * suppression mods still apply. Captured event stays raw. */
            if (g_inst->perf_mods_active && px->track_idx < NUM_TRACKS) {
                uint8_t raw_d1 = d1;
                if (st == 0x90 && d2 > 0) perf_end_overlap(g_inst, px->track_idx, raw_d1, status);
                g_inst->perf_current_event_idx = (uint16_t)ei;
                if (!perf_apply(g_inst, px->track_idx, status, &d1, &d2)) {
                    if (raw_d1 < 128)
                        g_inst->perf_emitted_pitch[px->track_idx][raw_d1] = 0xFF;
                    return; /* suppressed (sparse/halftime/staccato/legato/ramp) */
                }
                if (st == 0x90 && d2 > 0) {
                    looper_mark_active(g_inst, px->track_idx, raw_d1, d1);
                    /* Phantom: ghost note at pitch-12, vel/4, gate=cap/8.
                     * Match LOOPING playback path — emit via track's melodic pfx. */
                    if ((g_inst->perf_mods_active & PERF_MOD_PHANTOM) &&
                            g_inst->perf_staccato_count < 32) {
                        int gp = (int)d1 - 12;
                        if (gp >= 0) {
                            uint8_t gpb = (uint8_t)gp;
                            uint8_t gv  = d2 / 4 < 1 ? 1 : d2 / 4;
                            uint16_t cap = g_inst->looper_capture_ticks;
                            uint16_t gap = cap / 8 < 2 ? 2 : cap / 8;
                            uint16_t gfire = (uint16_t)((g_inst->looper_pos + gap) % cap);
                            play_fx_t *track_fx = &g_inst->tracks[px->track_idx].pfx;
                            g_inst->looper_emitting = 1;
                            pfx_send(track_fx, status, gpb, gv);
                            g_inst->looper_emitting = 0;
                            int si = (int)g_inst->perf_staccato_count++;
                            g_inst->perf_staccato_notes[si].raw_pitch     = 0xFF;
                            g_inst->perf_staccato_notes[si].emitted_pitch = gpb;
                            g_inst->perf_staccato_notes[si].track         = px->track_idx;
                            g_inst->perf_staccato_notes[si].fire_at       = gfire;
                        }
                    }
                } else {
                    looper_mark_active(g_inst, px->track_idx, raw_d1, 0xFF);
                }
            }
            /* fall through and emit normally */
        } else if (g_inst->looper_state == LOOPER_STATE_LOOPING) {
            return;
        }
    }
    /* Live Merge hook (drum-lane pfx): the same capture as melodic. */
    merge_capture(px->track_idx, status, d1, d2);
    /* Swing deferral. Mirrors pfx_send: applies in both transport states so
     * Rpt1/Rpt2 swing while stopped; live drum taps bypass via emit_bypass_swing.
     * Events re-entering from the drum drain skip swing — schedule-time swing
     * already baked their fire_at, so re-queueing would scramble pair order. */
    uint64_t _park = g_inst ? groove_park_now(g_inst, (int)px->track_idx) : 0;
    /* a table groove's note-off waits as long as its note-on did (pfx_send) */
    if (g_inst && g_inst->groove.kind == GROOVE_TABLE
            && !g_inst->emit_bypass_swing && !g_inst->in_queue_drain) {
        uint8_t _st = status & 0xF0;
        if (_st == 0x90 && d2 > 0) {
            px->on_park = (uint32_t)(_park > 0xFFFFFFFEull ? 0xFFFFFFFEull : _park) + 1u;
        } else if (_st == 0x80 || _st == 0x90) {
            if (px->on_park) { _park = (uint64_t)px->on_park - 1u; px->on_park = 0; }
        }
    }
    /* a note-off never overtakes its own parked note-on (see pfx_send) */
    if (g_inst && !g_inst->in_queue_drain) {
        uint8_t _st = status & 0xF0;
        if (_st == 0x80 || (_st == 0x90 && d2 == 0)) {
            uint64_t _at = 0, _own = px->sample_counter + (g_inst->emit_bypass_swing ? 0 : _park);
            int _i;
            for (_i = 0; _i < px->event_count; _i++)
                if ((px->events[_i].flags & PFX_EV_BYPASS_SWING)
                        && px->events[_i].msg[0] == (uint8_t)(0x90 | (status & 0x0F))
                        && px->events[_i].msg[1] == d1 && px->events[_i].msg[2] > 0
                        && px->events[_i].fire_at > _at)
                    _at = px->events[_i].fire_at;
            if (_at && _at >= _own) {
                drum_pfx_q_insert(px, _at, (uint8_t)(0x80 | (status & 0x0F)), d1, 0, PFX_EV_BYPASS_SWING);
                return;
            }
        }
    }
    if (g_inst && _park > 0
            && !g_inst->emit_bypass_swing
            && !g_inst->in_queue_drain) {
        uint8_t st = status & 0xF0;
        if (st == 0x90 || st == 0x80) {
            drum_pfx_q_insert(px, px->sample_counter + _park,
                              status, d1, d2, PFX_EV_BYPASS_SWING);
            return;
        }
    }
    drum_pfx_emit(px, status, d1, d2);
}

static void drum_pfx_q_fire(drum_pfx_t *px, uint64_t now) {
    if (g_inst) g_inst->in_queue_drain = 1;
    int f = 0;
    while (f < px->event_count && px->events[f].fire_at <= now) {
        if (px->events[f].flags & PFX_EV_BYPASS_SWING)
            drum_pfx_emit(px, px->events[f].msg[0], px->events[f].msg[1], px->events[f].msg[2]);
        else
            drum_pfx_send(px, px->events[f].msg[0], px->events[f].msg[1], px->events[f].msg[2]);
        f++;
    }
    if (f > 0) {
        px->event_count -= f;
        if (px->event_count > 0)
            memmove(&px->events[0], &px->events[f],
                    (size_t)px->event_count * sizeof(pfx_event_t));
    }
    if (g_inst) g_inst->in_queue_drain = 0;
}

static double drum_pfx_spc(seq8_instance_t *inst, drum_pfx_t *px) {
    double bpm = px->cached_bpm > 0 ? px->cached_bpm : (double)BPM_DEFAULT;
    return ((double)inst->sample_rate * 60.0) / (bpm * 480.0);
}

static uint64_t drum_pfx_gate_smp(seq8_instance_t *inst, drum_pfx_t *px);
/* The lane's Gate as it was when its sounding note struck (a song section's
 * edge loads the next clip's lane settings while the note rings on into it:
 * the note keeps its own clip's Gate). */
static uint64_t drum_pfx_an_gate(seq8_instance_t *inst, drum_pfx_t *px, const pfx_active_t *an) {
    return an->gate_override_smp ? an->gate_override_smp : drum_pfx_gate_smp(inst, px);
}
static uint64_t drum_pfx_gate_smp(seq8_instance_t *inst, drum_pfx_t *px) {
    double sp  = drum_pfx_spc(inst, px);
    double raw = (double)(GATE_TICKS * TICKS_TO_480PPQN) * sp;
    double g   = raw * (double)px->gate_time / 100.0;
    if (g < 1.0 && px->gate_time > 0) g = 1.0;
    return (uint64_t)(g + 0.5);
}

/* Schedule delay repeat note-ons. No pitch feedback — drums always replay the same pitch. */
static void drum_pfx_sched_delay_ons(drum_pfx_t *px, pfx_active_t *an,
                                     uint64_t base_time, double sp) {
    if (px->repeat_times == 0 || px->delay_level == 0) return;
    int dclk = CLOCK_VALUES[px->delay_time_idx];
    if (dclk == 0) return;

    int reps = clamp_i(px->repeat_times, 0, MAX_REPEATS);
    an->stored_repeat_count = reps;
    an->spc = sp;

    double cumul     = 0.0;
    double cur_delay = (double)dclk * sp;
    int    rep_vel   = (int)an->orig_velocity * px->delay_level / 127;

    uint8_t on_s = (uint8_t)(0x90 | an->channel);
    uint8_t note = an->gen_notes[0];

    int i;
    for (i = 0; i < reps; i++) {
        cumul += cur_delay;
        if ((uint64_t)(cumul + 0.5) > MAX_DELAY_SAMPLES) {
            an->stored_repeat_count = i;
            break;
        }
        if (i > 0) rep_vel += px->fb_velocity;
        rep_vel = clamp_i(rep_vel, 1, 127);
        an->reps[i].pitch_offset = 0;
        an->reps[i].velocity     = (uint8_t)rep_vel;
        if (px->fb_gate_time > 0)
            an->reps[i].gate_factor = -(double)GATE_FIXED_TICKS[px->fb_gate_time - 1]
                                      * (double)TICKS_TO_480PPQN * sp;
        else
            an->reps[i].gate_factor = 1.0;
        an->reps[i].cumul_delay = (uint64_t)(cumul + 0.5);
        {
            uint64_t ft = base_time + an->reps[i].cumul_delay;
            ft += swing_offset_for_fire_at(g_inst, (int)px->track_idx, px->sample_counter, ft);
            an->reps[i].fire_at = ft;
            /* a fixed echo Gate: the echo ends on its own, its off queued
             * with its on — both or neither (see pfx_sched_delay_ons) */
            if (an->reps[i].gate_factor < 0.0) {
                double rg = -an->reps[i].gate_factor;
                if (rg < 1.0) rg = 1.0;
                uint64_t off  = ft + (uint64_t)(rg + 0.5);   /* from its own swung on: never first */
                if (px->event_count + 2 <= DRUM_PFX_MAX_EVENTS) {
                    drum_pfx_q_insert(px, ft, on_s, note, (uint8_t)rep_vel, 0);
                    drum_pfx_q_insert(px, off, (uint8_t)(0x80 | an->channel), note, 0, 0);
                }
                an->reps[i].waits = 0;
            } else if (px->event_count + 2 <= DRUM_PFX_MAX_EVENTS) {
                /* its off waits for the hit's end: keep a slot free for it */
                drum_pfx_q_insert(px, ft, on_s, note, (uint8_t)rep_vel, PFX_EV_WAITS);
                an->reps[i].waits = 1;
            } else {
                an->reps[i].waits = 0;          /* neither: no echo, no off */
            }
        }
        cur_delay *= (1.0 + px->fb_clock / 100.0);
        if (cur_delay < 1.0) cur_delay = 1.0;
    }
}

static void drum_pfx_sched_delay_offs(drum_pfx_t *px, pfx_active_t *an,
                                      uint64_t base_time, uint64_t gate_smp) {
    uint8_t off_s = (uint8_t)(0x80 | an->channel);
    uint8_t note  = an->gen_notes[0];
    int i;
    for (i = 0; i < an->stored_repeat_count; i++) {
        if (an->reps[i].gate_factor < 0.0) continue;   /* a fixed Gate: queued with its note-on */
        double rg = (double)gate_smp * an->reps[i].gate_factor;
        if (rg < 1.0) rg = 1.0;
        uint64_t on_t = base_time + an->reps[i].cumul_delay;
        uint64_t off  = on_t + (uint64_t)(rg + 0.5);
        off += swing_offset_for_fire_at(g_inst, (int)px->track_idx, px->sample_counter,
                   (g_inst && g_inst->groove.kind == GROOVE_TABLE) ? on_t : off);
        /* never before its own on, as queued (see pfx_sched_delay_offs) */
        if (off <= an->reps[i].fire_at) off = an->reps[i].fire_at + (uint64_t)(rg + 0.5);
        if (!an->reps[i].waits) continue;              /* its on never went out */
        if (px->event_count >= DRUM_PFX_MAX_EVENTS) {
            /* no room for its off: drop its on if still queued, else end it
             * now (see pfx_sched_delay_offs) */
            int e, gone = 0;
            for (e = 0; e < px->event_count && !gone; e++) {
                pfx_event_t *ev = &px->events[e];
                if ((ev->flags & PFX_EV_WAITS) && (ev->msg[0] & 0xF0) == 0x90 && ev->msg[1] == note
                    && ev->fire_at == an->reps[i].fire_at) {
                    memmove(ev, ev + 1, (size_t)(px->event_count - e - 1) * sizeof *ev);
                    px->event_count--;
                    gone = 1;
                }
            }
            if (!gone) drum_pfx_send(px, off_s, note, 0);
            continue;
        }
        drum_pfx_q_insert(px, off, off_s, note, 0, 0);
    }
}

/* POST: a lane's note-off goes to the module, which has its note (0 = now).
 * Returns 1 if it did. A lane with nothing in the module is one sounding the
 * module's own output: the caller releases that as usual. */
static int drum_post_off(seq8_instance_t *inst, seq8_track_t *tr, drum_pfx_t *px, uint64_t gate) {
    if (!post_takes(inst, tr)) return 0;
    const int l = (int)(px - tr->drum_lane_pfx);
    if (l < 0 || l >= DRUM_LANES || !tr->post.lane_pitch[l]) return 0;
    const uint8_t p = (uint8_t)(tr->post.lane_pitch[l] - 1);
    tr->post.lane_pitch[l] = 0;
    post_raw_off(tr, p, gate ? (tr->post.gate[p] ? tr->post.gate[p] : gate) : 0);
    return 1;
}

/* A written-in copy's echo on lane px (FL_PAD_OWN, or its TAIL), out from
 * the lane's echo queue as a live echo goes — not struck on the lane, so the
 * hit still sounding there rings on: on at `at`, off its gate later; one
 * that waits (FL_PAD_WAIT: its hit is the lane's sounding one) ends no
 * earlier than that hit, its off queued at the hit's end as a live echo's is
 * (drum_pfx_sched_delay_offs). */
static void drum_echo_queue(seq8_instance_t *inst, seq8_track_t *tr, drum_pfx_t *px, uint64_t at,
                            uint8_t pitch, uint8_t vel, uint32_t gate_ticks, int wait) {
    const double spt = drum_pfx_spc(inst, px) * (double)TICKS_TO_480PPQN;
    const uint8_t p = (uint8_t)clamp_i((int)pitch + (int)tr->transpose, 0, 127);
    const uint64_t g = (uint64_t)((double)(gate_ticks ? gate_ticks : 1u) * spt + 0.5);
    if (px->event_count + 2 > DRUM_PFX_MAX_EVENTS) return;
    pfx_active_t *an = &px->active_note;
    if (wait && an->active && an->stored_repeat_count < MAX_REPEATS) {
        const uint64_t lg = drum_pfx_an_gate(inst, px, an);
        const int k = an->stored_repeat_count++;
        memset(&an->reps[k], 0, sizeof an->reps[k]);
        an->reps[k].cumul_delay = at > an->on_time ? at - an->on_time : 0;
        an->reps[k].gate_factor = lg ? (double)g / (double)lg : 1.0;
        an->reps[k].velocity = vel;
        an->reps[k].fire_at = at;
        an->reps[k].waits = 1;
        drum_pfx_q_insert(px, at, (uint8_t)(0x90 | tr->channel), p, vel ? vel : 1, PFX_EV_WAITS);
    } else {
        drum_pfx_q_insert(px, at, (uint8_t)(0x90 | tr->channel), p, vel ? vel : 1, 0);
        drum_pfx_q_insert(px, at + g, (uint8_t)(0x80 | tr->channel), p, 0, 0);
    }
    if (at <= px->sample_counter && !inst->in_queue_drain)
        drum_pfx_q_fire(px, px->sample_counter);   /* (due now: out on its own tick, as a hit is) */
}

static void drum_pfx_note_on(seq8_instance_t *inst, seq8_track_t *tr,
                             drum_pfx_t *px, uint8_t pitch, uint8_t vel) {
    /* The lane it is keyed on (pfx_active_t.skey): live, its own; a
     * written-in copy's note, the lane its regions played it on (its pad);
     * not known, a baked copy's note without one. Every note that lane still
     * has sounding ends here, as live (song_drum_lane_ends). */
    const uint8_t nsl = inst->note_slane;
    inst->note_slane = 0;
    const int lidx = (int)(px - tr->drum_lane_pfx);
    const uint16_t dsk = (nsl & FL_PAD_KEY) ? (uint16_t)(0x100 | (nsl & 0x7F)) : (nsl & FL_PAD_OWN) ? 0x200
                         : song_track_baked(inst, (int)(tr - inst->tracks)) ? 0 : (uint16_t)(0x100 | lidx);
    if (!inst->post_returning) {
        if (dsk & 0x100) song_drum_lane_ends(inst, tr, px, dsk, (uint8_t)clamp_i((int)pitch + (int)tr->transpose, 0, 127));
        if (tr->carry_count) {
            if (!dsk) song_carry_end_lane(inst, tr, (uint8_t)lidx);
            song_carry_end_note(inst, tr, pitch);      /* (a carried note whose lane is not known: by its note) */
        }
    }
    /* POST: the lane's note into the module first; what it makes comes back
     * to the lane whose note it is (post_handback). */
    if (post_takes(inst, tr)) {
        const int l = (int)(px - tr->drum_lane_pfx);
        if (l >= 0 && l < DRUM_LANES) {
            post_raw_on(inst, tr, pitch, vel);
            if (pitch < 128) tr->post.gate[pitch] = drum_pfx_gate_smp(inst, px);   /* the strike's Gate and tempo, as the lane's own record keeps them */
            tr->post.lane_pitch[l] = (uint8_t)(pitch + 1);
        }
        return;
    }
    uint8_t       ch  = tr->channel;
    uint64_t      now = px->sample_counter;
    pfx_active_t *an  = &px->active_note;

    /* Track transpose, on the drum path too — it is how you match an external
     * device whose drum map sits in a different note region. Applied HERE, at
     * the top, for the same reason the melodic path applies it early: the
     * transposed value is what lands in an->gen_notes[0], and every note-off
     * (immediate, queued, delay echo) replays that, so changing transpose while
     * a pad is held can never strand a note-off that matches nothing.
     *
     * ⚠ Lane LOOKUP is unaffected and must stay that way — drum_pfx_note_off_imm
     * finds a lane by its own untransposed note (tr->drum_lane_note). Only emission moves. */
    pitch = (uint8_t)clamp_i((int)pitch + (int)tr->transpose, 0, 127);

    int v = clamp_i((int)vel + px->velocity_offset, 1, 127);

    if (an->active) {
        drum_pfx_send(px, (uint8_t)(0x80 | an->channel), an->gen_notes[0], 0);
        /* ...and its echoes' offs, as a note-off would: the record is
         * overwritten below (see the melodic retrigger guard in pfx_note_on) */
        drum_pfx_sched_delay_offs(px, an, an->on_time, drum_pfx_an_gate(inst, px, an));
        an->active = 0;   /* ended: its echoes' offs are queued, not waiting on it */
    }

    /* Delay retrig (drum): drop in-flight echoes from prior hit, mirroring the
     * melodic path in pfx_note_on. */
    /* Swing-parked events stay, and the ring is compacted before the offs are
     * sent — see the melodic drain in pfx_note_on (a swung note-off was
     * re-queued into the ring this then zeroed). */
    if (px->delay_retrig && px->event_count > 0) {
        /* an echo not yet sounded goes silently, with its off; one sounding
         * is cut now (pfx_retrig_drop) — its off used to go for every queued
         * echo, and the one due at the hit's end then cut a later hit */
        /* the lane's one record has just ended above, its echoes' offs all
         * queued: no record to forget a waiting one in */
        uint8_t offs[DRUM_PFX_MAX_EVENTS][2];
        const int no = pfx_retrig_drop(px->events, &px->event_count, NULL, 0, offs);
        int qi;
        for (qi = 0; qi < no; qi++) if (offs[qi][1] != 0xFF) drum_pfx_send(px, offs[qi][0], offs[qi][1], 0);
    }

    /* an off of the lane's note still queued past where this hit sounds
     * comes forward, ahead of it (see pfx_note_on) */
    {
        const uint64_t sounds = now + ((inst->emit_bypass_swing || inst->in_queue_drain) ? 0 : groove_park_now(inst, (int)px->track_idx));
        pfx_offs_before(px->events, &px->event_count, ch, pitch, sounds);
        if (sounds <= now && !inst->in_queue_drain)
            drum_pfx_q_fire(px, now);   /* what is due goes out first (see pfx_note_on); never inside a drain */
    }
    memset(an, 0, sizeof(pfx_active_t));
    an->active        = 1;
    an->channel       = ch;
    an->on_time       = now;
    an->on_delay      = groove_note_park(inst, (int)px->track_idx);
    an->orig_velocity = (uint8_t)v;
    an->gen_count     = 1;
    an->gen_notes[0]  = pitch;
    an->gate_override_smp = drum_pfx_gate_smp(inst, px);   /* (its clip's Gate: drum_pfx_an_gate) */
    an->skey          = dsk;

    double sp = drum_pfx_spc(inst, px);
    drum_pfx_send(px, (uint8_t)(0x90 | ch), pitch, (uint8_t)v);
    /* held back by swing or a groove slot: its own parked note-on (see
     * pfx_note_on) */
    if (!inst->emit_bypass_swing && !inst->in_queue_drain) {
        const uint64_t want = now + groove_park_now(inst, (int)px->track_idx);
        int e;
        for (e = 0; want > now && e < px->event_count; e++)
            if ((px->events[e].flags & PFX_EV_BYPASS_SWING) && px->events[e].msg[0] == (uint8_t)(0x90 | ch)
                    && px->events[e].msg[1] == pitch && px->events[e].msg[2] > 0 && px->events[e].fire_at == want)
                an->on_park_at = want;
    }
    drum_pfx_sched_delay_ons(px, an, now, sp);
}

static void drum_pfx_note_off(seq8_instance_t *inst, seq8_track_t *tr,
                              drum_pfx_t *px, uint8_t pitch) {
    if (drum_post_off(inst, tr, px, drum_pfx_gate_smp(inst, px))) return;
    pfx_active_t *an = &px->active_note;
    if (!an->active) return;
    (void)pitch;

    uint64_t now      = px->sample_counter;
    uint64_t gate_smp = drum_pfx_an_gate(inst, px, an);
    uint64_t off_time = an->on_time + gate_smp;
    uint8_t  off_s    = (uint8_t)(0x80 | an->channel);

    /* A table groove's note-off waits as long as its note-on did (see
     * pfx_note_off). */
    int      keep = (inst->groove.kind == GROOVE_TABLE);
    uint64_t held = inst->swing_step_delay;
    uint8_t  held_x = inst->park_explicit;
    if (keep) { inst->swing_step_delay = an->on_delay; inst->park_explicit = 1; }
    /* Its note-on still held back by swing (or a groove slot): a queued off
     * fires from the drain, past drum_pfx_send's guard, and a short hit late
     * in a swung step went out off-first and rang on. It keeps its length
     * from where the hit sounds; the lane's next hit sooner brings it forward
     * (pfx_offs_before, in drum_pfx_note_on). */
    const uint64_t parked = an->on_park_at;
    const uint64_t due = off_time + (keep ? an->on_delay : 0);
    if (parked > now && (off_time <= now || due <= parked))   /* its length from where it sounds */
        drum_pfx_q_insert(px, parked + gate_smp, off_s, an->gen_notes[0], 0, PFX_EV_HELD);
    else if (off_time <= now)
        drum_pfx_send(px, off_s, an->gen_notes[0], 0);
    else
        drum_pfx_q_insert(px, due, off_s, an->gen_notes[0], 0, (uint8_t)((keep ? PFX_EV_KEEP : 0) | PFX_EV_OWN));
    inst->swing_step_delay = held; inst->park_explicit = held_x;

    drum_pfx_sched_delay_offs(px, an, an->on_time, gate_smp);
    an->active = 0;
}

/* Immediate note-off — bypasses gate_smp minimum (for live pad releases). */
static void drum_pfx_note_off_imm(seq8_instance_t *inst, seq8_track_t *tr,
                                   drum_pfx_t *px, uint8_t pitch) {
    if (drum_post_off(inst, tr, px, 0)) return;
    pfx_active_t *an = &px->active_note;
    if (!an->active) return;
    (void)pitch;

    drum_pfx_send(px, (uint8_t)(0x80 | an->channel), an->gen_notes[0], 0);
    drum_pfx_sched_delay_offs(px, an, an->on_time, drum_pfx_an_gate(inst, px, an));
    an->active = 0;
}

/* Find the drum lane that plays `pitch` (the track's lane notes) and call
 * drum_pfx_note_off_imm on its per-lane pfx. */
static void drum_lane_note_off_imm(seq8_instance_t *inst, seq8_track_t *tr, uint8_t pitch) {
    int l;
    const drum_clip_t *dc = tr->drum_clips[tr->active_clip];
    if (!dc) return;   /* an empty slot (a failed allocation): no lane to release */
    for (l = 0; l < DRUM_LANES; l++) {
        if (tr->drum_lane_note[l] == pitch) {
            drum_pfx_note_off_imm(inst, tr, &tr->drum_lane_pfx[l], pitch);
            return;
        }
    }
}
