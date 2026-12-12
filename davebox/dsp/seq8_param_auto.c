/* seq8_param_auto.c — per-parameter automation store: operations.
 *
 * Types and sizes live in seq8_param_auto.h (the instance struct embeds the
 * pool). Included by seq8.c; NOT a translation unit — see dsp/CLAUDE.md.
 */

/* ------------------------------------------------------------------ */
/* Crossing the thread boundary                                         */
/*                                                                      */
/* The store is written on the SPI thread (set_param) and read on the    */
/* AUDIO thread (the playback scan below). Nothing else in this file is  */
/* synchronized, so a write that moves points — pa_set_point's insert,   */
/* pa_clear_range's compaction, freeing an entry — can be in progress    */
/* while the reader is walking the same arrays.                          */
/*                                                                      */
/* A store-wide seqlock covers it. A writer marks the store busy, edits, */
/* then marks it settled; the reader samples the counter before and      */
/* after its pass and THROWS ITS WHOLE PASS AWAY if the two disagree.    */
/* Skipping automation for one tick is inaudible — a tick is about 5 ms  */
/* at 192 Hz and edits happen at the rate a person turns a knob — while  */
/* acting on a torn read would send a parameter to a value that was      */
/* never written.                                                        */
/*                                                                      */
/* The reader must also survive reading garbage, since it may read       */
/* mid-write and only discover that afterwards: every count and index it */
/* takes from the store is clamped before use, so a torn value can waste */
/* a pass but can never read out of bounds.                              */

static void pa_write_begin(seq8_instance_t *inst) {
    /* ACQ_REL, not RELEASE: release alone lets the data stores that follow
     * become visible BEFORE the counter goes odd, and a reader that samples
     * an even count, reads half-written points and samples the same even
     * count again has been handed a torn store with a clean receipt. The
     * acquire half pins the data stores after the increment. */
    __atomic_add_fetch(&inst->pa_seq, 1, __ATOMIC_ACQ_REL);   /* odd: busy */
}

static void pa_write_end(seq8_instance_t *inst) {
    __atomic_add_fetch(&inst->pa_seq, 1, __ATOMIC_RELEASE);   /* even: settled */
}

static uint32_t pa_read_seq(const seq8_instance_t *inst) {
    return __atomic_load_n(&inst->pa_seq, __ATOMIC_ACQUIRE);
}

/* The WRITER lock. The seqlock above protects the audio-thread READER from
 * the SPI-thread writer; it does nothing between two writers, and recording
 * makes the audio thread one (the latch writes a point per cell along the
 * playhead — it is the only thread that knows the tick). So:
 *   - the SPI thread takes pa_lock for every store access, reads included
 *     (a serialize walking points while the latch memmoves them is a torn
 *     file), and spins for it — the audio thread holds it for microseconds;
 *   - the audio thread TRIES it and, refused, leaves the cell for the next
 *     tick (its last_snap does not advance, so the cell is not lost). It never
 *     spins: this is the SPI callback path. */
static void pa_lock(seq8_instance_t *inst) {
    uint8_t z = 0;
    while (!__atomic_compare_exchange_n(&inst->pa_wlock, &z, 1, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) z = 0;
}
static int pa_trylock(seq8_instance_t *inst) {
    uint8_t z = 0;
    return __atomic_compare_exchange_n(&inst->pa_wlock, &z, 1, 0,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static void pa_unlock(seq8_instance_t *inst) {
    __atomic_store_n(&inst->pa_wlock, 0, __ATOMIC_RELEASE);
}

/* ---- a lane's points: its own, or its block ---- */
static inline void pa_entry_inline(pa_entry_t *e) {
    e->pblk = NULL; e->points = e->pts_inl; e->pcap = PA_ENTRY_POINTS;
}
/* Wipe a lane's settings and count, never its points storage: the save worker
 * reads lanes without the lock, and a points pointer zeroed even for a moment
 * would be a NULL read there. */
static inline void pa_entry_wipe(pa_entry_t *e) {
    memset(e, 0, offsetof(pa_entry_t, points));
    if (!e->points) pa_entry_inline(e);
}
/* Copy lane src into dst, dst keeping its own points storage (an unbound dst
 * — a zeroed Undo slot — takes its own inline points). 0 = dst cannot hold
 * src's points: nothing copied. */
static int pa_entry_copy(pa_entry_t *dst, const pa_entry_t *src) {
    if (!dst->points) pa_entry_inline(dst);
    if (src->count > dst->pcap) return 0;
    pa_point_t *dp = dst->points; void *db = dst->pblk; uint32_t dc = dst->pcap;
    memcpy(dst, src, offsetof(pa_entry_t, points));
    dst->points = dp; dst->pblk = db; dst->pcap = dc;
    memcpy(dst->points, src->points, (size_t)src->count * sizeof(pa_point_t));
    return 1;
}
/* SPI thread: lane e (index i) lets its block go to the feeder; it is back on
 * its own points (the caller wipes or refills it). A growth on its way is
 * dropped (pg_gen). */
static void pa_entry_drop_block(seq8_instance_t *inst, pa_entry_t *e) {
    const int i = (int)(e - inst->pa_entries);
    if (i >= 0 && i < PA_MAX_ENTRIES) { inst->pg_gen[i]++; inst->pg_pending[i] = 0; inst->pg_want[i] = 0; inst->pg_refused[i] = 0; }
    if (!e->pblk) return;
    if (inst->pa_spare_on && inst->pa_spare_n < PA_SPARE_MAX) {   /* an Undo restore keeps it */
        inst->pa_spare[inst->pa_spare_n] = e->pblk;
        inst->pa_spare_cap[inst->pa_spare_n++] = e->pcap;
    } else if (!cb_rel_push(inst, e->pblk)) return;   /* the ring full: the lane keeps its block */
    __atomic_store_n(&e->pcap, (uint32_t)PA_ENTRY_POINTS, __ATOMIC_RELEASE);   /* bound first */
    __atomic_store_n(&e->points, e->pts_inl, __ATOMIC_RELEASE);
    e->pblk = NULL;
}
/* NOT the SPI thread (a load): grow lane e to hold `cap` points now. */
static int pa_entry_grow_sync(pa_entry_t *e, uint32_t cap) {
    if (cap <= e->pcap) return 1;
    if (cap > PA_POINTS_MAX) return 0;
    void *b = e->pblk;
    int fresh = !b;
    if (fresh && !(b = pb_reserve())) return 0;
    if (!pb_commit(b, cap)) { if (fresh) cb_free(b); return 0; }
    if (fresh) {
        pa_point_t *np = (pa_point_t *)((char *)b + g_cb_pg);
        memcpy(np, e->points, (size_t)e->count * sizeof(pa_point_t));
        e->pblk = b; e->points = np;
    }
    e->pcap = cap;
    return 1;
}

/* The reader's closing sample. An acquire LOAD only orders what follows it;
 * the data loads before it may still be in flight on ARM when it completes,
 * so the fence is what makes "same count after" mean "same data". */
static uint32_t pa_read_seq_after(const seq8_instance_t *inst) {
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return __atomic_load_n(&inst->pa_seq, __ATOMIC_ACQUIRE);
}

/* ------------------------------------------------------------------ */
/* The staged-change ring (audio thread -> SPI thread)                  */
/*                                                                      */
/* A module DSP cannot set another chain slot's parameters — the host    */
/* API it is given carries MIDI and nothing else. So for every target    */
/* except the MIDI ones, playback computes the value and leaves it here  */
/* for JS to push. Single producer, single consumer, no locks.           */
/*                                                                      */
/* ⚠ ONE producer: the audio thread. Only it may call pa_ring_push — not    */
/* the SPI thread's transport-stop (that asks via pa_release_request and  */
/* the audio thread does the pushing on its next block), and not the      */
/* consumer (it PEEKS and pops only what it has room for). A second       */
/* producer races on head; a producer touching tail races the consumer.  */
/*                                                                        */
/* Overflow drops the NEWEST. Dropping the oldest would mean the producer */
/* writing the consumer's index, which is the race above; and with the    */
/* ring sized for several ticks of the scan's own budget, overflow means  */
/* JS has not drained for a long time, at which point the fresh value is  */
/* no better than the stale one. It is recorded so the condition is       */
/* visible rather than guessed at.                                        */

static void pa_ring_push(seq8_instance_t *inst, uint16_t target, uint16_t val) {
    uint32_t head = __atomic_load_n(&inst->pa_ring_head, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(&inst->pa_ring_tail, __ATOMIC_ACQUIRE);
    if (head - tail >= PA_RING_SLOTS) { inst->pa_ring_dropped = 1; return; }
    inst->pa_ring[head % PA_RING_SLOTS].target = target;
    inst->pa_ring[head % PA_RING_SLOTS].val    = val;
    __atomic_store_n(&inst->pa_ring_head, head + 1, __ATOMIC_RELEASE);
}

/* Consumer side. Peek returns 1 and fills *out while anything is queued;
 * pop then retires it. Split so a consumer that turns out to have no room
 * for the entry can leave it where it is, in order — pushing it back would
 * put an OLDER value behind the newer ones for the same target, and the
 * reader that coalesces by target would keep the wrong one. */
static int pa_ring_peek(seq8_instance_t *inst, pa_change_t *out) {
    uint32_t tail = __atomic_load_n(&inst->pa_ring_tail, __ATOMIC_RELAXED);
    uint32_t head = __atomic_load_n(&inst->pa_ring_head, __ATOMIC_ACQUIRE);
    if (tail == head) return 0;
    *out = inst->pa_ring[tail % PA_RING_SLOTS];
    return 1;
}

static void pa_ring_pop(seq8_instance_t *inst) {
    uint32_t tail = __atomic_load_n(&inst->pa_ring_tail, __ATOMIC_RELAXED);
    __atomic_store_n(&inst->pa_ring_tail, tail + 1, __ATOMIC_RELEASE);
}

/* ------------------------------------------------------------------ */
/* THE DIRECT WRITE                                                      */
/*                                                                      */
/* A chain parameter the engine can address is written HERE, in the     */
/* render call, before the tick's notes go out — so a step's lock is in */
/* place for that step's note (the synth voices the note on its next    */
/* frame). Through JS it landed a tick and a frame later: on the next   */
/* hit, for anything a sound latches when it is triggered.              */
/*                                                                      */
/* Everything else still takes the ring and JS: a target with no        */
/* resolution (seq: and mac: never have one; a module whose metadata JS */
/* has not read yet), a host without the extension, a refused write, or */
/* a block that has already made PA_HOST_WRITES_PER_BLOCK of them.      */

/* Math.round: half goes UP (toward +inf), also below zero. No libm. */
static long long pa_round_half_up(double x) {
    double y = x + 0.5;
    long long f = (long long)y;
    if ((double)f > y) f--;
    return f;
}

/* 14-bit value -> the string JS's wireValue would have sent (ui_automation):
 * an option index, a rounded integer, or a float quantised to the
 * parameter's step and rounded to six decimals, trailing zeros dropped.
 * Returns the length; 0 if it does not fit. */
static int pa_format_value(const pa_res_t *r, uint16_t val, char *out, int cap) {
    if (cap < 24) return 0;
    double t = (double)(val > PA_VAL_MAX ? PA_VAL_MAX : val) / (double)PA_VAL_MAX;
    long long micro;                       /* the value x 1e6 */
    if (r->kind == PA_RES_ENUM) {
        micro = pa_round_half_up(t * r->max) * 1000000LL;
    } else {
        double v = r->min + (r->max - r->min) * t;
        if (r->kind == PA_RES_INT) micro = pa_round_half_up(v) * 1000000LL;
        else {
            double step = r->step > 0 ? r->step : 0.01;
            double q = (double)pa_round_half_up((v - r->min) / step) * step + r->min;
            micro = pa_round_half_up(q * 1e6);
        }
    }
    int n = 0;
    unsigned long long u = micro < 0 ? (unsigned long long)(-micro) : (unsigned long long)micro;
    if (micro < 0) out[n++] = '-';
    unsigned long long ip = u / 1000000ULL, fp = u % 1000000ULL;
    char tmp[20]; int tn = 0;
    do { tmp[tn++] = (char)('0' + (ip % 10)); ip /= 10; } while (ip && tn < 19);
    while (tn) out[n++] = tmp[--tn];
    if (fp) {
        char fr[6]; int k;
        for (k = 5; k >= 0; k--) { fr[k] = (char)('0' + (fp % 10)); fp /= 10; }
        int last = 5; while (last > 0 && fr[last] == '0') last--;
        out[n++] = '.';
        for (k = 0; k <= last; k++) out[n++] = fr[k];
    }
    out[n] = '\0';
    return n;
}

/* ------------------------------------------------------------------ */
/* THE SEQUENCER'S OWN BANK KNOBS  ("seq:<track>:<key>")                 */
/*                                                                      */
/* These are this engine's parameters, so it applies them itself, at    */
/* the tick, ahead of the tick's notes. They used to go by the ring to  */
/* JS and come back as a set_param a tick and a frame later: heard one  */
/* step late, and every value rewrote the clip's stored setting.        */
/*                                                                      */
/* PLAYBACK writes the LIVE surface only (tr->pfx) — the clip keeps the */
/* setting it had. REST (stop, clip switch, a lane switched off) writes */
/* live AND stored, and marks the project dirty only if stored moved.   */
/* The two direction keys have no live copy: the clip field IS the      */
/* surface, so they write it either way.                                */
/*                                                                      */
/* The table is the automatable half of JS's SEQ_AUTO_TARGETS — keys    */
/* and ranges both (pinned by tests/js/test_automation_seq_mirror.mjs). */
/* A seq target never reaches the ring: an unknown key, or one whose    */
/* bank is not on the track's pad mode, is dropped, as JS dropped it.   */

enum { PA_SEQ_MELODIC = 0, PA_SEQ_DRUM = 1, PA_SEQ_AUDIO = 2 };
/* `stepped`: a choice, not an amount — never glides (pa_target_stepped). */
typedef struct { const char *key; int16_t min, max; uint8_t mode; uint8_t stepped; } pa_seq_def_t;
static const pa_seq_def_t pa_seq_defs[] = {
    { "clip_playback_dir",         0,    3, PA_SEQ_MELODIC, 1 },
    { "noteFX_octave",            -4,    4, PA_SEQ_MELODIC },
    { "noteFX_offset",           -24,   24, PA_SEQ_MELODIC },
    { "noteFX_velocity",        -127,  127, PA_SEQ_MELODIC },
    { "quantize",                  0,  100, PA_SEQ_MELODIC },
    { "noteFX_gate",               0,  400, PA_SEQ_MELODIC },
    { "noteFX_random",             0,   24, PA_SEQ_MELODIC },
    { "harm_octaver",             -4,    4, PA_SEQ_MELODIC },
    { "harm_interval1",          -24,   24, PA_SEQ_MELODIC },
    { "harm_interval2",          -24,   24, PA_SEQ_MELODIC },
    { "harm_interval3",          -24,   24, PA_SEQ_MELODIC },
    { "delay_time",                0,   16, PA_SEQ_MELODIC },
    { "delay_level",               0,  127, PA_SEQ_MELODIC },
    { "delay_repeats",             0,   16, PA_SEQ_MELODIC },
    { "delay_vel_fb",           -127,  127, PA_SEQ_MELODIC },
    { "delay_pitch_fb",          -24,   24, PA_SEQ_MELODIC },
    { "delay_gate_fb",             0,   10, PA_SEQ_MELODIC },
    { "delay_retrig",              0,    1, PA_SEQ_MELODIC, 1 },
    { "delay_pitch_random",        0,   24, PA_SEQ_MELODIC },
    { "delay_clock_fb",         -100,  100, PA_SEQ_MELODIC },
    { "seq_arp_style",             0,    9, PA_SEQ_MELODIC, 1 },
    { "seq_arp_rate",              0,    9, PA_SEQ_MELODIC, 1 },
    { "seq_arp_octaves",          -4,    4, PA_SEQ_MELODIC },
    { "seq_arp_gate",              1,  200, PA_SEQ_MELODIC },
    { "seq_arp_retrigger",         0,    1, PA_SEQ_MELODIC, 1 },
    { "seq_arp_sync",              0,    1, PA_SEQ_MELODIC, 1 },
    /* An Audio clip's sound (the SAMPLE editor's K4-K8): held LIVE over the
     * clip's own setting while a lane plays (au_clip_t ov) — pa_seq_apply */
    { "au_pitch",                -24,   24, PA_SEQ_AUDIO },
    { "au_detune",               -50,   50, PA_SEQ_AUDIO },
    { "au_gain",                 -40,   12, PA_SEQ_AUDIO },
    { "au_dir",                    0,    3, PA_SEQ_AUDIO, 1 },      /* Dir: Fwd Bwd PPf PPb (AU_DIR_*) */
    { "au_bpm",                    1, 9999, PA_SEQ_AUDIO },      /* the sample's Tempo x10: AU_BPM10_MIN..MAX */
    /* ALL SLICES (SLICES with Shift): every chop held at the lane's value,
     * live, over its own; rest only lets go (the chops keep what differs).
     * Decay's 5001 is Full (decay_ms 0), at the dial's top as on the knob. */
    /* ALL SLICES: the four a Shift turn sets on every slice — Pitch, Detune
     * and Gain are the sample's to move (its own lanes), keeping each
     * slice's difference (Josh, 2026-11-15) */
    { "au_s_atk",                  0, 2000, PA_SEQ_AUDIO },
    { "au_s_dec",                  5, 5001, PA_SEQ_AUDIO },
    { "au_s_rev",                  0,    1, PA_SEQ_AUDIO, 1 },
    { "au_s_play",                 0,    2, PA_SEQ_AUDIO, 1 },      /* One / Gate / Thru */
    { "all_lanes_playback_dir",    0,    3, PA_SEQ_DRUM, 1 },
};
_Static_assert(AU_BPM10_MIN == 1 && AU_BPM10_MAX == 9999, "au_bpm's row is AU_BPM10_MIN..MAX");
#define PA_SEQ_COUNT ((int)(sizeof(pa_seq_defs) / sizeof(pa_seq_defs[0])))
#define PA_SEQ_IDX_CLIP_DIR  0
#define PA_SEQ_IDX_LANES_DIR (PA_SEQ_COUNT - 1)
#define PA_SEQ_IDX_AU        26                /* au_pitch; the clip's five run to au_bpm, */
#define PA_SEQ_IDX_AUS       31                /* ...then ALL SLICES' four, au_s_atk .. au_s_play */
#define PA_SEQ_N_AUS         4
#define PA_SEQ_IS_AU(i)      ((i) >= PA_SEQ_IDX_AU && (i) < PA_SEQ_IDX_AUS + PA_SEQ_N_AUS)

static void pfx_set(seq8_instance_t *inst, seq8_track_t *tr,
                    clip_pfx_params_t *cp, const char *key, const char *val);
static void silence_track_from_set_param(seq8_instance_t *inst, seq8_track_t *tr);

/* 1 for any "seq:" target. *idx is -1 when the track or the key is not one
 * the engine applies — still a seq target, still never the ring's. */
static int pa_target_is_seq(const char *t, int *track, int *idx) {
    if (!t || strncmp(t, "seq:", 4)) return 0;
    if (track) *track = -1;
    if (idx) *idx = -1;
    if (t[4] < '0' || t[4] >= '0' + NUM_TRACKS || t[5] != ':') return 1;
    for (int i = 0; i < PA_SEQ_COUNT; i++)
        if (!strcmp(t + 6, pa_seq_defs[i].key)) {
            if (track) *track = t[4] - '0';
            if (idx) *idx = i;
            break;
        }
    return 1;
}

/* Is this key's bank on the track's pad mode? */
static int pa_seq_on_mode(const seq8_track_t *tr, int idx) {
    if (tr->pad_mode == PAD_MODE_CONDUCT) return 0;
    /* the sample's lanes on either; ALL SLICES' (chops) on a Slicer only */
    if (pa_seq_defs[idx].mode == PA_SEQ_AUDIO)
        return idx >= PA_SEQ_IDX_AUS ? tr->pad_mode == PAD_MODE_SLICER : pad_mode_sampled(tr->pad_mode);
    return (tr->pad_mode == PAD_MODE_DRUM) == (pa_seq_defs[idx].mode == PA_SEQ_DRUM);
}

/* The value in force on `clip` of this track, in the knob's own units. */
static int pa_seq_read(const seq8_instance_t *inst, const seq8_track_t *tr, int clip, int idx) {
    const play_fx_t *fx = &tr->pfx;
    if (PA_SEQ_IS_AU(idx)) {
        const au_clip_t *cl = au_cl((seq8_instance_t *)inst, (int)(tr - inst->tracks), clip);
        if (idx >= PA_SEQ_IDX_AUS) {             /* the first chop's, as it plays */
            au_slice_t se;
            au_sl_eff(cl, 0, &se);
            switch (idx - PA_SEQ_IDX_AUS) {
            case 0:  return se.attack_ms;
            case 1:  return se.decay_ms ? se.decay_ms : 5001;
            case 2:  return se.rev;
            default: return se.play;
            }
        }
        switch (idx - PA_SEQ_IDX_AU) {
        case 0:  return au_pitch(cl);
        case 1:  return au_detune(cl);
        case 2:  return au_gain(cl);
        case 3:  return (cl->ov & AU_OV_DIR) ? cl->ov_dir : cl->dir;
        default: return (int)au_bpm10(cl);
        }
    }
    if (idx == PA_SEQ_IDX_CLIP_DIR) return (int)tr->clips[clip].playback_dir;
    if (idx == PA_SEQ_IDX_LANES_DIR)
        return tr->drum_clips[clip] ? (int)dl_r(tr->drum_clips[clip], 0)->clip.playback_dir : 0;
    switch (idx) {
    case 1:  return fx->octave_shift;
    case 2:  return fx->note_offset;
    case 3:  return fx->velocity_offset;
    case 4:  return fx->quantize;
    case 5:  return fx->gate_time;
    case 6:  return fx->note_random;
    case 7:  return fx->octaver;
    case 8:  return fx->harmonize_1;
    case 9:  return fx->harmonize_2;
    case 10: return fx->harmonize_3;
    case 11: return fx->delay_time_idx;
    case 12: return fx->delay_level;
    case 13: return fx->repeat_times;
    case 14: return fx->fb_velocity;
    case 15: return fx->fb_note;
    case 16: return fx->fb_gate_time;
    case 17: return fx->delay_retrig;
    case 18: return fx->fb_note_random;
    case 19: return fx->fb_clock;
    case 20: return (int)fx->arp.style;
    case 21: return (int)fx->arp.rate_idx;
    case 22: return (int)fx->arp.octaves;
    case 23: return (int)fx->arp.gate_pct;
    case 24: return (int)fx->arp.retrigger;
    case 25: return (int)fx->seq_arp_sync;
    }
    return 0;
}

/* An Audio clip's Pitch / Detune / Gain / Dir / Tempo (f 0..4), at v.
 * PLAYBACK holds it live over the clip's own setting (au_clip_t ov), which
 * stays; REST gives the setting back — it becomes v, as a bank knob's stored
 * value does, and the live value goes. Dir turning over restarts the loop
 * from its new end, as the knob does. AUDIO THREAD. */
static void pa_au_apply(seq8_instance_t *inst, int track, int clip, int f, int v, int is_rest, int live) {
    au_clip_t *cl = au_cl(inst, track, clip);
    if (f >= PA_SEQ_IDX_AUS - PA_SEQ_IDX_AU) {
        /* ALL SLICES: rest lets go and writes nothing — the chops' own
         * settings may differ, and one value would flatten them */
        static const uint8_t sbit[PA_SEQ_N_AUS] = { AU_OVS_ATK, AU_OVS_DEC, AU_OVS_REV, AU_OVS_PLAY };
        int g = f - (PA_SEQ_IDX_AUS - PA_SEQ_IDX_AU);
        if (is_rest) { cl->ovs &= (uint8_t)~sbit[g]; return; }
        if (!live) return;
        switch (g) {
        case 0: cl->ovs_atk = (uint16_t)v; break;
        case 1: cl->ovs_dec = (uint16_t)(v >= 5001 ? 0 : v); break;
        case 2: cl->ovs_rev = (uint8_t)(v ? 1 : 0); break;
        default: cl->ovs_play = (uint8_t)(v > AU_PLAY_MAX ? AU_PLAY_MAX : v); break;
        }
        cl->ovs |= sbit[g];
        return;
    }
    static const uint8_t bit[5] = { AU_OV_PITCH, AU_OV_DETUNE, AU_OV_GAIN, AU_OV_DIR, AU_OV_BPM };
    int was_dir = au_dir(cl);
    unsigned was_bpm = au_bpm10(cl);
    /* A Slicer's slot is every clip's: one clip's lane giving its value back
     * must not rewrite what the others play — it lets go, and writes nothing
     * (an Audio clip's own setting takes the lane's value, as a knob's does) */
    if (is_rest && track >= 0 && track < NUM_TRACKS && inst->tracks[track].pad_mode == PAD_MODE_SLICER) {
        cl->ov &= (uint8_t)~bit[f];
        if (au_bpm10(cl) != was_bpm) cl->tr_due = 1;
        return;
    }
    if (is_rest) {
        int moved = 0;
        switch (f) {
        case 0: moved = cl->pitch != v;   cl->pitch = (int8_t)v; break;
        case 1: moved = cl->detune != v;  cl->detune = (int8_t)v; break;
        case 2: moved = cl->gain_db != v; cl->gain_db = (int8_t)v; break;
        case 3: v = clamp_i(v, AU_DIR_FWD, AU_DIR_PPB); moved = cl->dir != v; cl->dir = (uint8_t)v; break;
        default: moved = cl->bpm10 != v; cl->bpm10 = (uint16_t)v; break;
        }
        cl->ov &= (uint8_t)~bit[f];
        if (moved) { inst->state_dirty = 1; rui_mark(inst, track, clip); }
    } else {
        if (!live) return;               /* a lane of a clip not playing holds nothing */
        switch (f) {
        case 0: cl->ov_pitch = (int8_t)v; break;
        case 1: cl->ov_detune = (int8_t)v; break;
        case 2: cl->ov_gain = (int8_t)v; break;
        case 3: cl->ov_dir = (uint8_t)clamp_i(v, AU_DIR_FWD, AU_DIR_PPB); break;
        default: cl->ov_bpm10 = (uint16_t)v; break;
        }
        cl->ov |= bit[f];
    }
    if (au_bpm10(cl) != was_bpm) cl->tr_due = 1;               /* Transient's chops move with it */
    if (live && au_dir(cl) != was_dir) {
        inst->au_trk[track].last_tick = -1;
        au_track_kill(inst, track, NULL);
    }
}

/* AUDIO THREAD. `rest_clip` < 0: a playback value, for the playing clip.
 * Otherwise the clip whose lane is giving the parameter back. */
static void pa_seq_apply(seq8_instance_t *inst, int track, int idx, uint16_t val, int rest_clip) {
    if (track < 0 || track >= NUM_TRACKS || idx < 0 || idx >= PA_SEQ_COUNT) return;
    seq8_track_t *tr = &inst->tracks[track];
    const pa_seq_def_t *d = &pa_seq_defs[idx];
    if (!pa_seq_on_mode(tr, idx)) return;
    int is_rest = rest_clip >= 0;
    int clip = is_rest ? rest_clip : (int)tr->active_clip;
    if (!clip_idx_ok(clip)) return;
    int live = clip == (int)tr->active_clip;
    if (val > PA_VAL_MAX) val = PA_VAL_MAX;
    int v = (int)pa_round_half_up((double)d->min +
                                  (double)(d->max - d->min) * (double)val / (double)PA_VAL_MAX);

    if (idx == PA_SEQ_IDX_CLIP_DIR) {
        clip_t *cl = &tr->clips[clip];
        if ((int)cl->playback_dir == v) return;
        cl->playback_dir = (uint8_t)v;
        cl->pp_dir_state = initial_pp_dir(cl->playback_dir);
        if (live) silence_track_from_set_param(inst, tr);
        if (is_rest) { inst->state_dirty = 1; rui_mark_rec(inst, tr, track, clip); }
        return;
    }
    if (idx == PA_SEQ_IDX_LANES_DIR) {
        drum_clip_t *dc = tr->drum_clips[clip];
        if (!dc || (int)dl_r(dc, 0)->clip.playback_dir == v) return;
        for (int l = 0; l < DRUM_LANES; l++) {
            drum_lane_t *wl;
            if (!dl_owned(dc, l) && v == 0) continue;   /* the shared defaults: Forward */
            wl = dl_w_pool(inst, dc, l);   /* may run on the audio thread: pool only */
            if (!wl) continue;
            wl->clip.playback_dir = (uint8_t)v;
            wl->clip.pp_dir_state = initial_pp_dir((uint8_t)v);
        }
        if (live) silence_track_from_set_param(inst, tr);
        if (is_rest) { inst->state_dirty = 1; rui_mark(inst, track, clip); }
        return;
    }

    if (PA_SEQ_IS_AU(idx)) { pa_au_apply(inst, track, clip, idx - PA_SEQ_IDX_AU, v, is_rest, live); return; }

    /* A play-effects key. A clip that is not the playing one has no live
     * surface, and playback never touched what it stores: nothing to do. */
    if (!live) return;
    char buf[8]; int n = 0, a = v < 0 ? -v : v;
    char tmp[6]; int tn = 0;
    do { tmp[tn++] = (char)('0' + a % 10); a /= 10; } while (a && tn < 5);
    if (v < 0) buf[n++] = '-';
    while (tn) buf[n++] = tmp[--tn];
    buf[n] = '\0';

    clip_pfx_params_t *stored = &tr->clips[clip].pfx_params;
    clip_pfx_params_t before;
    memcpy(&before, stored, sizeof(before));
    if (is_rest) {
        pfx_set(inst, tr, stored, d->key, buf);
        if (memcmp(&before, stored, sizeof(before))) {
            inst->state_dirty = 1;
            rui_mark_rec(inst, tr, track, clip);
        }
    } else {
        pfx_set(inst, tr, &before, d->key, buf);      /* the copy takes the stored half */
    }
}

/* The live values the engine is holding for every sequencer lane that is
 * driving a parameter: one "<track> <key> <value>" per line, for the screen. */
static int pa_seq_vals(const seq8_instance_t *inst, char *out, int out_len) {
    int n = 0;
    if (out_len > 0) out[0] = '\0';
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || !e->count || !(e->flags & PA_FLAG_ACTIVE)) continue;
        if (e->track >= NUM_TRACKS || e->target >= PA_MAX_TARGETS) continue;
        const seq8_track_t *tr = &inst->tracks[e->track];
        if (e->clip != tr->active_clip) continue;
        int st, si;
        if (!pa_target_is_seq(inst->pa_targets[e->target], &st, &si)) continue;
        if (si < 0 || st != (int)e->track || !pa_seq_on_mode(tr, si)) continue;
        int w = snprintf(out + n, (size_t)(out_len - n), "%d %s %d\n", st,
                         pa_seq_defs[si].key, pa_seq_read(inst, tr, (int)e->clip, si));
        if (w < 0 || n + w >= out_len) { out[n] = '\0'; break; }
        n += w;
    }
    return n;
}

/* The table itself, "<key> <min> <max> <mode>" per line: what a test holds
 * against JS's own. */
static int pa_seq_keys(char *out, int out_len) {
    int n = 0;
    if (out_len > 0) out[0] = '\0';
    for (int i = 0; i < PA_SEQ_COUNT; i++) {
        int w = snprintf(out + n, (size_t)(out_len - n), "%s %d %d %d\n", pa_seq_defs[i].key,
                         (int)pa_seq_defs[i].min, (int)pa_seq_defs[i].max, (int)pa_seq_defs[i].mode);
        if (w < 0 || n + w >= out_len) { out[n] = '\0'; break; }
        n += w;
    }
    return n;
}

/* The engine holds a resolution for this target and a host to write through. */
static int pa_direct_ok(const seq8_instance_t *inst, uint16_t target) {
    if (target >= PA_MAX_TARGETS || !g_ext || !g_ext->set_slot_param) return 0;
    const pa_res_t *r = &inst->pa_res[target];
    return r->valid && !strcmp(r->name, inst->pa_targets[target]);
}

/* A value for `target` is going out NOW: one held back for it is stale. */
static void pa_defer_cancel(seq8_instance_t *inst, uint16_t target) {
    for (int i = 0; i < PA_DEFER_MAX; i++)
        if (inst->pa_defer[i].used && inst->pa_defer[i].target == target) inst->pa_defer[i].used = 0;
}

/* The one door a non-MIDI automation value leaves by. */
static void pa_emit_chain(seq8_instance_t *inst, uint16_t target, uint16_t val) {
    pa_defer_cancel(inst, target);
    int st, si;
    if (target < PA_MAX_TARGETS && pa_target_is_seq(inst->pa_targets[target], &st, &si)) {
        pa_seq_apply(inst, st, si, val, -1);       /* ours: applied now, never staged */
        return;
    }
    if (target < PA_MAX_TARGETS && g_ext && g_ext->set_slot_param &&
            inst->pa_host_writes < PA_HOST_WRITES_PER_BLOCK) {
        const pa_res_t *r = &inst->pa_res[target];
        /* The resolution must be for THIS name: ids are reused. */
        if (r->valid && !strcmp(r->name, inst->pa_targets[target])) {
            char buf[32];
            if (pa_format_value(r, val, buf, (int)sizeof(buf)) &&
                    (lead_hold_param(inst, r->slot, r->key, buf, target, val) ||
                     g_ext->set_slot_param((int)r->slot, r->key, buf))) {
                inst->pa_host_writes++;
                inst->pa_host_write_total++;
                return;
            }
        }
    }
    pa_ring_push(inst, target, val);
}

/* A lane giving its parameter back. A chain parameter has one value wherever
 * it is; a sequencer one is stored per clip, so the rest names its clip. */
static void pa_emit_rest(seq8_instance_t *inst, uint16_t target, uint16_t val, int clip) {
    int st, si;
    if (target < PA_MAX_TARGETS && pa_target_is_seq(inst->pa_targets[target], &st, &si)) {
        pa_defer_cancel(inst, target);
        pa_seq_apply(inst, st, si, val, clip);
        return;
    }
    pa_emit_chain(inst, target, val);
}

/* SWING. A swung step's notes are not sent at the step's tick: pfx_send parks
 * them `swing_step_delay` samples and the top of a later block fires them. A
 * lock written at the tick would then be up to half a step EARLY — the tail of
 * the previous note would change. So a lock on a swung step is held back by
 * the same delay and fired just ahead of the parked notes (pa_defer_fire runs
 * before pfx_q_fire).
 *
 * Only for a STEPPED lane: its value changes at a step and holds, so holding
 * the change back is exact. A smooth lane moves every tick; delaying the
 * swung step's ticks and not the next step's would reorder them, and a ramp
 * arriving a few ms early is inaudible anyway. Only for a value the engine
 * writes itself: the ring is a tick late whatever is done here.
 *
 * ⚠ NOT for a sequencer (seq:) target. Those shape the note as it is MADE, at
 * the tick, before it is parked — holding one back would land it after the
 * note it belongs to. pa_direct_ok is false for them, so they go at once. */
static void pa_emit_chain_swung(seq8_instance_t *inst, int track, uint16_t target,
                                uint16_t val, uint64_t delay) {
    if (!delay || !pa_direct_ok(inst, target)) { pa_emit_chain(inst, target, val); return; }
    pa_defer_t *slot = NULL;
    for (int i = 0; i < PA_DEFER_MAX; i++) {
        pa_defer_t *d = &inst->pa_defer[i];
        if (d->used && d->target == target) { slot = d; break; }     /* newest wins */
        if (!d->used && !slot) slot = d;
    }
    if (!slot) { pa_emit_chain(inst, target, val); return; }         /* full: now beats never */
    slot->fire_at = inst->tracks[track].pfx.sample_counter + delay;
    slot->target = target; slot->val = val;
    slot->track = (uint8_t)track; slot->used = 1;
}

/* Top of each block, BEFORE the parked notes fire. */
static void pa_defer_fire(seq8_instance_t *inst) {
    for (int i = 0; i < PA_DEFER_MAX; i++) {
        pa_defer_t *d = &inst->pa_defer[i];
        if (!d->used) continue;
        uint64_t now = inst->tracks[d->track % NUM_TRACKS].pfx.sample_counter;
        /* Due — or its clock was reset under it (a count-in zeroes the
         * counter): a value held more than a second is not a swing delay. */
        if (d->fire_at <= now || d->fire_at - now > (uint64_t)MOVE_SAMPLE_RATE) {
            uint16_t tgt = d->target, v = d->val;
            d->used = 0;
            pa_emit_chain(inst, tgt, v);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Target interning                                                    */

/* A target is written verbatim into a JSON string in the state file and read
 * back by a scan that ends at the first '"' or '}'. So a target carrying either
 * does not merely corrupt its own entry — it truncates the object and the
 * PARSE OF THE WHOLE SECTION fails, losing every automation in the project.
 * Targets come from JS as arbitrary bytes, so they are validated here, at the
 * one door into the store, rather than trusted and escaped later. */
static int pa_target_valid(const char *t) {
    int n = 0;
    for (const char *p = t; *p; p++, n++) {
        if (n >= PA_TARGET_LEN - 1) return 0;          /* would be truncated */
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') ||
                 c == ':' || c == '_' || c == '.' || c == '-';
        if (!ok) return 0;
    }
    return n > 0;
}

static int pa_target_id(seq8_instance_t *inst, const char *target) {
    if (!target || !*target) return -1;
    if (!pa_target_valid(target)) return -1;
    for (int i = 0; i < PA_MAX_TARGETS; i++) {
        if (!inst->pa_targets[i][0]) continue;
        if (!strcmp(inst->pa_targets[i], target)) return i;
    }
    for (int i = 0; i < PA_MAX_TARGETS; i++) {
        if (inst->pa_targets[i][0]) continue;
        snprintf(inst->pa_targets[i], PA_TARGET_LEN, "%s", target);
        inst->pa_knob_valid &= ~(1ull << i);      /* a new parameter: no resting value yet */
        return i;
    }
    return -1;   /* target table full */
}

/* An insert-FX REORDER moved position `from` to `to` (1-based) — on a track's
 * chain or on a bus. `scope` names which:
 *   "<slot>"      (digits)  the chain on that slot: targets "<slot>:fx<K>:<key>";
 *   "<busprefix>" otherwise, e.g. "master_fx:", "send_fx:a:", "move_fx:2:":
 *                 targets "<n>:<busprefix>fx<K>:<key>" for ANY <n> (a bus is not
 *                 a slot; the leading field is whatever the automating screen
 *                 used).
 * Every such target follows its module, in ONE pass over the table: the rename
 * is a bijection on K, so two targets can never collide, and a sequence of
 * single renames would move one twice. Entries, live hands and staged changes
 * all refer to targets by INDEX, so they follow for free. Returns how many
 * targets were renamed. */
static int pa_retarget_fx(seq8_instance_t *inst, const char *scope, int from, int to) {
    if (!scope || !*scope || from < 1 || from > 4 || to < 1 || to > 4 || from == to) return 0;
    int map[5];                                   /* map[old] = new, 1-based */
    for (int k = 1; k <= 4; k++) map[k] = k;
    map[from] = to;
    if (to > from) { for (int k = from + 1; k <= to; k++) map[k] = k - 1; }
    else           { for (int k = to; k < from; k++) map[k] = k + 1; }
    int is_slot = 1;
    for (const char *c = scope; *c; c++) if (*c < '0' || *c > '9') { is_slot = 0; break; }
    size_t sl = strlen(scope);
    int renamed = 0;
    for (int i = 0; i < PA_MAX_TARGETS; i++) {
        char *t = inst->pa_targets[i];
        if (!t[0]) continue;
        char *fx;                                  /* points at "fx" of "fx<K>:" */
        if (is_slot) {
            if (strncmp(t, scope, sl) != 0 || t[sl] != ':') continue;
            fx = t + sl + 1;
        } else {
            char *colon = strchr(t, ':');
            if (!colon || strncmp(colon + 1, scope, sl) != 0) continue;
            fx = colon + 1 + sl;
        }
        if (fx[0] != 'f' || fx[1] != 'x') continue;
        int k = fx[2] - '0';
        if (k < 1 || k > 4 || fx[3] != ':') continue;     /* fx10, a bare "fxN": not ours */
        if (map[k] == k) continue;
        fx[2] = (char)('0' + map[k]);
        renamed++;
    }
    return renamed;
}

/* Find only — never allocates a target slot. For a write that must not create
 * anything (a knob turned while stopped, which is automation only if it
 * already was). */
static int pa_target_lookup(const seq8_instance_t *inst, const char *target) {
    if (!target || !*target) return -1;
    for (int i = 0; i < PA_MAX_TARGETS; i++) {
        if (inst->pa_targets[i][0] && !strcmp(inst->pa_targets[i], target)) return i;
    }
    return -1;
}

/* A target string the DSP can emit itself: "cc:<n>", "at" or "pb" (pitch
 * bend, 2026-09-03 — the store's 14 bits ARE the wire's). Everything else is
 * staged for JS. Returns 1 and sets *cc (0..127, PA_CC_AT for aftertouch,
 * PA_CC_PB for pitch bend). */
#define PA_CC_AT (-1)
#define PA_CC_PB (-2)
static int pa_target_is_midi(const char *t, int *cc) {
    if (!t) return 0;
    if (t[0] == 'a' && t[1] == 't' && t[2] == '\0') { if (cc) *cc = PA_CC_AT; return 1; }
    if (t[0] == 'p' && t[1] == 'b' && t[2] == '\0') { if (cc) *cc = PA_CC_PB; return 1; }
    if (t[0] == 'c' && t[1] == 'c' && t[2] == ':') {
        int n = 0, any = 0;
        for (const char *p = t + 3; *p >= '0' && *p <= '9'; p++) { n = n * 10 + (*p - '0'); any = 1; }
        if (!any || n > 127) return 0;
        if (cc) *cc = n;
        return 1;
    }
    return 0;
}

/* A STEPPED target never glides between points: nothing lies between its
 * values. A chain parameter is stepped when JS described it as a choice, or
 * as a whole number with only two values (a switch); a sequencer key per its
 * table. A MIDI target always glides (a controller sweep). ⚠ A chain
 * parameter's description is runtime-only and arrives from JS shortly after a
 * load, so for that moment a choice glides; harmless (playback re-sends). */
static int pa_target_stepped(const seq8_instance_t *inst, uint16_t target) {
    if (target >= PA_MAX_TARGETS) return 0;
    const char *t = inst->pa_targets[target];
    int idx;
    if (pa_target_is_seq(t, NULL, &idx)) return idx >= 0 && pa_seq_defs[idx].stepped;
    const pa_res_t *r = &inst->pa_res[target];
    if (!r->valid || strcmp(r->name, t)) return 0;
    return r->kind == PA_RES_ENUM || (r->kind == PA_RES_INT && r->max - r->min <= 1.0);
}

/* ------------------------------------------------------------------ */
/* Entry lookup / lifetime                                             */

static pa_entry_t *pa_find(seq8_instance_t *inst, int track, int clip, int target) {
    if (target < 0) return NULL;
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == track && e->clip == clip && e->target == target) return e;
    }
    return NULL;
}

/* Find or create. Returns NULL when the store is full — the caller reports
 * that; it must never be silent, or a user records automation that is not
 * being kept. */
static void pa_entry_free(seq8_instance_t *inst, pa_entry_t *e);   /* defined below */
/* The entry's index-card copy. Every write of used / track / clip goes here. */
static inline void pa_key_sync(seq8_instance_t *inst, const pa_entry_t *e) {
    pa_key_t *k = &inst->pa_keys[e - inst->pa_entries];
    k->used = e->used; k->track = e->track; k->clip = e->clip;
}
static inline int pa_key_hit(const seq8_instance_t *inst, int i, int track, int clip) {
    const pa_key_t *k = &inst->pa_keys[i];
    return k->used && k->track == track && k->clip == clip;
}
/* Asks pa_release_service to look. The flag is set after the entry's, so the
 * service, clearing it before it scans, can never miss one. */
static inline void pa_mark_release(seq8_instance_t *inst, pa_entry_t *e) {
    __atomic_store_n(&e->release, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&inst->pa_release_due, 1, __ATOMIC_RELEASE);
}

/* Is `target` referenced by any live hand on any track? (A hand's target must
 * keep its name while the hand is down — pa_live_end looks it up.) */
static int pa_target_in_hand(const seq8_instance_t *inst, int target) {
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int k = 0; k < PA_LIVE_MAX; k++) {
            const pa_live_t *l = &inst->pa_live[t][k];
            if (l->used && l->target == target) return 1;
        }
    return 0;
}

/* Every target a name must be kept for, as a bit mask (PA_MAX_TARGETS is 64):
 * a hand, a live entry — and a VALID UNDO OR REDO SNAPSHOT. A snapshot holds
 * target IDS, not names, so a name freed while a snapshot still refers to it
 * comes back as a lane with no name; the next parameter interned takes the
 * slot, and the restored lane plays on THAT parameter (found 2026-09-11: lock
 * cutoff, undo, redo, lock resonance — the cutoff lock drove resonance). And
 * pa_undo_restore frees the clip's entries itself before writing them back,
 * so without this every restore of a clip's only lane lost its name. */
static uint64_t pa_referenced_mask(const seq8_instance_t *inst) {
    uint64_t m = 0;
#define PA_MARK(tg) do { unsigned _tg = (unsigned)(tg); if (_tg < PA_MAX_TARGETS) m |= 1ull << _tg; } while (0)
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int k = 0; k < PA_LIVE_MAX; k++)
            if (inst->pa_live[t][k].used) PA_MARK(inst->pa_live[t][k].target);
    for (int i = 0; i < PA_MAX_ENTRIES; i++)
        if (inst->pa_entries[i].used) PA_MARK(inst->pa_entries[i].target);
    m |= song_lane_targets(inst);
    if (inst->undo_valid)
        for (int s = 0; s < (int)inst->undo_clip_count && s < UNDO_MAX_CLIPS; s++)
            for (int k = 0; k < (int)inst->undo_pa_count[s] && k < PA_UNDO_ENTRIES; k++)
                PA_MARK(inst->undo_pa[s][k].target);
    if (inst->redo_valid)
        for (int s = 0; s < (int)inst->redo_clip_count && s < UNDO_MAX_CLIPS; s++)
            for (int k = 0; k < (int)inst->redo_pa_count[s] && k < PA_UNDO_ENTRIES; k++)
                PA_MARK(inst->redo_pa[s][k].target);
    if (inst->drum_undo_valid)
        for (int k = 0; k < (int)inst->drum_undo_pa_count && k < PA_UNDO_ENTRIES; k++)
            PA_MARK(inst->drum_undo_pa[k].target);
    if (inst->drum_redo_valid)
        for (int k = 0; k < (int)inst->drum_redo_pa_count && k < PA_UNDO_ENTRIES; k++)
            PA_MARK(inst->drum_redo_pa[k].target);
#undef PA_MARK
    return m;
}

/* Free every target name nothing refers to (pa_referenced_mask). The table used
 * to grow for the life of the project: a session of recording, clearing and
 * re-recording different parameters filled its 64 slots and every NEW
 * parameter was then refused, project-wide — the "automation isn't being
 * recorded, sometimes it works" of 2026-09-05. Caller holds the writer lock. */
static void pa_targets_gc(seq8_instance_t *inst) {
    uint64_t held = pa_referenced_mask(inst);
    for (int t = 0; t < PA_MAX_TARGETS; t++)
        if (inst->pa_targets[t][0] && !((held >> t) & 1u)) inst->pa_targets[t][0] = '\0';
}

/* A ZOMBIE is a retired lane: used, no points, its release already served —
 * kept only so a later automation of the same target knows its rest. When the
 * pool is full a zombie is the one thing worth evicting: nothing lists,
 * plays or serializes it. Its target may then be unreferenced; gc it. */
static int pa_target_referenced(const seq8_instance_t *inst, int target) {
    if (target < 0 || target >= PA_MAX_TARGETS) return 0;
    return (int)((pa_referenced_mask(inst) >> target) & 1u);
}

/* `keep` is the target the caller is about to give the freed slot — interned a
 * moment ago with no entry yet, so a blanket gc would free its name. Only the
 * zombie's own target is reconsidered. */
static pa_entry_t *pa_evict_zombie(seq8_instance_t *inst, int keep) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || e->count || (e->flags & PA_FLAG_KEEP)) continue;   /* a kept lane is not a zombie */
        if (__atomic_load_n(&e->release, __ATOMIC_ACQUIRE)) continue;   /* rest not yet re-asserted */
        if (inst->pg_want[i]) continue;      /* empty because a copy is growing it, not abandoned */
        if (pa_target_in_hand(inst, e->target)) continue;
        int zt = e->target;
        pa_entry_free(inst, e);
        if (zt != keep && zt >= 0 && zt < PA_MAX_TARGETS && !pa_target_referenced(inst, zt))
            inst->pa_targets[zt][0] = '\0';
        return e;
    }
    return NULL;
}

static pa_entry_t *pa_get(seq8_instance_t *inst, int track, int clip, int target) {
    pa_entry_t *e = pa_find(inst, track, clip, target);
    /* A DELETED lane (pa_entry_retire) is held for its resting value, not its
     * "off": nothing lists it, so a write into one starts a lane that plays.
     * Left off, a recording after Mute + touch and Delete + touch was silent. */
    if (e && !pa_entry_live(e)) e->flags |= PA_FLAG_ACTIVE;
    if (e) return e;
    if (target < 0) return NULL;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < PA_MAX_ENTRIES; i++) {
            e = &inst->pa_entries[i];
            if (e->used) continue;
            pa_entry_wipe(e);              /* keeps its points storage (a block, if it kept one) */
            e->used   = 1;
            e->track  = (uint8_t)track;
            e->clip   = (uint8_t)clip;
            e->target = (uint16_t)target;
            /* Wrap: Reset is the default for a NEW lane (Josh, 2026-10-20:
             * "Make reset the default wrap option instead of carry"). A lane
             * loaded from a file keeps its own "f" (pa_parse sets it whole). */
            e->flags  = PA_FLAG_ACTIVE | PA_FLAG_WRAP_RESET;
            pa_key_sync(inst, e);
            return e;
        }
        /* Full: make room by evicting one zombie, then look again. */
        if (pass == 0 && pa_evict_zombie(inst, target)) continue;
        break;
    }
    return NULL;
}

/* Automation is a section of the project state file, so an automation edit is
 * a STATE edit: it must set state_dirty or the deferred save never runs and the
 * work survives only a clean suspend. pa_dirty is kept as the finer-grained
 * signal for JS. */
static void pa_mark_dirty(seq8_instance_t *inst) {
    inst->pa_dirty    = 1;
    inst->state_dirty = 1;
}

static void pa_entry_free(seq8_instance_t *inst, pa_entry_t *e) {
    if (!e) return;
    pa_entry_drop_block(inst, e);
    pa_entry_wipe(e);
    pa_key_sync(inst, e);
}

/* Empty an entry's points but keep it — as a "zombie" that holds the rest
 * value and asks the audio thread to put the parameter back there. Nothing
 * lists, plays or serializes an entry with no points, so the only trace it
 * leaves is that a later automation of the same target already knows its
 * rest. Freeing it outright would strand the parameter wherever the last
 * automation value left it, with no record of where "back" is. */
static void pa_entry_retire(seq8_instance_t *inst, pa_entry_t *e) {
    if (!e) return;
    e->count = 0;
    e->flags &= (uint8_t)~PA_FLAG_KEEP;   /* retired: no longer a kept lane */
    e->loop_len = e->loop_off = e->resolution = e->step_ticks = 0;
    e->last_sent_valid = 0;
    pa_mark_release(inst, e);
}

/* BAKE (P7, 2026-09-04): a clip about to be UNROLLED to a new length keeps
 * its automation aligned by pinning every entry that followed the clip
 * (loop_len == 0) to the PRE-bake window — its start and its length, in lane
 * ticks. The store is per (track, clip) and untouched by clip_init,
 * so this is the whole of "automation survives a bake". SPI thread (the
 * bake runs from set_param): takes the writer lock. */
static void pa_pin_clip_length(seq8_instance_t *inst, int track, int clip,
                               uint32_t old_start, uint32_t old_ticks) {
    if (!old_ticks) return;
    pa_lock(inst);
    pa_write_begin(inst);
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (e->track != track || e->clip != clip || !pa_entry_live(e)) continue;
        if (e->loop_len) continue;                       /* already its own window */
        e->loop_len = old_ticks > PA_TICK_MAX ? PA_TICK_MAX : old_ticks;
        /* The points stay at the ticks they were written on — the OLD loop
         * window's. The bake moves the notes to the clip start and resets the
         * loop start, so the lane's own window has to say where they are. */
        e->loop_off = old_start > PA_TICK_MAX ? PA_TICK_MAX : old_start;
        inst->pa_dirty = 1;
    }
    pa_write_end(inst);
    pa_unlock(inst);
}

static void pa_clear_track_clip(seq8_instance_t *inst, int track, int clip) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == track && e->clip == clip) pa_entry_free(inst, e);
    }
    pa_targets_gc(inst);
}

/* Caller holds the seqlock. */
static void pa_reset_all_locked(seq8_instance_t *inst) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_drop_block(inst, &inst->pa_entries[i]);
        pa_entry_wipe(&inst->pa_entries[i]);
    }
    memset(inst->pa_keys, 0, sizeof(inst->pa_keys));
    memset(inst->pa_targets, 0, sizeof(inst->pa_targets));
    memset(inst->pa_res, 0, sizeof(inst->pa_res));   /* another project's parameters */
    inst->pa_knob_valid = 0;
    memset(inst->pa_defer, 0, sizeof(inst->pa_defer));
    inst->pa_ext_base_valid = 0;     /* pa_extend's base named the old store */
    inst->pa_dirty = 0;
}

static void pa_reset_all(seq8_instance_t *inst) {
    pa_lock(inst);
    pa_write_begin(inst);
    pa_reset_all_locked(inst);
    memset(inst->pa_live, 0, sizeof(inst->pa_live));
    pa_write_end(inst);
    pa_unlock(inst);
}

/* ------------------------------------------------------------------ */
/* Clip operations — automation travels with the clip it belongs to     */

/* Replace the destination clip's automation with a copy of the source's.
 * A clip's automation is part of the clip: copying one and leaving the
 * automation behind gives the copy someone else's parameter moves, and cutting
 * one and leaving it behind strands automation on a clip with no notes. */
/* A target carried ACROSS TRACKS is re-pointed at the destination track's own
 * instrument (Josh, 2026-09-03: a clip copied from track 5 to track 6 played
 * track 5's cutoff from track 6, and the AUTOMATION list showed the stranger).
 * A track's chain slot IS its index under SA (slotIndex(t) == t), so
 * "<st>:…" becomes "<dt>:…" and "seq:<st>:…" becomes "seq:<dt>:…"; MIDI
 * targets (cc:, at) and bus targets name no track and pass through. Returns
 * the destination target id, or -1 when the table is full. */
static int pa_target_retrack(seq8_instance_t *inst, int target, int st, int dt) {
    if (st == dt || target < 0 || target >= PA_MAX_TARGETS) return target;
    const char *src = inst->pa_targets[target];
    char buf[PA_TARGET_LEN];
    char pre[16], seqpre[24];
    snprintf(pre, sizeof pre, "%d:", st);
    snprintf(seqpre, sizeof seqpre, "seq:%d:", st);
    if (!strncmp(src, seqpre, strlen(seqpre)))
        snprintf(buf, sizeof buf, "seq:%d:%s", dt, src + strlen(seqpre));
    else if (!strncmp(src, pre, strlen(pre)) && src[strlen(pre)] && src[strlen(pre)] != ':')
        snprintf(buf, sizeof buf, "%d:%s", dt, src + strlen(pre));
    else
        return target;
    return pa_target_id(inst, buf);
}

/* Clip (t,c)'s automation as one number: every lane's settings and points.
 * A sum of each lane's hash, so the order of the store's entries does not
 * count. The caller holds pa_lock. */
static uint64_t pa_clip_hash(const seq8_instance_t *inst, int t, int c) {
    uint64_t sum = 0;
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || e->track != t || e->clip != c) continue;
        uint64_t h = 1469598103934665603ull;
#define PA_H(x) (h = (h ^ (uint64_t)(x)) * 1099511628211ull)
        PA_H(e->target); PA_H(e->flags); PA_H(e->count); PA_H(e->loop_len); PA_H(e->loop_off);
        PA_H(e->resolution); PA_H(e->step_ticks); PA_H((uint8_t)e->scale_off); PA_H(e->scale_ctr1);
        PA_H(e->rest1);
        for (uint32_t k = 0; k < e->count; k++) { PA_H(e->points[k].tick); PA_H(e->points[k].val); }
#undef PA_H
        sum += h ^ (h >> 29);
    }
    return sum;
}

/* A step whose automation snapshot missed a long lane: may its notes come
 * back alone? Only while the automation of each clip that missed (mask lng
 * over the step's slots, slot i = clip ts[i], cs[i]) is exactly as it was —
 * writes to any other clip do not count. */
static int pa_undo_long_ok(seq8_instance_t *inst, uint32_t lng, uint64_t hash,
                           const uint8_t *ts, const uint8_t *cs, int n) {
    if (!lng) return 1;
    uint64_t sum = 0;
    pa_lock(inst);
    for (int i = 0; i < n && i < 32; i++)
        if ((lng >> i) & 1u) sum += pa_clip_hash(inst, ts[i], cs[i]);
    pa_unlock(inst);
    return sum == hash;
}

/* Can clip (t,c)'s lanes go where a fresh lane is made (512 points)? A lane
 * grown past them cannot be copied there in the SPI thread: a Session copy
 * asks ahead for its room (copy_need / copy_prep, sp_globals_edit.c), song
 * placement waits for it (pa_copy_ready). */
static int pa_clip_fits(const seq8_instance_t *inst, int t, int c) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && e->count > PA_ENTRY_POINTS) return 0;
    }
    return 1;
}

/* Can (st,sc)'s lanes be copied onto (dt,dc) now? A lane past 512 points
 * needs its destination lane grown to hold it first: the lane is made here
 * (empty) and the feeder asked to grow it (pg_want). 1 = ready; 0 = not yet;
 * -1 = a growth was refused (the song's memory). SPI thread. */
static int pa_copy_ready(seq8_instance_t *inst, int st, int sc, int dt, int dc) {
    if (st == dt && sc == dc) return 1;
    int ready = 1;
    pa_lock(inst);
    pa_write_begin(inst);
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || e->track != st || e->clip != sc || e->count <= PA_ENTRY_POINTS) continue;
        int tgt = pa_target_retrack(inst, e->target, st, dt);
        if (tgt < 0) continue;                       /* the copy says so (PA_FULL_TARGETS) */
        pa_entry_t *n = pa_get(inst, dt, dc, tgt);
        if (!n) continue;                            /* ...and PA_FULL_ENTRIES */
        const int ni = (int)(n - inst->pa_entries);
        if (n->pcap >= e->count) continue;
        if (inst->pg_refused[ni]) { ready = -1; break; }
        if (inst->pg_want[ni] < e->count) inst->pg_want[ni] = e->count;
        ready = 0;
    }
    pa_write_end(inst);
    pa_unlock(inst);
    return ready;
}

/* pa_copy_ready's question, changing nothing: does every lane of (st,sc)
 * past 512 points have a destination lane on (dt,dc) grown as far? */
static int pa_copy_fits(seq8_instance_t *inst, int st, int sc, int dt, int dc) {
    if (st == dt && sc == dc) return 1;
    int fits = 1;
    pa_lock(inst);
    for (int i = 0; i < PA_MAX_ENTRIES && fits; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || e->track != st || e->clip != sc || e->count <= PA_ENTRY_POINTS) continue;
        const pa_entry_t *n = pa_find(inst, dt, dc, pa_target_retrack(inst, e->target, st, dt));
        if (!n || n->pcap < e->count) fits = 0;
    }
    pa_unlock(inst);
    return fits;
}

/* Copy (st,sc)'s lanes onto (dt,dc), replacing its lanes. A destination lane
 * of the same target is reused (it may have been grown for this copy); the
 * others go. A lane that does not fit its destination is not copied (and
 * pa_move_clip leaves it on the source); song copies wait for room first
 * (pa_copy_ready), a Session copy asks ahead for it (copy_prep). */
static void pa_copy_clip(seq8_instance_t *inst, int st, int sc, int dt, int dc) {
    if (st == dt && sc == dc) return;
    pa_lock(inst);
    pa_write_begin(inst);
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {      /* the destination's lanes no source lane replaces */
        pa_entry_t *d = &inst->pa_entries[i];
        if (!d->used || d->track != dt || d->clip != dc) continue;
        int keep = 0;
        for (int k = 0; k < PA_MAX_ENTRIES && !keep; k++) {
            const pa_entry_t *e = &inst->pa_entries[k];
            if (e->used && e->track == st && e->clip == sc && pa_target_retrack(inst, e->target, st, dt) == d->target) keep = 1;
        }
        if (!keep) pa_entry_free(inst, d);
    }
    pa_targets_gc(inst);                             /* the freed lanes' names: room for the copy's */
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || e->track != st || e->clip != sc) continue;
        int tgt = pa_target_retrack(inst, e->target, st, dt);
        if (tgt < 0) { inst->pa_store_full = PA_FULL_TARGETS; break; }
        pa_entry_t *n = pa_get(inst, dt, dc, tgt);
        if (!n) { inst->pa_store_full = PA_FULL_ENTRIES; break; }   /* pool exhausted: say so */
        if (!pa_entry_copy(n, e)) {                  /* a long lane, its destination not grown */
            inst->pa_store_full = PA_FULL_POINTS;
            if (!n->count) pa_entry_free(inst, n);
            continue;
        }
        inst->pg_want[n - inst->pa_entries] = 0;
        n->track  = (uint8_t)dt;
        n->clip   = (uint8_t)dc;
        n->target = (uint16_t)tgt;                    /* re-pointed across tracks */
        n->last_sent_valid = 0;   /* the SOURCE was sent; this copy's target may sit anywhere */
        /* A new entry allocated here carries track dt, so the loop's own filter
         * excludes it — the copy cannot feed on itself. */
    }
    pa_targets_gc(inst);
    pa_write_end(inst);
    pa_unlock(inst);
    pa_mark_dirty(inst);
}

static void pa_move_clip(seq8_instance_t *inst, int st, int sc, int dt, int dc) {
    if (st == dt && sc == dc) return;
    pa_copy_clip(inst, st, sc, dt, dc);
    pa_lock(inst);
    pa_write_begin(inst);
    /* The source's lanes go, copied or not: the callers empty the source clip,
     * and a lane left behind would play under whatever is written there next.
     * (A clip with a lane too long to copy is refused before it gets here.) */
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == st && e->clip == sc) pa_entry_free(inst, e);
    }
    pa_targets_gc(inst);
    pa_write_end(inst);
    pa_unlock(inst);
    pa_mark_dirty(inst);
}

/* ------------------------------------------------------------------ */
/* Undo snapshots                                                       */
/*                                                                      */
/* Undo already snapshots a clip's notes and its old-style automation.   */
/* Without automation here, undoing a cut would restore the notes and    */
/* leave the automation destroyed — the destructive half of the          */
/* operation would be the half that could not be taken back.             */
/*                                                                      */
/* A slot holds up to PA_UNDO_ENTRIES automated parameters for one clip. */
/* A clip carrying more than that is not partially captured: the slot is */
/* marked as not covering automation, and the restore then leaves        */
/* automation alone rather than reinstating some of it and dropping the  */
/* rest. Restoring a subset is worse than restoring none, because it     */
/* looks like it worked.                                                 */

/* ---- lanes past 512 points in Undo: the lane Undo blocks (lub_*) ---- */

/* Which side and slot of the lane Undo blocks a snapshot array is. */
static int lub_where(const seq8_instance_t *inst, const pa_entry_t *dst, int *slot) {
    if (dst == inst->drum_undo_pa) { *slot = LUB_DRUM; return 0; }
    if (dst == inst->drum_redo_pa) { *slot = LUB_DRUM; return 1; }
    if (dst >= &inst->redo_pa[0][0] && dst < &inst->redo_pa[0][0] + UNDO_MAX_CLIPS * PA_UNDO_ENTRIES) {
        *slot = (int)((dst - &inst->redo_pa[0][0]) / PA_UNDO_ENTRIES);
        return 1;
    }
    *slot = (int)((dst - &inst->undo_pa[0][0]) / PA_UNDO_ENTRIES);
    return 0;
}
/* The snapshot entries of a slot, unbound from their blocks: back on their
 * own 512 points (the blocks stay the slot's). */
static void lub_unbind(pa_entry_t *dst) {
    for (int k = 0; k < PA_UNDO_ENTRIES; k++) if (dst[k].pblk) pa_entry_inline(&dst[k]);
}
/* Snapshot entry d to hold `need` points: on a block of its slot no other
 * entry of the slot is on. 0 = none ready. */
static int lub_bind(seq8_instance_t *inst, pa_entry_t *dst, pa_entry_t *d, uint32_t need) {
    int slot;
    const int side = lub_where(inst, dst, &slot);
    if (__atomic_load_n(&inst->lub_drop, __ATOMIC_ACQUIRE)) return 0;
    for (int j = 0; j < PA_UNDO_ENTRIES; j++) {
        void *b = __atomic_load_n(&inst->lub_blk[side][slot][j], __ATOMIC_ACQUIRE);
        const uint32_t cap = b ? __atomic_load_n(&inst->lub_cap[side][slot][j], __ATOMIC_ACQUIRE) : 0;
        if (!b || cap < need) continue;
        int taken = 0;
        for (int k = 0; k < PA_UNDO_ENTRIES && !taken; k++) taken = dst[k].pblk == b;
        if (taken) continue;
        d->pblk = b;
        d->points = (pa_point_t *)((char *)b + g_cb_pg);
        d->pcap = cap;
        return 1;
    }
    return 0;
}
/* A restore handed block b to a live lane: it is the slot's no more; nb
 * (cap ncap, or none) takes its place, the feeder growing it as wanted. */
static int lub_swap(seq8_instance_t *inst, const void *b, void *nb, uint32_t ncap) {
    for (int i = 0; i < 2; i++)
        for (int s = 0; s < LUB_SLOTS; s++)
            for (int j = 0; j < PA_UNDO_ENTRIES; j++)
                if (inst->lub_blk[i][s][j] == b) {
                    __atomic_store_n(&inst->lub_cap[i][s][j], 0, __ATOMIC_RELEASE);
                    __atomic_store_n(&inst->lub_blk[i][s][j], nb, __ATOMIC_RELEASE);
                    __atomic_store_n(&inst->lub_cap[i][s][j], nb ? ncap : 0, __ATOMIC_RELEASE);
                    return 1;
                }
    return 0;
}
/* The largest spare block (pa_spare), taken from the pool. NULL: none. */
static void *pa_spare_take(seq8_instance_t *inst, uint32_t *cap) {
    int best = -1;
    for (int k = 0; k < inst->pa_spare_n; k++)
        if (best < 0 || inst->pa_spare_cap[k] > inst->pa_spare_cap[best]) best = k;
    if (best < 0) return NULL;
    void *b = inst->pa_spare[best];
    *cap = inst->pa_spare_cap[best];
    inst->pa_spare[best] = inst->pa_spare[--inst->pa_spare_n];
    inst->pa_spare_cap[best] = inst->pa_spare_cap[inst->pa_spare_n];
    return b;
}
/* Before an Undo or Redo writes back the lanes of n clips: clear them all
 * first, keeping their blocks, so each long lane written back (on its
 * snapshot's block) leaves its Undo slot one of them, ready for the next
 * step. Only when the restore will run (no slot partial). */
static void pa_undo_restore_begin(seq8_instance_t *inst, const uint8_t *tracks, const uint8_t *clips,
                                  int n, int partial) {
    if (partial) return;
    pa_lock(inst);
    pa_write_begin(inst);
    inst->pa_spare_on = 1;
    for (int i = 0; i < n; i++) pa_clear_track_clip(inst, tracks[i], clips[i]);
    inst->pa_spare_on = 0;
    pa_write_end(inst);
    pa_unlock(inst);
}
/* ...and after (the next block, cp_step): the blocks no lane took go to the
 * feeder (a full ring: kept for the block after). */
static void pa_undo_restore_end(seq8_instance_t *inst) {
    while (inst->pa_spare_n && cb_rel_push(inst, inst->pa_spare[inst->pa_spare_n - 1])) inst->pa_spare_n--;
}
/* Does a valid step hold a lane snapshot on a block in slot s? */
static int lub_slot_held(const seq8_instance_t *inst, int s) {
    const pa_entry_t *u, *r;
    int uv, rv;
    if (s == LUB_DRUM) { u = inst->drum_undo_pa; r = inst->drum_redo_pa; uv = inst->drum_undo_valid; rv = inst->drum_redo_valid; }
    else {
        u = inst->undo_pa[s]; r = inst->redo_pa[s];
        uv = inst->undo_valid && s < inst->undo_clip_count;
        rv = inst->redo_valid && s < inst->redo_clip_count;
    }
    for (int k = 0; k < PA_UNDO_ENTRIES; k++)
        if ((uv && u[k].pblk) || (rv && r[k].pblk)) return 1;
    return 0;
}
/* How many lanes past 512 points the clip with the most has, and the most
 * points any of them can hold. */
static void lub_sizes(const seq8_instance_t *inst, uint32_t *most, uint32_t *longest) {
    uint8_t per[NUM_TRACKS][CLIP_SLOTS];
    *most = 0; *longest = 0;
    memset(per, 0, sizeof per);
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (!__atomic_load_n(&e->used, __ATOMIC_ACQUIRE)) continue;
        const uint32_t pc = __atomic_load_n(&e->pcap, __ATOMIC_ACQUIRE);
        if (pc <= PA_ENTRY_POINTS || e->track >= NUM_TRACKS || e->clip >= CLIP_SLOTS) continue;
        if (pc > *longest) *longest = pc;
        if (++per[e->track][e->clip] > *most) *most = per[e->track][e->clip];
    }
    if (*most > PA_UNDO_ENTRIES) *most = PA_UNDO_ENTRIES;
}
/* FEEDER: free what the SPI thread let go (lub_drop), then commit slot 0 and
 * the drum slot ahead, the other slots as asked. */
static cb_memo_t g_memo_lub;
static void lub_service(seq8_instance_t *inst) {
    if (__atomic_load_n(&inst->lub_drop, __ATOMIC_ACQUIRE)) {
        for (int i = 0; i < 2; i++)
            for (int s = 0; s < LUB_SLOTS; s++)
                for (int j = 0; j < PA_UNDO_ENTRIES; j++) {
                    cb_free(inst->lub_blk[i][s][j]);
                    __atomic_store_n(&inst->lub_cap[i][s][j], 0, __ATOMIC_RELEASE);
                    __atomic_store_n(&inst->lub_blk[i][s][j], NULL, __ATOMIC_RELEASE);
                }
        __atomic_store_n(&inst->lub_drop, 0, __ATOMIC_RELEASE);
    }
    uint32_t most, longest;
    lub_sizes(inst, &most, &longest);
    for (int s = 0; s < LUB_SLOTS && cb_retry_ok(&g_memo_lub); s++) {
        uint32_t n = most, cap = longest;
        if (s && s != LUB_DRUM) {
            n = __atomic_load_n(&inst->lub_want_n[s], __ATOMIC_ACQUIRE);
            cap = __atomic_load_n(&inst->lub_want_cap[s], __ATOMIC_ACQUIRE);
        }
        if (cap <= PA_ENTRY_POINTS) continue;
        for (int i = 0; i < 2; i++)
            for (uint32_t j = 0; j < n && cb_retry_ok(&g_memo_lub); j++) {
                if (__atomic_load_n(&inst->lub_cap[i][s][j], __ATOMIC_RELAXED) >= cap) continue;
                void *b = inst->lub_blk[i][s][j];
                if (!b && !(b = pb_reserve())) return;
                if (!pb_commit(b, cap)) { if (!inst->lub_blk[i][s][j]) cb_free(b); cb_note_result(&g_memo_lub, 0); return; }
                cb_note_result(&g_memo_lub, 1);
                __atomic_store_n(&inst->lub_blk[i][s][j], b, __ATOMIC_RELEASE);
                __atomic_store_n(&inst->lub_cap[i][s][j], cap, __ATOMIC_RELEASE);
            }
    }
}
/* SPI thread, each block: no long lane left, or blocks past what the lanes
 * and the preps want, and no step holding one — all of them let go (the
 * feeder makes again what is wanted). Snapshots on them go back to their
 * own points first. */
static void lub_check(seq8_instance_t *inst) {
    if (__atomic_load_n(&inst->lub_drop, __ATOMIC_ACQUIRE)) return;
    uint32_t most, longest;
    int any = 0, over = 0;
    lub_sizes(inst, &most, &longest);
    for (int s = 0; s < LUB_SLOTS; s++) {
        uint32_t n = most, cap = longest > PA_ENTRY_POINTS ? longest : 0;
        if (s && s != LUB_DRUM) { n = inst->lub_want_n[s]; cap = inst->lub_want_cap[s] > PA_ENTRY_POINTS ? inst->lub_want_cap[s] : 0; }
        for (int i = 0; i < 2; i++)
            for (int j = 0; j < PA_UNDO_ENTRIES; j++) {
                if (!inst->lub_blk[i][s][j]) continue;
                any = 1;
                if ((uint32_t)j >= n || !cap || inst->lub_cap[i][s][j] > cap) over = 1;
            }
    }
    if (!any || !over) return;
    for (int s = 0; s < LUB_SLOTS; s++) if (lub_slot_held(inst, s)) return;
    for (int s = 0; s < UNDO_MAX_CLIPS; s++) { lub_unbind(inst->undo_pa[s]); lub_unbind(inst->redo_pa[s]); }
    lub_unbind(inst->drum_undo_pa); lub_unbind(inst->drum_redo_pa);
    __atomic_store_n(&inst->lub_drop, 1, __ATOMIC_RELEASE);
}

/* Clip (t,c)'s lanes past 512 points: how many (at most an Undo slot's
 * entries), and the most points one holds. */
static void pa_long_lanes(const seq8_instance_t *inst, int t, int c, uint32_t *n, uint32_t *most) {
    *n = 0; *most = 0;
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || e->track != t || e->clip != c || e->count <= PA_ENTRY_POINTS) continue;
        if (*n < PA_UNDO_ENTRIES) (*n)++;
        if (e->count > *most) *most = e->count;
    }
}

/* SPI thread: is an Undo step's room made — slots [0, ns), each on both
 * sides, sized for what it will hold: need[k] steps of a grown clip (0 or
 * 256: none), and lane_n[k] lanes past 512 points, lane_cap[k] at most?
 * Slot 0 is sized ahead; past it, `ask` asks the feeder (ub_want,
 * lub_want). `lslot` >= 0: every slot's lanes go in that lane slot instead
 * (a drum clip's own step: sized ahead). 1 yes, 0 not yet, -1 refused (the
 * song's memory). */
static int undo_slots_room(seq8_instance_t *inst, int ns, const uint32_t *need, const uint32_t *lane_n,
                           const uint32_t *lane_cap, int ask, int lslot) {
    const int drop = __atomic_load_n(&inst->ub_drop, __ATOMIC_ACQUIRE);
    const int ldrop = __atomic_load_n(&inst->lub_drop, __ATOMIC_ACQUIRE);
    int res = 1;
    for (int k = 0; k < ns; k++) {
        if (lane_n[k] && lane_cap[k] > PA_ENTRY_POINTS) {   /* its long lanes' Undo blocks */
            if (k && ask && lslot < 0) {
                if (inst->lub_want_n[k] < lane_n[k]) inst->lub_want_n[k] = (uint8_t)lane_n[k];
                if (inst->lub_want_cap[k] < lane_cap[k]) inst->lub_want_cap[k] = lane_cap[k];
            }
            const int ks = lslot >= 0 ? lslot : k;
            for (int i = 0; i < 2; i++)
                for (uint32_t j = 0; j < lane_n[k]; j++)
                    if (ldrop || __atomic_load_n(&inst->lub_cap[i][ks][j], __ATOMIC_ACQUIRE) < lane_cap[k]) {
                        if (!cb_retry_ok(&g_memo_lub)) return -1;
                        res = 0;
                    }
        }
        if (need[k] <= SEQ_STEPS) continue;
        if (k && ask && inst->ub_want[k] < need[k]) inst->ub_want[k] = need[k];
        if (drop || __atomic_load_n(&inst->ub_cap[0][k], __ATOMIC_ACQUIRE) < need[k]
                 || __atomic_load_n(&inst->ub_cap[1][k], __ATOMIC_ACQUIRE) < need[k]) {
            if (!cb_retry_ok(&g_memo_ub)) return -1;
            res = 0;
        }
    }
    return res;
}

static void pa_undo_capture(seq8_instance_t *inst, pa_entry_t *dst, uint8_t *count,
                            uint8_t *partial, int t, int c) {
    int n = 0;
    *partial = 0;
    lub_unbind(dst);                     /* this step's: bound below as its lanes need */
    pa_lock(inst);                       /* a reader, but the latch may be writing */
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || e->track != t || e->clip != c) continue;
        if (n >= PA_UNDO_ENTRIES) { *partial = 1; break; }
        if (e->count > PA_ENTRY_POINTS) (void)lub_bind(inst, dst, &dst[n], e->count);   /* a long lane: on a block */
        if (!pa_entry_copy(&dst[n], e)) {
            /* a long lane and no block ready for it. The whole step is
             * refused (undo_bad / redo_bad), never the notes back without it. */
            *partial = 1;
            {   /* which step and slot: its notes may come back alone only
                 * while this clip's automation is as it is now (pa_undo_long_ok) */
                const uint64_t hc = pa_clip_hash(inst, t, c);
                if (dst >= &inst->redo_pa[0][0] && dst < &inst->redo_pa[0][0] + UNDO_MAX_CLIPS * PA_UNDO_ENTRIES) {
                    const int s = (int)((dst - &inst->redo_pa[0][0]) / PA_UNDO_ENTRIES);
                    if (!((inst->redo_pa_long >> s) & 1u)) { inst->redo_pa_long |= 1u << s; inst->redo_pa_seq += hc; }
                }
                else if (dst == inst->drum_undo_pa) { inst->dundo_pa_long = 1; inst->dundo_pa_seq = hc; }
                else if (dst == inst->drum_redo_pa) { inst->dredo_pa_long = 1; inst->dredo_pa_seq = hc; }
                else if (dst >= &inst->undo_pa[0][0] && dst < &inst->undo_pa[0][0] + UNDO_MAX_CLIPS * PA_UNDO_ENTRIES) {
                    const int s = (int)((dst - &inst->undo_pa[0][0]) / PA_UNDO_ENTRIES);
                    if (!((inst->undo_pa_long >> s) & 1u)) { inst->undo_pa_long |= 1u << s; inst->undo_pa_seq += hc; }
                }
            }
            break;
        }
        n++;
    }
    pa_unlock(inst);
    *count = (uint8_t)(*partial ? 0 : n);
}

/* True when any slot in this operation could not be captured whole. */
static int pa_undo_any_partial(const uint8_t *partial, int count) {
    for (int i = 0; i < count; i++) if (partial[i]) return 1;
    return 0;
}

static void pa_undo_restore(seq8_instance_t *inst, pa_entry_t *src, uint8_t count,
                            uint8_t partial, int t, int c) {
    if (partial) return;                 /* see above: none, rather than some */
    pa_lock(inst);
    pa_write_begin(inst);
    inst->pa_spare_on = 1;
    pa_clear_track_clip(inst, t, c);
    inst->pa_spare_on = 0;
    for (int i = 0; i < count; i++) {
        pa_entry_t *n = pa_get(inst, t, c, src[i].target);
        if (!n) { inst->pa_store_full = PA_FULL_ENTRIES; break; }
        if (!pa_entry_copy(n, &src[i])) {
            /* a long lane: the snapshot's block becomes the lane's, and the
             * slot takes the largest block a cleared lane left in its place
             * (none: the feeder makes one; too small: grows it) */
            if (!src[i].pblk || src[i].count > src[i].pcap) { inst->pa_store_full = PA_FULL_POINTS; break; }
            void *b = src[i].pblk;
            pa_entry_drop_block(inst, n);
            {
                uint32_t ncap = 0;
                void *nb = pa_spare_take(inst, &ncap);
                if (!lub_swap(inst, b, nb, ncap) && nb) {     /* (not a slot's: the spare back) */
                    inst->pa_spare[inst->pa_spare_n] = nb;
                    inst->pa_spare_cap[inst->pa_spare_n++] = ncap;
                }
            }
            pa_point_t *pts = src[i].points;
            const uint32_t cap = src[i].pcap;
            pa_entry_inline(&src[i]);
            memcpy(n, &src[i], offsetof(pa_entry_t, points));
            src[i].count = 0;                         /* (the step is spent: never read again) */
            n->pblk = b;
            n->pcap = cap;
            __atomic_store_n(&n->points, pts, __ATOMIC_RELEASE);
        }
        n->track = (uint8_t)t;
        n->clip  = (uint8_t)c;
        n->last_sent_valid = 0;   /* snapshot-time "sent" says nothing about now */
    }
    pa_write_end(inst);
    pa_unlock(inst);
    pa_mark_dirty(inst);
}

/* ------------------------------------------------------------------ */
/* Point writes                                                        */

/* JUMP PAIRS. A lane is one envelope of points that glide into each other; a
 * hard edge — the step into or out of a punched run — is TWO points on one
 * tick: the first is the value just before that moment, the second the value
 * from it on. So a tick holds at most two points, in that order, and every
 * write below keeps it that way. */

/* First index with points[i].tick >= t. */
static int pa_lower_bound(const pa_entry_t *e, uint32_t t) {
    int lo = 0, hi = e->count;
    while (lo < hi) { int mid = (lo + hi) / 2; if (e->points[mid].tick < t) lo = mid + 1; else hi = mid; }
    return lo;
}

/* First index with points[i].tick > t. */
static int pa_upper_bound(const pa_entry_t *e, uint32_t t) {
    int lo = 0, hi = e->count;
    while (lo < hi) { int mid = (lo + hi) / 2; if (e->points[mid].tick <= t) lo = mid + 1; else hi = mid; }
    return lo;
}

/* How many points sit on tick `t` (0, 1 or 2); *i0 = the first of them. */
static int pa_at(const pa_entry_t *e, uint32_t t, int *i0) {
    int lo = pa_lower_bound(e, t), hi = pa_upper_bound(e, t);
    if (i0) *i0 = lo;
    return hi - lo;
}

static int pa_insert_at(pa_entry_t *e, int i, uint32_t tick, uint16_t val) {
    if (e->count >= e->pcap) return 0;
    memmove(&e->points[i + 1], &e->points[i], (size_t)(e->count - i) * sizeof(pa_point_t));
    e->points[i].tick = tick;
    e->points[i].val  = val > PA_VAL_MAX ? PA_VAL_MAX : val;
    e->count++;
    return 1;
}

static void pa_remove_at(pa_entry_t *e, int i, int n) {
    if (n <= 0) return;
    memmove(&e->points[i], &e->points[i + n], (size_t)(e->count - i - n) * sizeof(pa_point_t));
    e->count = (uint16_t)(e->count - n);
}

/* ONE point at `tick`: whatever was there (a point or a pair) is replaced.
 * Returns 1 on success, 0 when the entry is full. */
static int pa_set_point(pa_entry_t *e, uint32_t tick, uint16_t val) {
    if (!e) return 0;
    if (val > PA_VAL_MAX) val = PA_VAL_MAX;
    int i0, n = pa_at(e, tick, &i0);
    if (n) { pa_remove_at(e, i0 + 1, n - 1); e->points[i0].val = val; return 1; }
    return pa_insert_at(e, i0, tick, val);
}

/* A JUMP at `tick`: exactly two points there, `before` then `from`. Equal
 * values need no jump and collapse to one point. */
static int pa_set_pair(pa_entry_t *e, uint32_t tick, uint16_t before, uint16_t from) {
    if (!e) return 0;
    if (before > PA_VAL_MAX) before = PA_VAL_MAX;
    if (from > PA_VAL_MAX) from = PA_VAL_MAX;
    if (before == from) return pa_set_point(e, tick, from);
    int i0, n = pa_at(e, tick, &i0);
    if (n == 0 && e->count + 2 > e->pcap) return 0;
    if (n == 0) { pa_insert_at(e, i0, tick, from); return pa_insert_at(e, i0, tick, before); }
    if (n == 1 && !pa_insert_at(e, i0 + 1, tick, from)) return 0;
    e->points[i0].val = before;
    e->points[i0 + 1].val = from;
    return 1;
}

/* One HALF of the tick's pair: the value just before `tick` (first) or the
 * value from it on (second). A lone point already there becomes the other
 * half; an existing pair keeps its other half. */
static int pa_set_first(pa_entry_t *e, uint32_t tick, uint16_t val) {
    int i0, n = pa_at(e, tick, &i0);
    if (n == 0) return pa_set_point(e, tick, val);
    return pa_set_pair(e, tick, val, e->points[i0 + n - 1].val);
}
static int pa_set_second(pa_entry_t *e, uint32_t tick, uint16_t val) {
    int i0, n = pa_at(e, tick, &i0);
    if (n == 0) return pa_set_point(e, tick, val);
    return pa_set_pair(e, tick, e->points[i0].val, val);
}

/* Linear value at `t` on the span (ta, va) → (tb, vb), in 64-bit ticks so a
 * span reaching back across the wrap (ta < 0) is exact. */
static uint16_t pa_lerp(int64_t ta, uint16_t va, int64_t tb, uint16_t vb, int64_t t) {
    if (tb <= ta) return va;
    int64_t v = (int64_t)va + ((int64_t)vb - (int64_t)va) * (t - ta) / (tb - ta);
    return (uint16_t)(v < 0 ? 0 : v > PA_VAL_MAX ? PA_VAL_MAX : v);
}

/* Defined further down the TU (seq8.c, with the export): the window a lane
 * plays in. Pure arithmetic over the track — callable from either thread. */
static int pa_export_window(const seq8_track_t *tr, const pa_entry_t *e,
                            uint32_t *ws, uint32_t *wl, uint32_t *step_ticks);

/* THE START POINT. A lane's envelope begins where the parameter was before
 * any automation: when a lane gets its first point, a point at its window
 * start carrying the parameter's RESTING value (pa_knob) — stored as the raw
 * value that PLAYS as it through the lane's Scale. A resting value never
 * recorded falls back to `fallback` (the first point's own value: a flat
 * lead-in). Nothing to do on a lane that has points. Returns 0 when full. */
static int pa_start_point(const seq8_instance_t *inst, const seq8_track_t *tr,
                          pa_entry_t *e, uint16_t fallback) {
    if (e->count) return 1;
    uint32_t ws = 0, wl = 0, st = 0;
    if (!pa_export_window(tr, e, &ws, &wl, &st) || !wl || ws > PA_TICK_MAX) return 1;
    const uint16_t v = (e->target < PA_MAX_TARGETS && ((inst->pa_knob_valid >> e->target) & 1u))
                     ? pa_unscaled(e, inst->pa_knob[e->target]) : fallback;
    return pa_set_point(e, ws, v);
}

/* STEP OWNERSHIP. Editing works on whole steps: a step [from, to] owns every
 * point inside it — except on its boundaries, where a jump pair is split: the
 * FIRST of a pair belongs to the step that ends there (it is that step's value
 * arriving), the SECOND to the step that starts there. So a step owns the
 * single point or the second of the pair at `from`, everything in (from, to],
 * and the first of a pair at `after` (the tick after it, wrapped to the
 * window start by the caller). Removing them never spills into a neighbour. */
static void pa_clear_owned(pa_entry_t *e, uint32_t from, uint32_t to, uint32_t after) {
    int i0, n;
    if (to > from) {
        int a = pa_upper_bound(e, from), b = pa_upper_bound(e, to);
        pa_remove_at(e, a, b - a);
    }
    n = pa_at(e, from, &i0);
    if (n) pa_remove_at(e, i0 + n - 1, 1);
    if ((after > to || after < from) && pa_at(e, after, &i0) == 2) pa_remove_at(e, i0, 1);
}

/* A lone point at `t` that the envelope would pass through anyway — on the
 * line between its neighbours (±1), or for a stepped target equal to the value
 * before it — is dropped: sound-identical, and it is what a deleted punch
 * leaves behind (its edges sat on the envelope it was punched into). */
static void pa_sweep_redundant(pa_entry_t *e, uint32_t t, int stepped) {
    int i0;
    if (pa_at(e, t, &i0) != 1 || i0 == 0 || i0 + 1 >= e->count) return;
    const pa_point_t *a = &e->points[i0 - 1], *m = &e->points[i0], *b = &e->points[i0 + 1];
    if (a->tick == m->tick || b->tick == m->tick) return;
    int line = stepped ? a->val : pa_lerp(a->tick, a->val, b->tick, b->val, m->tick);
    if (m->val - line <= 1 && line - m->val <= 1) pa_remove_at(e, i0, 1);
}

/* Remove every point in [from, to] inclusive. */
static void pa_clear_range(pa_entry_t *e, uint32_t from, uint32_t to) {
    if (!e || !e->count) return;
    int w = 0;
    for (int r = 0; r < e->count; r++) {
        if (e->points[r].tick >= from && e->points[r].tick <= to) continue;
        e->points[w++] = e->points[r];
    }
    e->count = (uint16_t)w;
}

/* ------------------------------------------------------------------ */
/* Evaluation, v1 (the pav:1 lane rules: Smooth / Punch / resting value).
 * Kept ONLY so a pav:1 project can be converted to sound the same under the
 * envelope model (pa_migrate_v1); nothing plays through these any more. */

/* Value of `e` at clip tick `ct`. Stepped-hold by default: a point holds until
 * the next one, which is also what makes a p-lock last until the next point.
 * With PA_FLAG_SMOOTH, interpolate linearly between neighbours instead.
 * Returns 0 when the entry defines nothing at all (no points). */
static int pa_v1_eval(const pa_entry_t *e, uint32_t ct, uint16_t *out) {
    if (!e || !e->count) return 0;
    /* Before the first point, the first point's value holds — the parameter
     * has a defined automation value everywhere once it has any. */
    if (ct <= e->points[0].tick) { *out = e->points[0].val; return 1; }
    if (ct >= e->points[e->count - 1].tick) { *out = e->points[e->count - 1].val; return 1; }

    int lo = 0, hi = e->count - 1;
    while (lo + 1 < hi) {                  /* last index with tick <= ct */
        int mid = (lo + hi) / 2;
        if (e->points[mid].tick <= ct) lo = mid; else hi = mid;
    }
    const pa_point_t *a = &e->points[lo];
    const pa_point_t *b = &e->points[lo + 1];
    if (!(e->flags & PA_FLAG_SMOOTH) || b->tick == a->tick) { *out = a->val; return 1; }
    uint32_t span = (uint32_t)(b->tick - a->tick);
    uint32_t into = ct - a->tick;
    int32_t  diff = (int32_t)b->val - (int32_t)a->val;
    *out = (uint16_t)((int32_t)a->val + (diff * (int32_t)into) / (int32_t)span);
    return 1;
}

/* The clip tick an entry is evaluated at. Normally the clip's own playhead;
 * an entry carrying its own loop window wraps inside that window instead.
 * loop_len == 0 (every entry in v1) means "follow the clip" and returns ct
 * unchanged, so this costs one compare until the feature is surfaced. */
/* THE RATE (Josh, 2026-09-03: "automation can be sped up or slowed down,
 * loop length adjusting accordingly", /16 to x16). `resolution` is a CODE:
 * 0 = unset (x1, the v1 files), else 1..9 = 2^(code-5): 1 = /16 … 5 = x1 …
 * 9 = x16. The lane clock is the clip clock scaled by it; the window is in
 * LANE ticks (loop_len, or the clip's length), so a lane at /2 spans two
 * clip cycles and one at x2 loops twice per clip — which is why the clock
 * needs the CYCLE count and not only the wrapped clip tick. */
#define PA_RATE_UNITY 5
static void pa_rate(uint16_t code, uint32_t *mul, uint32_t *div) {
    int c = (code >= 1 && code <= 9) ? (int)code : PA_RATE_UNITY;
    *mul = c >= PA_RATE_UNITY ? (1u << (c - PA_RATE_UNITY)) : 1u;
    *div = c <  PA_RATE_UNITY ? (1u << (PA_RATE_UNITY - c)) : 1u;
}
static uint32_t pa_entry_tick(const pa_entry_t *e, uint32_t ct, uint32_t clip_ticks, uint32_t cycle) {
    if (!e) return ct;
    if (!e->resolution) {
        /* v1 semantics, byte for byte: no rate, the window inside the clip. */
        if (!e->loop_len) return ct;
        uint32_t win = (uint32_t)e->loop_len;
        if (win > clip_ticks && clip_ticks) win = clip_ticks;
        if (!win) return ct;
        return (uint32_t)e->loop_off + (ct % win);
    }
    uint32_t mul, div;
    pa_rate(e->resolution, &mul, &div);
    uint64_t abs_lane = ((uint64_t)cycle * clip_ticks + ct) * mul / div;
    uint32_t win = e->loop_len ? (uint32_t)e->loop_len : clip_ticks;
    if (!win) return (uint32_t)abs_lane;
    return (uint32_t)e->loop_off + (uint32_t)(abs_lane % win);
}

/* ------------------------------------------------------------------ */
/* THE LOOP WRAP (6b2)                                                  */
/*                                                                      */
/* Josh, 2026-09-11, on the device: "i've got a plock on step 13 turning */
/* reverb mix to ~50, then one on step 14 turning mix to 0. but when the */
/* loop comes back around, it resets back to ~50 even though there's no */
/* p-lock on the first step." pa_eval holds the FIRST point's value     */
/* before the first point, so steps 1-12 replayed step 13 every pass.   */
/*                                                                      */
/* ⭑ RULED: HOLD THE LAST VALUE ACROSS THE WRAP. A lane loops, so the   */
/* point before its first one is its LAST one, a window earlier. Before */
/* a lane's first point it plays its last point's value — every pass,   */
/* the first after Play included; a SMOOTH lane ramps last → first      */
/* across the wrap (and on after its last point toward the next pass's  */
/* first). "Last" means last INSIDE the lane's window: the clip's loop, */
/* or the lane's own Loop / Rate window. Points outside the window never */
/* play, so they are never the value carried round.                     */
/* A lane with no points inside its window keeps pa_eval's old answer.  */

/* The window a lane's evaluated tick lives in — what pa_entry_tick wraps
 * inside. v1 (no rate, no loop): the clip's own loop window. */
static void pa_entry_window(const pa_entry_t *e, uint32_t clip_start, uint32_t clip_ticks,
                            uint32_t *ws, uint32_t *wl) {
    if (!e->resolution && !e->loop_len) { *ws = clip_start; *wl = clip_ticks; return; }
    uint32_t win = e->loop_len ? (uint32_t)e->loop_len : clip_ticks;
    if (!e->resolution && clip_ticks && win > clip_ticks) win = clip_ticks;   /* as pa_entry_tick */
    *ws = (uint32_t)e->loop_off; *wl = win;
}


/* pa_eval with the lane's window known: the wrap rule above.
 *
 * WRAP: RESET (Josh, 2026-09-11: "it should reset to resting value until it
 * hits a point"). Before the lane's first point the parameter sits at its
 * RESTING value — where it is when automation is not playing — and the points
 * take over from there; after the last point the last value holds to the loop
 * end (no ramp across the wrap: the wrap goes back to rest). A lane with no
 * resting value captured falls back to the first point's value.
 * With SMOOTH (Josh, 2026-10-20: "smooth implies that the value never jumps.
 * and on reset it does") the stretch before the first point RAMPS from rest at
 * the window start to what the first point plays — its SCALED value, so the
 * ramp meets the point without a step. The jump back to rest at the loop
 * boundary stays ("reset means reset").
 *
 * Returns 0 = no value, 1 = a lane value, PA_V1_REST = a FINAL value the
 * caller must NOT scale: the resting value (Scale moves the lane's values, and
 * rest is not one of them), or a point on the Reset + Smooth lead-in ramp,
 * whose ends are already the values that play. */
#define PA_V1_REST 2
static int pa_v1_eval_window(const pa_entry_t *e, uint16_t rest, uint32_t t, uint32_t ws, uint32_t wl, uint16_t *out) {
    if (!e || !e->count) return 0;
    if (!wl) return pa_v1_eval(e, t, out);
    int fi = pa_lower_bound(e, ws);
    int li = pa_lower_bound(e, ws + wl) - 1;
    if (fi >= e->count || li < fi) return pa_v1_eval(e, t, out);     /* nothing inside the window */
    const pa_point_t *f = &e->points[fi], *l = &e->points[li];
    if (e->flags & PA_FLAG_WRAP_RESET) {
        if (t < f->tick) {
            if (rest == PA_VAL_UNSET) { *out = f->val; return 1; }
            *out = (e->flags & PA_FLAG_SMOOTH)
                   ? pa_lerp(ws, rest, f->tick, pa_scaled(e, f->val), t)
                   : rest;
            return PA_V1_REST;
        }
        if (t >= l->tick) { *out = l->val; return 1; }
        return pa_v1_eval(e, t, out);
    }
    int smooth = (e->flags & PA_FLAG_SMOOTH) != 0;
    if (t < f->tick) {                         /* before the first: carried round from the last */
        *out = smooth ? pa_lerp((int64_t)l->tick - wl, l->val, f->tick, f->val, t) : l->val;
        return 1;
    }
    if (t >= l->tick) {                        /* after the last: toward the next pass's first */
        *out = smooth ? pa_lerp(l->tick, l->val, (int64_t)f->tick + wl, f->val, t) : l->val;
        return 1;
    }
    return pa_v1_eval(e, t, out);                 /* between two points inside: unchanged */
}

/* MODE: PUNCH (plan 6c4, Josh 2026-09-11: "Steps with p-locks fall back to
 * resting value"). The last point at or before `t` — inside the lane's window —
 * counts only until the END OF ITS OWN STEP; after that, and on every step with
 * no point, the parameter plays its RESTING value. A lock is one point at a step
 * start, so it lasts exactly its step; a recorded sweep (a point every half step)
 * plays as stepped values across the steps it covers. Step grid only — nothing
 * here knows where notes are (the "just like Elektron" design, which does, was
 * dropped: see _worklogs/specs/2026-09-11-punch-and-line-locks.md).
 * Wrap and Smooth do not apply. A lane with no resting value falls back to the
 * plain curve. Same return codes as pa_eval_window. */
static int pa_v1_eval_punch(const pa_entry_t *e, uint16_t rest, uint32_t t, uint32_t ws, uint32_t wl,
                         uint32_t step_ticks, uint16_t *out) {
    if (!e || !e->count) return 0;
    if (!step_ticks) step_ticks = TICKS_PER_STEP;
    int k = pa_lower_bound(e, t + 1) - 1;                       /* last point with tick <= t */
    if (k >= 0 && (!wl || e->points[k].tick >= ws)) {
        uint32_t pt = e->points[k].tick;
        if (t < (pt / step_ticks) * step_ticks + step_ticks) { *out = e->points[k].val; return 1; }
    }
    if (rest == PA_VAL_UNSET) return pa_v1_eval(e, t, out);
    *out = rest;
    return PA_V1_REST;
}

/* ------------------------------------------------------------------ */
/* Evaluation — THE ENVELOPE                                             */
/*                                                                      */
/* A lane is one static envelope: its points glide (linearly) into each  */
/* other, and a pair on one tick is a jump (see pa_set_pair). What a     */
/* step shows is what plays. Two readings of it:                         */
/*   pa_eval_from(t)   — the value FROM tick t on (a pair's second);     */
/*   pa_eval_before(t) — the value JUST BEFORE t (a pair's first).       */
/* A STEPPED target (a choice or a switch: nothing lies between its      */
/* values) never glides — a point holds until the next one.              */
/*                                                                      */
/* Inside the lane's window [ws, ws+wl): normally a start point sits at  */
/* ws (every lane gets one with its first point). Around the loop end    */
/* Wrap decides: CARRY glides from the last point into the first one     */
/* across the wrap; RESET holds the last value to the loop end and then  */
/* jumps. Before the first point (only when the start point was deleted) */
/* CARRY is that same glide, and RESET plays the first point's value.    */
/* Points outside the window never play. A lane with none inside it      */
/* holds its first point's value before it and its last after it.       */
/* Values are RAW lane values: the caller scales them (pa_scaled).       */

/* `k` = the index of the last point that counts as "at or before t". */
static int pa_eval_core(const pa_entry_t *e, uint32_t t, uint32_t ws, uint32_t wl,
                        int stepped, int k, uint16_t *out) {
    int fi = 0, li = e->count - 1, wrap = 0;
    if (wl) {
        int a = pa_lower_bound(e, ws), b = pa_lower_bound(e, ws + wl) - 1;
        if (a < e->count && b >= a) { fi = a; li = b; wrap = 1; }
    }
    const pa_point_t *f = &e->points[fi], *l = &e->points[li];
    const int reset = (e->flags & PA_FLAG_WRAP_RESET) != 0;
    int p = k > li ? li : k;
    if (p < fi) {                                      /* before the first point */
        if (!wrap || reset) *out = f->val;
        else *out = stepped ? l->val : pa_lerp((int64_t)l->tick - wl, l->val, f->tick, f->val, t);
        return 1;
    }
    if (p == li) {                                     /* after the last point */
        if (!wrap || reset || stepped || l->tick == t) *out = l->val;
        else *out = pa_lerp(l->tick, l->val, (int64_t)f->tick + wl, f->val, t);
        return 1;
    }
    const pa_point_t *a = &e->points[p], *b = &e->points[p + 1];
    *out = stepped ? a->val : pa_lerp(a->tick, a->val, b->tick, b->val, t);
    return 1;
}

static int pa_eval_from(const pa_entry_t *e, uint32_t t, uint32_t ws, uint32_t wl,
                        int stepped, uint16_t *out) {
    if (!e || !e->count) return 0;
    return pa_eval_core(e, t, ws, wl, stepped, pa_upper_bound(e, t) - 1, out);
}

static int pa_eval_before(const pa_entry_t *e, uint32_t t, uint32_t ws, uint32_t wl,
                          int stepped, uint16_t *out) {
    if (!e || !e->count) return 0;
    if (wl && t == ws) {
        /* Just before the window start is the END of the previous pass. */
        int a = pa_lower_bound(e, ws), b = pa_lower_bound(e, ws + wl) - 1;
        if (a < e->count && b >= a) {
            const pa_point_t *f = &e->points[a], *l = &e->points[b];
            if ((e->flags & PA_FLAG_WRAP_RESET) || stepped) *out = l->val;
            else *out = pa_lerp(l->tick, l->val, (int64_t)f->tick + wl, f->val, (int64_t)ws + wl);
            return 1;
        }
    }
    return pa_eval_core(e, t, ws, wl, stepped, pa_lower_bound(e, t) - 1, out);
}

/* ------------------------------------------------------------------ */
/* NOTE LINK (plan 6c) — automation follows the notes                   */
/*                                                                      */
/* Josh, 2026-09-11: "we should have the automation move with the       */
/* resolution changes, etc. maybe a 'Note link' toggle ... on by        */
/* default?" Until this, nothing that moved notes inside a clip moved   */
/* its automation: a lock on step 5 stayed at step 5's TICK while its   */
/* note went elsewhere.                                                 */
/*                                                                      */
/* RULED: per lane, ON by default (PA_FLAG_UNLINKED set = off). Each op */
/* applies the transform its notes got, to every LINKED lane:           */
/*  - grid ops (Resolution, Beat Stretch) RESCALE — the points, and a   */
/*    lane's own Loop window with them, so a lane on its own clock keeps */
/*    its length in steps;                                              */
/*  - time ops (Clock Shift, Nudge, Double loop) move points in the     */
/*    clip's timeline, on lanes that FOLLOW the clip only. A lane       */
/*    with its own Loop or Rate runs on its own clock, where a step of   */
/*    the clip is not a place, so it is left where it is.               */
/* Zoom keeps every note's absolute tick, and the held-step move        */
/* (_reassign) re-files notes without moving them in time: neither has  */
/* anything to follow. Copying a STEP carries no locks either — Link is */
/* about transforming the sequence, not pinning locks to notes (Josh).  */

#define PA_LINK_SCALE  0   /* from base: base + (tick - base) × num / den */
#define PA_LINK_ROTATE 1   /* tick + d, wrapping inside [base, base + w) */
#define PA_LINK_COPY   2   /* [src, src+span) copied onto [dst, dst+span), replacing it */
#define PA_LINK_CROP   3   /* [src, src+span) moved to [0, span); every other point dropped */

typedef struct {
    int      op;
    int      drum;      /* an ALL LANES op on a drum track; else a melodic clip op */
    uint32_t num, den;
    int32_t  d;
    uint32_t w;
    /* ROTATE wraps inside [base, base + w); SCALE scales away from base (the
     * loop window's start: the notes stretch from there), leaving the ticks
     * before it where they are. */
    uint32_t base;
    uint32_t src, dst, span;
    /* ALL LANES, read per drum lane against ITS OWN cycle (see
     * pa_drum_link_op): the new step for a resolution change (0 = a plain
     * scale), a rotate by whole steps (d is then only a direction), and a
     * double that copies the cycle forward and doubles it. */
    uint32_t new_step;
    int      by_step;
    int      double_cycle;
} pa_link_op_t;

/* The lane plays on the clip's own clock: no Loop window, Rate x1 (0 = never
 * set, PA_RATE_UNITY = set back to x1 by the Rate row). */
static int pa_follows_clip(const pa_entry_t *e) {
    return !e->loop_len && !e->loop_off &&
           (!e->resolution || e->resolution == PA_RATE_UNITY);
}

static uint32_t pa_scale_ticks(uint32_t v, uint32_t num, uint32_t den) {
    uint64_t s = (uint64_t)v * num / den;
    return (uint32_t)(s > PA_TICK_MAX ? PA_TICK_MAX : s);
}

/* One lane's points through `op`, rebuilt sorted. Where several points land
 * on one tick (Beat Stretch /2 folding a dense sweep) the FIRST and the LAST
 * are kept — the value arriving there and the value from there on, which is
 * exactly a jump pair (and one point when they agree). A pair moves as one:
 * both halves share a tick and the sort is stable. A point past PA_TICK_MAX
 * is dropped: no clip reaches it.
 * Returns 0 when the lane ran out of points (a copy onto a full lane). */
/* A COPY (a loop double) continues the old loop into the new half, so the
 * seam at `dst` must sound like the old loop coming round: a jump pair there,
 * from what the old window played just before it restarted to what it played
 * from its start — a Reset lane held, then jumps; a Carry lane arrives where it
 * glided to anyway (the pair collapses to the copied start point). */
static int pa_link_entry(pa_entry_t *e, const pa_link_op_t *op, int stepped) {
    static pa_point_t tmp[PA_POINTS_MAX];          /* SPI thread only (set_param) */
    int n = 0, room = 1;
    uint16_t seam_in = 0, seam_out = 0;
    const int seam = op->op == PA_LINK_COPY && op->span && op->dst <= PA_TICK_MAX &&
                     pa_eval_before(e, op->src, op->src, op->span, stepped, &seam_in) &&
                     pa_eval_from(e, op->src, op->src, op->span, stepped, &seam_out);
    for (int i = 0; i < e->count; i++) {
        uint32_t t = e->points[i].tick;
        if (op->op == PA_LINK_SCALE) {
            if (t >= op->base)
                t = op->base + (uint32_t)((uint64_t)(t - op->base) * op->num / op->den);
        } else if (op->op == PA_LINK_ROTATE) {
            if (t >= op->base && t < op->base + op->w)
                t = op->base + (uint32_t)((((int64_t)(t - op->base) + op->d) % (int64_t)op->w + op->w) % op->w);
        } else if (op->op == PA_LINK_CROP) {
            if (t < op->src || t >= op->src + op->span) continue;   /* outside the window: gone */
            t -= op->src;
        } else if (t >= op->dst && t < op->dst + op->span) {
            continue;                                   /* COPY: replaced */
        }
        if (t > PA_TICK_MAX) continue;
        tmp[n] = (pa_point_t){ .tick = t, .val = e->points[i].val };   /* padding zeroed too */
        n++;
    }
    if (op->op == PA_LINK_COPY) {
        for (int i = 0; i < e->count; i++) {
            uint32_t t = e->points[i].tick;
            if (t < op->src || t >= op->src + op->span) continue;
            t = t - op->src + op->dst;
            if (t > PA_TICK_MAX) continue;
            if (n >= (int)e->pcap) { room = 0; break; }
            tmp[n] = (pa_point_t){ .tick = t, .val = e->points[i].val };
            n++;
        }
    }
    {   /* stable merge sort, bottom-up: a lane can hold 32,768 points, and an
         * insertion sort of that many on the SPI thread took tens of ms */
        static pa_point_t aux[PA_POINTS_MAX];
        pa_point_t *a = tmp, *b = aux;
        for (int w = 1; w < n; w *= 2) {
            for (int lo = 0; lo < n; lo += 2 * w) {
                int mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
                int i = lo, j = mid, k = lo;
                while (i < mid && j < hi) b[k++] = a[j].tick < a[i].tick ? a[j++] : a[i++];   /* ties: left first */
                while (i < mid) b[k++] = a[i++];
                while (j < hi) b[k++] = a[j++];
            }
            pa_point_t *x = a; a = b; b = x;
        }
        if (a != tmp) memcpy(tmp, a, (size_t)n * sizeof(pa_point_t));
    }
    int w = 0;
    for (int i = 0; i < n; ) {
        int j = i;
        while (j + 1 < n && tmp[j + 1].tick == tmp[i].tick) j++;
        tmp[w++] = tmp[i];
        if (j > i && tmp[j].val != tmp[i].val) tmp[w++] = tmp[j];
        i = j + 1;
    }
    memcpy(e->points, tmp, (size_t)w * sizeof(pa_point_t));
    e->count = (uint16_t)w;
    if (seam && room && !pa_set_pair(e, op->dst, seam_in, seam_out)) room = 0;
    return room;
}

/* SPI thread (the note ops run from set_param): apply `op` to every linked lane
 * of (track, clip). Takes the writer lock.
 * ⚠ A drum track's automation runs on the DRUM window (pa_drum_window), not on
 * its hidden melodic clip — so a melodic clip op reaching a drum track moved no
 * note that plays, and must move no automation either. Only an ALL LANES op
 * (op->drum) may move a drum track's lanes (RULED 2026-09-11). */
/* An ALL LANES op on one drum lane WITH A CYCLE: the lane moves inside its own
 * cycle, in its own steps, the way each drum lane moves its own notes (Josh,
 * 2026-09-24: every automation lane has its own cycle). Fills `eop` and
 * updates the cycle; 0 = nothing to do for this lane. Holds the writer lock. */
static int pa_drum_link_op(pa_entry_t *e, const pa_link_op_t *op, pa_link_op_t *eop) {
    *eop = *op;
    const uint32_t st = e->step_ticks ? e->step_ticks : (uint32_t)TICKS_PER_STEP;
    if (op->op == PA_LINK_SCALE) {
        eop->base = 0;   /* the cycle itself rescales from 0 (loop_off with it) */
        if (op->new_step) { eop->num = op->new_step; eop->den = st; }
        if (!eop->num || !eop->den || eop->num == eop->den) return 0;
        uint32_t l = pa_scale_ticks(e->loop_len, eop->num, eop->den);
        uint32_t o = pa_scale_ticks(e->loop_off, eop->num, eop->den);
        if ((uint64_t)o + l > PA_TICK_MAX) l = PA_TICK_MAX - o;
        e->loop_len = l ? l : 1;
        e->loop_off = o;
        if (op->new_step) e->step_ticks = op->new_step;
        return 1;
    }
    if (op->op == PA_LINK_ROTATE) {
        eop->base = e->loop_off;
        eop->w    = e->loop_len;
        eop->d    = op->by_step ? (op->d < 0 ? -(int32_t)st : (int32_t)st) : op->d;
        return eop->w > (uint32_t)(eop->d < 0 ? -eop->d : eop->d);
    }
    /* Crop moves the drum WINDOW; a lane with its own cycle is on its own
     * clock, where that window is not a place — it stays as it is. */
    if (op->op == PA_LINK_CROP) return 0;
    if (op->op == PA_LINK_COPY && op->double_cycle) {
        uint32_t l = e->loop_len;
        /* inside the largest lane storage (a grown lane passes 256 steps) */
        if ((uint64_t)e->loop_off + 2 * (uint64_t)l > PA_TICK_MAX || (2 * l) / st > CLIP_CAP_MAX) return 0;
        eop->src = e->loop_off; eop->dst = e->loop_off + l; eop->span = l;
        e->loop_len = 2 * l;
        return 1;
    }
    return 1;
}

static void pa_link_clip(seq8_instance_t *inst, int track, int clip, const pa_link_op_t *op) {
    if ((inst->tracks[track].pad_mode == PAD_MODE_DRUM) != (op->drum != 0)) return;
    int changed = 0, full = 0;
    pa_lock(inst);
    pa_write_begin(inst);
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || e->track != track || e->clip != clip || !e->count) continue;
        if (e->flags & PA_FLAG_UNLINKED) continue;
        pa_link_op_t eop = *op;
        if (op->drum && e->loop_len) {
            /* A drum lane with its cycle: moved inside that cycle. */
            if (!pa_drum_link_op(e, op, &eop)) continue;
        } else if (op->op == PA_LINK_SCALE) {
            /* A lane on its own clock rescales its Loop from 0 (below), so its
             * points must too; only a lane following the clip stretches from
             * the clip's loop window. */
            if (!pa_follows_clip(e)) eop.base = 0;
            if (e->loop_len) {
                uint32_t l = pa_scale_ticks(e->loop_len, op->num, op->den);
                e->loop_len = l ? l : 1;
            }
            e->loop_off = pa_scale_ticks(e->loop_off, op->num, op->den);
        } else if (!pa_follows_clip(e)) {
            continue;
        }
        if (!pa_link_entry(e, &eop, pa_target_stepped(inst, e->target))) full = 1;
        changed = 1;
    }
    if (full) inst->pa_store_full = PA_FULL_POINTS;
    pa_write_end(inst);
    pa_unlock(inst);
    if (changed) pa_mark_dirty(inst);
}

/* `drum`: the caller is an ALL LANES op (see pa_link_clip's guard). */
/* `base`: the tick the loop window starts at (loop_start × ticks per step). */
static void pa_link_scale(seq8_instance_t *inst, int track, int clip, int drum,
                          uint32_t base, uint32_t num, uint32_t den) {
    if (!num || !den || num == den) return;
    pa_link_op_t op = { .op = PA_LINK_SCALE, .drum = drum, .base = base, .num = num, .den = den };
    pa_link_clip(inst, track, clip, &op);
}
static void pa_link_rotate(seq8_instance_t *inst, int track, int clip, int drum,
                           uint32_t base, int32_t d, uint32_t w) {
    if (!w || !d) return;
    pa_link_op_t op = { .op = PA_LINK_ROTATE, .drum = drum, .base = base, .d = d, .w = w };
    pa_link_clip(inst, track, clip, &op);
}
/* ALL LANES only (drum): the forms that read each lane's own cycle — see
 * pa_drum_link_op. A lane without a cycle (the pads' aftertouch) gets the
 * plain op on the longest-lane window, as before. */
static void pa_link_drum_resolution(seq8_instance_t *inst, int track, int clip,
                                    uint32_t new_tps, uint32_t win_tps) {
    pa_link_op_t op = { .op = PA_LINK_SCALE, .drum = 1, .num = new_tps, .den = win_tps,
                        .new_step = new_tps };
    if (!new_tps || !win_tps) return;
    pa_link_clip(inst, track, clip, &op);
}
static void pa_link_drum_shift(seq8_instance_t *inst, int track, int clip,
                               uint32_t base, int32_t d, uint32_t w, int by_step) {
    if (!w || !d) return;
    pa_link_op_t op = { .op = PA_LINK_ROTATE, .drum = 1, .base = base, .d = d, .w = w,
                        .by_step = by_step };
    pa_link_clip(inst, track, clip, &op);
}
static void pa_link_drum_double(seq8_instance_t *inst, int track, int clip,
                                uint32_t base, uint32_t win) {
    if (!win) return;
    pa_link_op_t op = { .op = PA_LINK_COPY, .drum = 1, .src = base, .dst = base + win, .span = win,
                        .double_cycle = 1 };
    pa_link_clip(inst, track, clip, &op);
}

static void pa_link_copy(seq8_instance_t *inst, int track, int clip, int drum,
                         uint32_t src, uint32_t dst, uint32_t span) {
    if (!span || src == dst) return;
    pa_link_op_t op = { .op = PA_LINK_COPY, .drum = drum, .src = src, .dst = dst, .span = span };
    pa_link_clip(inst, track, clip, &op);
}
/* Crop: the window [base, base + span) becomes [0, span) and every point
 * outside it is removed, as the notes are. Lanes that follow the clip only
 * (pa_link_clip skips the rest; a drum lane with a cycle, pa_drum_link_op).
 * `base`, `span`: the window read BEFORE the crop reset loop_start. */
static void pa_link_crop(seq8_instance_t *inst, int track, int clip, int drum,
                         uint32_t base, uint32_t span) {
    if (!span) return;
    pa_link_op_t op = { .op = PA_LINK_CROP, .drum = drum, .src = base, .span = span };
    pa_link_clip(inst, track, clip, &op);
}

/* ------------------------------------------------------------------ */
/* THE DRUM AUTOMATION CLOCK                                            */
/*                                                                      */
/* A drum track's automation is ONE timeline for the whole clip, but a  */
/* drum clip's timing lives in its 32 lanes — each with its own length, */
/* resolution and loop start — while the track's own clip struct sits   */
/* at the defaults no drum edit ever touches. The clock used to be that */
/* struct: every drum clip's automation looped at 16 steps of 1/16 and  */
/* a lock past step 16 never played (found 2026-09-11, confirmed under  */
/* real playback: the step-20 lock of a 32-step clip, never).           */
/*                                                                      */
/* ⭑ RULED (Josh, 2026-09-11): the window is the LONGEST LANE — its     */
/* loop start and its length x ticks_per_step. When every lane matches  */
/* (every ALL LANES edit) it is simply the clip; when lanes differ, the */
/* shorter ones loop inside it. Ties go to the lowest lane. Derived,    */
/* never stored, so no project needs migrating.                         */
/*                                                                      */
/* ⚠ THE ONE OWNER of that sum. Playback, recording, the pads'          */
/* aftertouch writer and the step map all ask here; each used to carry  */
/* its own copy of the old one. Ticks are master ticks (a lane advances */
/* one per master tick), so one timeline serves every lane.             */
static void pa_drum_window(const seq8_track_t *tr, int clip,
                           uint32_t *start, uint32_t *len, uint32_t *tps) {
    const clip_t *cl = &tr->clips[clip];
    uint32_t bt = cl->ticks_per_step ? cl->ticks_per_step : (uint32_t)TICKS_PER_STEP;
    uint32_t bs = (uint32_t)cl->loop_start * bt, bl = (uint32_t)cl->length * bt;
    const drum_clip_t *dc = tr->drum_clips[clip];
    if (dc) {
        uint32_t best = 0;
        for (int l = 0; l < DRUM_LANES; l++) {
            const clip_t *lc = &dl_r(dc, l)->clip;
            uint32_t t = lc->ticks_per_step ? lc->ticks_per_step : (uint32_t)TICKS_PER_STEP;
            uint32_t w = (uint32_t)lc->length * t;
            if (w > best) { best = w; bt = t; bs = (uint32_t)lc->loop_start * t; bl = w; }
        }
    }
    *start = bs; *len = bl; *tps = bt;
}

/* The drum automation playhead: the master clock wrapped to the window. */
static uint32_t pa_drum_clip_tick(const seq8_instance_t *inst, const seq8_track_t *tr, int clip,
                                  uint32_t *tps, uint32_t *len) {
    uint32_t start;
    pa_drum_window(tr, clip, &start, len, tps);
    uint32_t abs = (uint32_t)inst->global_tick * (uint32_t)TICKS_PER_STEP
                 + (uint32_t)inst->master_tick_in_step;
    abs -= SONG_ORIGIN_TICKS(inst, tr);      /* modulo 2^32, as pa_lane_abs: an origin "before" 0 still counts */
    return start + (*len ? (abs % *len) : 0);
}

/* ------------------------------------------------------------------ */
/* DRUM CYCLES (Josh, 2026-09-24)                                       */
/*                                                                      */
/* A drum track's automation is SHARED by its 32 lanes, and each        */
/* automation lane has its own CYCLE: (loop_off, loop_len, step_ticks), */
/* all in ticks — the pad that was active when it was first written, a  */
/* snapshot. Edits never change it; only its own Loop does. It runs on  */
/* the MASTER clock (one lane tick per master tick, like every drum     */
/* lane), so a 12-step cycle under a 16-step pad is a true polymeter,   */
/* and a cycle longer than every pad plays in full — never clamped.     */
/*                                                                      */
/* A drum entry with loop_len 0 has no cycle yet (fresh, retired, or    */
/* the pads' aftertouch) and plays as before: the longest-lane window.  */
/*                                                                      */
/* ⚠ THE ONE OWNER of "where is this lane and what window is it in":     */
/* playback, the recorder, the view position, the step map, the value   */
/* read and the export all ask here.                                    */

/* ⭑ ANY lane with its own Loop is CYCLED — drum or melodic (Josh, 2026-09-26:
 * a melodic lane's Loop can be shorter or longer than its clip, and runs on
 * the same clock). A melodic lane has no cycle until its Loop row gives it
 * one; it follows the clip until then. */
static int pa_lane_cycled(const seq8_track_t *tr, const pa_entry_t *e) {
    return tr && e->loop_len;
}

/* The master clock in lane ticks (one per master tick). */
static uint32_t pa_master_abs(const seq8_instance_t *inst) {
    return (uint32_t)inst->global_tick * (uint32_t)TICKS_PER_STEP
         + (uint32_t)inst->master_tick_in_step;
}
/* ...counted from the track's lane origin: the song, or a Launch 1-bar launch
 * (tr->pa_origin, PA_LANE_ORIGIN_AT_LAUNCH). */
static uint32_t pa_lane_abs(const seq8_instance_t *inst, const seq8_track_t *tr) {
    /* modulo 2^32: a song region entered `elapsed` ticks into its content
     * right at the clock's start has an origin "before" 0 (it wraps), and must
     * still count from there — not fall back to the master clock, which put a
     * lane with its own window back at its start, ignoring the region's offset */
    return tr ? pa_master_abs(inst) - tr->pa_origin : pa_master_abs(inst);
}

/* The active pad's geometry in `clip`, as a cycle. 0 when the clip has no
 * drum lanes. */
static int pa_active_pad_cycle(const seq8_track_t *tr, int clip,
                               uint32_t *off, uint32_t *len, uint32_t *st) {
    const drum_clip_t *dc = clip_idx_ok(clip) ? tr->drum_clips[clip] : NULL;
    if (!dc) return 0;
    const clip_t *lc = &dl_r(dc, tr->active_drum_lane % DRUM_LANES)->clip;
    uint32_t t = lc->ticks_per_step ? lc->ticks_per_step : (uint32_t)TICKS_PER_STEP;
    uint32_t o = (uint32_t)lc->loop_start * t, l = (uint32_t)lc->length * t;
    if (!l) return 0;
    *off = o; *len = l; *st = t;
    return 1;
}

/* Give a drum lane its cycle if it has none: the one moment it is set
 * automatically. Callers hold the writer lock. */
static void pa_cycle_adopt(const seq8_track_t *tr, pa_entry_t *e,
                           uint32_t off, uint32_t len, uint32_t st) {
    if (!tr || tr->pad_mode != PAD_MODE_DRUM || e->loop_len || !len) return;
    e->loop_off = off; e->loop_len = len; e->step_ticks = st;
}
static void pa_cycle_adopt_active(const seq8_track_t *tr, int clip, pa_entry_t *e) {
    uint32_t o, l, t;
    if (tr && tr->pad_mode == PAD_MODE_DRUM && !e->loop_len && pa_active_pad_cycle(tr, clip, &o, &l, &t))
        pa_cycle_adopt(tr, e, o, l, t);
}

/* Where lane `e` is now, in its own ticks. `ct`/`clip_ticks`/`cycle`: the
 * clip clock, for everything that is not a drum cycle. */
/* ...with the cycled lanes' clock given (`abs`, pa_lane_abs at the moment
 * wanted): a read off the audio thread places a lane where playback last
 * did, not one master tick on. */
static uint32_t pa_lane_tick_at(const seq8_track_t *tr, const pa_entry_t *e, uint32_t ct,
                                uint32_t clip_ticks, uint32_t cycle, uint64_t abs) {
    if (!pa_lane_cycled(tr, e)) return pa_entry_tick(e, ct, clip_ticks, cycle);
    if (e->resolution) {
        uint32_t mul, div;
        pa_rate(e->resolution, &mul, &div);
        abs = abs * mul / div;
    }
    return (uint32_t)e->loop_off + (uint32_t)(abs % e->loop_len);
}
static uint32_t pa_lane_tick(const seq8_instance_t *inst, const seq8_track_t *tr,
                             const pa_entry_t *e, uint32_t ct, uint32_t clip_ticks, uint32_t cycle) {
    return pa_lane_tick_at(tr, e, ct, clip_ticks, cycle, pa_lane_abs(inst, tr));
}

/* Where a RECORDING hand writes on lane `e`: its own cycle at x1 (Rate is a
 * playback transform — see pa_record_tick), else the clip tick. */
static uint32_t pa_lane_rec_tick(const seq8_instance_t *inst, const seq8_track_t *tr,
                                 const pa_entry_t *e, uint32_t ct) {
    if (!pa_lane_cycled(tr, e)) return ct;
    return (uint32_t)e->loop_off + pa_lane_abs(inst, tr) % e->loop_len;
}

/* The window lane `e` plays inside. */
static void pa_lane_window(const seq8_track_t *tr, const pa_entry_t *e,
                           uint32_t clip_start, uint32_t clip_ticks, uint32_t *ws, uint32_t *wl) {
    if (pa_lane_cycled(tr, e)) { *ws = e->loop_off; *wl = e->loop_len; return; }
    pa_entry_window(e, clip_start, clip_ticks, ws, wl);
}

/* Lane `e`'s step (Punch's length). */
static uint32_t pa_lane_step(const seq8_track_t *tr, const pa_entry_t *e, uint32_t step_ticks) {
    return (pa_lane_cycled(tr, e) && e->step_ticks) ? (uint32_t)e->step_ticks : step_ticks;
}

/* ------------------------------------------------------------------ */
/* Persistence — a SECTION of the project's one state file              */
/*                                                                      */
/* Automation is written inside seq8_do_serialize and read back inside   */
/* seq8_load_state, under the "pa" key. It is not a second file: a       */
/* project is one file, and two would have to be kept in lockstep across */
/* create, copy, delete, clear and load — five chances for a project's   */
/* notes and its automation to disagree about which project they belong  */
/* to.                                                                   */
/*                                                                      */
/* What made a second file tempting was the READBACK leg: the blob       */
/* reaches JS through the shadow parameter transport, whose value field  */
/* is 128 KB since the #444 port -- 64 KB when this was written, and a    */
/* heavy project already spent most of that. The answer                   */
/* is to fix the leg rather than route around it — get_param serves the  */
/* state in chunks (see "state_chunk_" in seq8.c), so the ceiling is per  */
/* chunk instead of per project, for notes as much as automation.        */
/*                                                                      */
/* Format: "pa" maps to an array of entries, each                        */
/*   {"t":track,"c":clip,"k":target,"f":flags,"r":rest,"p":"tick:val;…"} */
/* with the loop window (ll/lo/rs) omitted while it is unset, which in   */
/* v1 is always. Absent "pa" means a project with no automation, which   */
/* is also every project written before this existed — that is the whole */
/* of the migration story, and it needs no version bump.                 */

/* pav:2 (2026-10-21) — the ENVELOPE model: points glide, a jump is a pair of
 * points on one tick, every lane starts at a start point, the resting value
 * is the track's ("pk"). A pav:1 file (Smooth / Punch flags, a resting value
 * per lane in "r") is CONVERTED on load to sound the same (pa_migrate_v1) and
 * saved as pav:2 from then on. ⚠ A build older than this refuses pav:2 (it
 * skips an unknown section version), so such a project opens there with no
 * automation. */
#define PA_SECTION_VERSION 2

/* What a pav:1 file said each loaded lane's resting value was ("r"), by entry
 * slot, for the conversion; PA_VAL_UNSET when none. Written and read only
 * inside one load, under the writer lock. */
static uint16_t pa_v1_rest[PA_MAX_ENTRIES];

static int pa_parse_locked(seq8_instance_t *inst, const char *buf, size_t blen);
static void pa_migrate_v1(seq8_instance_t *inst);

/* Bounded JSON readers. The shared json_get_int searches from a pointer to the
 * end of the document, which is right for a flat key but wrong inside an array
 * of objects: an entry that omits a sparse key would find the NEXT entry's copy
 * of it and silently inherit another parameter's loop window. These stop at the
 * object's closing brace. */
static int pa_json_int(const char *obj, const char *end, const char *key, int def) {
    char pat[24];
    int n = snprintf(pat, sizeof(pat), "\"%s\":", key);
    if (n < 0 || (size_t)n >= sizeof(pat)) return def;
    for (const char *p = obj; p && p < end; p = strchr(p + 1, '"')) {
        if (strncmp(p, pat, (size_t)n)) continue;
        p += n;
        int neg = 0;
        if (p < end && *p == '-') { neg = 1; p++; }
        if (p >= end || *p < '0' || *p > '9') return def;
        int v = 0;
        while (p < end && *p >= '0' && *p <= '9') {
            if (v < 100000000) v = v * 10 + (*p - '0');   /* saturate, never wrap */
            else v = 999999999;
            p++;
        }
        return neg ? -v : v;
    }
    return def;
}

static void pa_json_str(const char *obj, const char *end, const char *key,
                        char *out, size_t out_len) {
    out[0] = '\0';
    char pat[24];
    int n = snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    if (n < 0 || (size_t)n >= sizeof(pat)) return;
    for (const char *p = obj; p && p < end; p = strchr(p + 1, '"')) {
        if (strncmp(p, pat, (size_t)n)) continue;
        p += n;
        size_t i = 0;
        while (p < end && *p && *p != '"' && i + 1 < out_len) out[i++] = *p++;
        out[i] = '\0';
        return;
    }
}


static void pa_serialize_locked(seq8_instance_t *inst, FILE *fp);
/* a lane 2.0.1 would cut (past its 512 points) or misread (a give-back of
 * its own): the file is saved as v38 (seq8_state.c, state_needs_v38) —
 * bounded as pa_serialize_locked reads it */
static int pa_needs_v38(const seq8_instance_t *inst) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (!pa_entry_live(e) || __atomic_load_n(&e->target, __ATOMIC_RELAXED) >= PA_MAX_TARGETS) continue;
        if (e->rest1) return 1;
        int n = __atomic_load_n(&e->count, __ATOMIC_RELAXED);
        const int pcap = (int)__atomic_load_n(&e->pcap, __ATOMIC_ACQUIRE);
        if (n > pcap) n = pcap;
        if (n > PA_ENTRY_POINTS) return 1;
    }
    return 0;
}
static void pa_serialize(seq8_instance_t *inst, FILE *fp) {
    pa_lock(inst);                       /* the latch may be moving points */
    pa_serialize_locked(inst, fp);
    pa_unlock(inst);
}
static void pa_serialize_locked(seq8_instance_t *inst, FILE *fp) {
    int any = 0;
    for (int i = 0; i < PA_MAX_ENTRIES && !any; i++)
        if (pa_entry_live(&inst->pa_entries[i])) any = 1;
    if (!any) return;            /* sparse: no automation writes no key at all */

    fprintf(fp, ",\"pav\":%d,\"pa\":[", PA_SECTION_VERSION);
    int first = 1;
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (!pa_entry_live(e)) continue;
        /* Read once and bounded: the save worker runs this without the lock. */
        const uint16_t tg = __atomic_load_n(&e->target, __ATOMIC_RELAXED);
        if (tg >= PA_MAX_TARGETS) continue;
        int npts = __atomic_load_n(&e->count, __ATOMIC_RELAXED);
        const int pcap = (int)__atomic_load_n(&e->pcap, __ATOMIC_ACQUIRE);
        if (npts > pcap) npts = pcap;
        if (!first) fputc(',', fp);
        first = 0;
        fprintf(fp, "{\"t\":%d,\"c\":%d,\"k\":\"%.*s\",\"f\":%d",
                (int)e->track, (int)e->clip, PA_TARGET_LEN - 1, inst->pa_targets[tg], (int)e->flags);
        if (e->loop_len)   fprintf(fp, ",\"ll\":%d", (int)e->loop_len);
        if (e->loop_off)   fprintf(fp, ",\"lo\":%d", (int)e->loop_off);
        if (e->resolution) fprintf(fp, ",\"rs\":%d", (int)e->resolution);
        if (e->step_ticks) fprintf(fp, ",\"st\":%d", (int)e->step_ticks);
        if (e->scale_off)  fprintf(fp, ",\"sc\":%d", pa_scale_pct(e));   /* sparse: 100 % writes nothing */
        if (e->scale_ctr1) fprintf(fp, ",\"cc\":%d", (int)e->scale_ctr1 - 1);   /* bipolar centre; absent = unipolar */
        if (e->rest1) { fprintf(fp, ",\"rv\":%d", (int)e->rest1 - 1); SER_V38(); }   /* its own give-back; absent = its first point */
        fprintf(fp, ",\"p\":\"");
        {   /* read once: the SPI thread may move a lane onto its block meanwhile */
            const pa_point_t *pts = __atomic_load_n(&e->points, __ATOMIC_ACQUIRE);
            int lim = npts;
            if (pts == e->pts_inl) { if (lim > PA_ENTRY_POINTS) lim = PA_ENTRY_POINTS; }
            else if (pts) {      /* a block: never past what it has committed */
                const uint32_t have = __atomic_load_n(&((const cb_hdr_t *)((const char *)pts - g_cb_pg))->cap, __ATOMIC_ACQUIRE);
                if ((uint32_t)lim > have) lim = (int)have;
            }
            if (lim > PA_ENTRY_POINTS) SER_V38();      /* 2.0.1 keeps a lane's first 512 */
            for (int j = 0; pts && j < lim; j++)
                fprintf(fp, "%u:%u;", (unsigned)pts[j].tick, (unsigned)pts[j].val);
        }
        fprintf(fp, "\"}");
    }
    fprintf(fp, "]");
    /* The resting values: "pk":[{"k":target,"v":value},…], for every target a
     * listed lane names (a parameter with no lane has no resting value to
     * keep). Sparse: absent when none is known. */
    uint64_t named = 0;
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (pa_entry_live(e) && e->target < PA_MAX_TARGETS) named |= 1ull << e->target;
    }
    named &= inst->pa_knob_valid;
    if (named) {
        fprintf(fp, ",\"pk\":[");
        int f = 1;
        for (int t = 0; t < PA_MAX_TARGETS; t++) {
            if (!((named >> t) & 1u)) continue;
            fprintf(fp, "%s{\"k\":\"%.*s\",\"v\":%d}", f ? "" : ",", PA_TARGET_LEN - 1, inst->pa_targets[t], (int)inst->pa_knob[t]);
            f = 0;
        }
        fprintf(fp, "]");
    }
}

/* LOAD DEFAULT for drum cycles: a drum lane saved before lanes carried
 * cycles (loop_len 0) is given the window it has always played in — the
 * longest lane's — once, and keeps it from then on. A default, not a mode
 * (Josh, 2026-09-24: no "Longest lane" mode; "i don't care about old
 * projects"). The pads' aftertouch lane ("at") keeps following the longest
 * lane: it is written by the pads on that window. Runs after the drum lanes
 * are loaded (seq8_load_state parses them first). Caller holds the lock. */
static void pa_pin_drum_cycles(seq8_instance_t *inst) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (!pa_entry_live(e) || e->loop_len) continue;
        if (e->track >= NUM_TRACKS || !clip_idx_ok(e->clip)) continue;
        const seq8_track_t *tr = &inst->tracks[e->track];
        if (tr->pad_mode != PAD_MODE_DRUM || !tr->drum_clips[e->clip]) continue;
        if (!strcmp(inst->pa_targets[e->target], "at")) continue;
        uint32_t ws, wl, st;
        pa_drum_window(tr, e->clip, &ws, &wl, &st);
        if (!wl) continue;
        e->loop_off = ws; e->loop_len = wl; e->step_ticks = st;
    }
}

/* Parse the "pa" section out of a loaded state blob. `buf` is the whole
 * NUL-terminated document; `blen` its length. Always resets the store first, so
 * loading a project without automation clears the previous project's rather
 * than inheriting it. */
static void pa_parse(seq8_instance_t *inst, const char *buf, size_t blen) {
    /* The whole parse runs under the seqlock: a project can load while the
     * transport is running, and the audio thread would otherwise scan entries
     * as they are being filled in. */
    pa_lock(inst);
    pa_write_begin(inst);
    const int sv = pa_parse_locked(inst, buf, blen);
    pa_pin_drum_cycles(inst);
    if (sv == 1) pa_migrate_v1(inst);   /* after the cycles: it needs every lane's window */
    memset(inst->pa_live, 0, sizeof(inst->pa_live));
    pa_write_end(inst);
    pa_unlock(inst);
}

/* Returns the section version parsed (0 = none). */
static int pa_parse_locked(seq8_instance_t *inst, const char *buf, size_t blen) {
    pa_reset_all_locked(inst);
    for (int i = 0; i < PA_MAX_ENTRIES; i++) pa_v1_rest[i] = PA_VAL_UNSET;
    if (!buf) return 0;
    const char *sec = strstr(buf, "\"pa\":[");
    if (!sec) return 0;
    /* Section version. An unknown one is left alone rather than parsed as this
     * one: reading a newer format with older rules produces plausible-looking
     * garbage, which is worse than no automation. Nothing is deleted — the file
     * belongs to whoever wrote it. */
    const int sv = json_get_int(buf, "pav", 1);
    if (sv != 1 && sv != PA_SECTION_VERSION) return 0;
    const char *p = sec + 6;
    const char *doc_end = buf + blen;

    while (p < doc_end && *p) {
        const char *obj = strchr(p, '{');
        if (!obj || obj >= doc_end) break;
        const char *end = strchr(obj, '}');
        if (!end || end >= doc_end) break;

        int track = pa_json_int(obj, end, "t", -1);
        int clip  = pa_json_int(obj, end, "c", -1);
        int flags = pa_json_int(obj, end, "f", PA_FLAG_ACTIVE);
        int rest  = pa_json_int(obj, end, "r", -1);
        char tgt[PA_TARGET_LEN] = {0};
        pa_json_str(obj, end, "k", tgt, sizeof(tgt));

        if (track >= 0 && track < NUM_TRACKS && clip_idx_ok(clip) && tgt[0]) {
            pa_entry_t *e = pa_get(inst, track, clip, pa_target_id(inst, tgt));
            /* Out of entries or targets while LOADING: the project holds more
             * automation than this build can. Report it — dropping silently
             * would look like the automation was never there, and the next save
             * would make that permanent. */
            if (!e) inst->pa_store_full = PA_FULL_ENTRIES;
            if (e) {
                e->flags      = (uint8_t)flags;
                if (sv == 1 && rest >= 0 && rest <= PA_VAL_MAX)
                    pa_v1_rest[e - inst->pa_entries] = (uint16_t)rest;
                {   /* ticks: never negative, never past the store */
                    int ll = pa_json_int(obj, end, "ll", 0), lo = pa_json_int(obj, end, "lo", 0);
                    int stk = pa_json_int(obj, end, "st", 0);
                    e->loop_len   = ll > 0 ? (uint32_t)ll : 0;
                    e->loop_off   = lo > 0 ? (uint32_t)lo : 0;
                    e->step_ticks = stk > 0 ? (uint32_t)stk : 0;
                }
                e->resolution = (uint16_t)pa_json_int(obj, end, "rs", 0);
                {   /* absent (every file before 2026-09-05) = 100 % */
                    int sc = pa_json_int(obj, end, "sc", 100);
                    if (sc < PA_SCALE_MIN) sc = PA_SCALE_MIN;
                    if (sc > PA_SCALE_MAX) sc = PA_SCALE_MAX;
                    e->scale_off = (int8_t)(sc - 100);
                    int cc = pa_json_int(obj, end, "cc", -1);     /* absent = unipolar */
                    e->scale_ctr1 = (cc >= 0 && cc <= PA_VAL_MAX) ? (uint16_t)(cc + 1) : 0;
                    int rv = pa_json_int(obj, end, "rv", -1);     /* absent = its first point */
                    e->rest1 = (rv >= 0 && rv <= PA_VAL_MAX) ? (uint16_t)(rv + 1) : 0;
                }
                const char *pp = strstr(obj, "\"p\":\"");
                if (pp && pp < end) {
                    pp += 5;
                    while (pp < end && *pp && *pp != '"') {
                        unsigned tick = 0, val = 0;
                        if (*pp < '0' || *pp > '9') break;
                        while (pp < end && *pp >= '0' && *pp <= '9') {
                            if (tick < 100000000u) tick = tick * 10 + (unsigned)(*pp - '0');
                            else tick = 999999999u;
                            pp++;                       /* saturate, never wrap */
                        }
                        if (pp >= end || *pp != ':') break;
                        pp++;
                        if (pp >= end || *pp < '0' || *pp > '9') break;
                        while (pp < end && *pp >= '0' && *pp <= '9') {
                            if (val < 1000000u) val = val * 10 + (unsigned)(*pp - '0');
                            pp++;
                        }
                        /* Written in order, so append rather than pay the
                         * insertion search per point. */
                        if (e->count >= e->pcap && e->pcap < PA_POINTS_MAX   /* a long lane: room now (a load) */
                            && !pa_entry_grow_sync(e, e->pcap * 2 > PA_POINTS_MAX ? PA_POINTS_MAX : e->pcap * 2)
                            && !inst->load_short) {
                            /* loaded short: saving it would lose the rest */
                            inst->cb_full = 1;
                            inst->load_short_t = (int8_t)track;
                            inst->load_short = 1;
                            seq8_ilog(inst, "LOAD: an automation lane did not fit the song's memory; saving stays off");
                        }
                        if (e->count < e->pcap) {
                            e->points[e->count].tick = tick > PA_TICK_MAX ? PA_TICK_MAX : tick;
                            e->points[e->count].val  = (uint16_t)(val > PA_VAL_MAX ? PA_VAL_MAX : val);
                            e->count++;
                        }
                        if (pp < end && *pp == ';') pp++;
                    }
                }
                if (!pa_entry_live(e)) pa_entry_free(inst, e);   /* a kept, cleared lane stays */
            }
        }
        p = end + 1;
        /* The array ends at the first ']' that follows an object. */
        while (p < doc_end && (*p == ' ' || *p == ',')) p++;
        if (p >= doc_end || *p != '{') break;
    }
    /* The resting values. Only for a target some lane already named: one with
     * no lane is not interned (and would be freed again on the next gc). */
    const char *pk = strstr(buf, "\"pk\":[");
    if (pk) {
        const char *q = pk + 6;
        while (q < doc_end && *q == '{') {
            const char *end = strchr(q, '}');
            if (!end || end >= doc_end) break;
            char tgt[PA_TARGET_LEN] = {0};
            pa_json_str(q, end, "k", tgt, sizeof(tgt));
            int v = pa_json_int(q, end, "v", -1);
            int id = pa_target_lookup(inst, tgt);
            if (id >= 0 && v >= 0 && v <= PA_VAL_MAX) {
                inst->pa_knob[id] = (uint16_t)v;
                inst->pa_knob_valid |= 1ull << id;
            }
            q = end + 1;
            while (q < doc_end && (*q == ' ' || *q == ',')) q++;
        }
    }
    inst->pa_dirty = 0;
    return sv;
}

/* ------------------------------------------------------------------ */
/* THE pav:1 CONVERSION                                                  */
/*                                                                      */
/* A pav:1 lane played by its own rules — Smooth on or off, Mode: Curve  */
/* or Punch, a resting value of its own — and every one of them is a     */
/* shape the envelope can draw exactly: glides between points, and jump  */
/* pairs where the old rules stepped. So each lane is rebuilt to sound   */
/* the same (±1 of rounding: the glide now runs in the lane's own values */
/* and is scaled after, where v1 scaled the ends first):                 */
/*  - a GLIDING lane (Smooth, outside Punch) keeps its points, plus a    */
/*    start point at the window start carrying what v1 played there (its */
/*    Wrap then does at the loop end what v1's did);                      */
/*  - a STEPPED lane (Smooth off, or Punch) becomes a pair at every tick  */
/*    where v1's value changes: the window start, each point, and under   */
/*    Punch each point's step end. Between them the envelope is flat — or, */
/*    where a Punch lane with no resting value fell back to the curve      */
/*    between its steps, the same glide.                                   */
/* Values v1 played as the RESTING value are stored as the raw value that */
/* plays as it through the lane's Scale. Points outside the window never  */
/* played and are kept as they are; a lane with none inside its window is */
/* left alone. A lane whose rebuilt points would not fit keeps its old    */
/* points (and says so: pa_store_full). The parameter's resting value is  */
/* the one its lane in the track's ACTIVE clip had, else the first seen.  */

/* v1's value at `t`, as a raw lane value. */
static uint16_t pa_v1_at(const pa_entry_t *e, uint16_t rest, uint32_t t,
                         uint32_t ws, uint32_t wl, uint32_t st) {
    uint16_t v = 0;
    const int ev = (e->flags & PA_FLAG_PUNCH) ? pa_v1_eval_punch(e, rest, t, ws, wl, st, &v)
                                              : pa_v1_eval_window(e, rest, t, ws, wl, &v);
    return ev == PA_V1_REST ? pa_unscaled(e, v) : v;
}

/* One lane, rebuilt in place. Returns 0 when it would not fit (left as is). */
static int pa_migrate_v1_entry(const seq8_instance_t *inst, pa_entry_t *e, uint16_t rest) {
    uint32_t ws = 0, wl = 0, st = 0;
    if (!e->count || e->track >= NUM_TRACKS) return 1;
    if (!pa_export_window(&inst->tracks[e->track], e, &ws, &wl, &st) || !wl) return 1;
    const uint32_t we = ws + wl;
    const int fi = pa_lower_bound(e, ws), li = pa_lower_bound(e, we) - 1;
    if (!st) st = TICKS_PER_STEP;
    const int punch = (e->flags & PA_FLAG_PUNCH) != 0;
    const int glides = (e->flags & PA_FLAG_SMOOTH) && !punch;
    /* Nothing inside the window: a gliding lane already plays the same curve
     * through the outside points. A stepped or Punch lane does NOT — v1 held
     * or rested there — so it is rebuilt below, from the window start alone. */
    if ((fi >= e->count || li < fi) && glides) return 1;
    static pa_entry_t q;
    if (!pa_entry_copy(&q, e)) return 0;          /* a v1 lane never passes 512 */
    q.count = 0;
    int ok = 1;
    for (int i = 0; i < e->count; i++)                    /* outside the window: as they were */
        if (i < fi || i > li) ok &= pa_set_point(&q, e->points[i].tick, e->points[i].val);
    if (glides) {
        for (int i = fi; i <= li; i++) ok &= pa_set_point(&q, e->points[i].tick, e->points[i].val);
        if (!pa_at(&q, ws, NULL)) ok &= pa_set_point(&q, ws, pa_v1_at(e, rest, ws, ws, wl, st));
    } else {
        /* The ticks where a stepped v1 lane can change: the window start,
         * each point inside, and (Punch) the end of each point's step. */
        static uint32_t bp[2 * PA_ENTRY_POINTS + 2];
        int nb = 0;
        bp[nb++] = ws;
        for (int i = fi; i <= li; i++) {
            bp[nb++] = e->points[i].tick;
            if (punch) {
                const uint32_t end = (e->points[i].tick / st) * st + st;
                if (end < we) bp[nb++] = end;
            }
        }
        /* Its fallback curve can glide toward a point OUTSIDE the window:
         * pin where that glide stands on the window's last tick. */
        if (punch && (e->flags & PA_FLAG_SMOOTH)) bp[nb++] = we - 1;
        for (int i = 1; i < nb; i++) {                    /* insertion sort, then unique */
            uint32_t k = bp[i]; int j = i - 1;
            while (j >= 0 && bp[j] > k) { bp[j + 1] = bp[j]; j--; }
            bp[j + 1] = k;
        }
        for (int i = 0; i < nb; i++) {
            if (i && bp[i] == bp[i - 1]) continue;
            const uint32_t b = bp[i];
            const uint16_t from = pa_v1_at(e, rest, b, ws, wl, st);
            uint16_t before = pa_v1_at(e, rest, b == ws ? we - 1 : b - 1, ws, wl, st);
            /* A Punch lane with no resting value fell back to the curve
             * between its steps — Smooth glides there. The value ARRIVING at
             * a breakpoint on a glide is the line's own, one tick on. */
            if ((e->flags & PA_FLAG_SMOOTH) && b >= ws + 2) {
                const int32_t c = pa_v1_at(e, rest, b - 2, ws, wl, st), x = 2 * (int32_t)before - c;
                if (c != before) before = (uint16_t)(x < 0 ? 0 : x > PA_VAL_MAX ? PA_VAL_MAX : x);
            }
            ok &= pa_set_pair(&q, b, before, from);
        }
    }
    if (!ok) return 0;
    memcpy(e->points, q.points, (size_t)q.count * sizeof(pa_point_t));
    e->count = q.count;
    return 1;
}

static void pa_migrate_v1(seq8_instance_t *inst) {
    /* The resting values: the active clip's lane first, then any. */
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < PA_MAX_ENTRIES; i++) {
            const pa_entry_t *e = &inst->pa_entries[i];
            if (!e->used || e->target >= PA_MAX_TARGETS || pa_v1_rest[i] == PA_VAL_UNSET) continue;
            if ((inst->pa_knob_valid >> e->target) & 1u) continue;
            if (pass == 0 && (e->track >= NUM_TRACKS || inst->tracks[e->track].active_clip != e->clip)) continue;
            inst->pa_knob[e->target] = pa_v1_rest[i];
            inst->pa_knob_valid |= 1ull << e->target;
        }
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (!pa_entry_live(e)) continue;
        if (!pa_migrate_v1_entry(inst, e, pa_v1_rest[i])) inst->pa_store_full = PA_FULL_POINTS;
        e->flags &= (uint8_t)~(PA_FLAG_SMOOTH | PA_FLAG_PUNCH);
    }
}

/* ------------------------------------------------------------------ */
/* Ownership                                                            */
/*                                                                      */
/* One target, one track. Two tracks automating the same parameter      */
/* would fight over it every tick and spend the push budget doing it,   */
/* so the first track to automate a target owns it until that           */
/* automation is gone from every clip. The UI asks before it writes;    */
/* the store refuses anyway and says who owns it.                       */

/* Track owning `target` (any clip), or -1. */
static int pa_owner_of(const seq8_instance_t *inst, int target) {
    if (target < 0) return -1;
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        /* A RETIRED lane (deleted: no points, not kept) is nothing a user can
         * see or remove, so it owns nothing. */
        if (e->used && pa_entry_live(e) && e->target == target) return (int)e->track;
    }
    return -1;
}

/* 1 if `track` may write `target`; 0 (and the conflict flagged) otherwise. */
static int pa_may_write(seq8_instance_t *inst, int track, int target) {
    if (song_pa_holds(inst, target)) { inst->pa_owner_conflict = NUM_TRACKS + 1; return 0; }   /* the song's */
    int o = pa_owner_of(inst, target);
    if (o < 0 || o == track) return 1;
    inst->pa_owner_conflict = (uint8_t)(o + 1);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Live targets — a knob under a hand                                   */

static pa_live_t *pa_live_find(seq8_instance_t *inst, int track, int target) {
    for (int k = 0; k < PA_LIVE_MAX; k++) {
        pa_live_t *l = &inst->pa_live[track][k];
        if (l->used && l->target == target) return l;
    }
    return NULL;
}

/* Is `target` under a hand on `track`? Audio-thread read; a torn read here
 * costs at most one tick of the wrong answer. */
static int pa_live_has(const seq8_instance_t *inst, int track, int target) {
    for (int k = 0; k < PA_LIVE_MAX; k++) {
        const pa_live_t *l = &inst->pa_live[track][k];
        if (l->used && l->target == target) return 1;
    }
    return 0;
}

/* Does a hand on one of this track's parameters RECORD? Record on and the
 * transport running. Record arms ONE track, for its notes, but a hand can turn
 * another track's parameter without leaving the armed one: a Session mixer
 * strip, a global macro. That records too, in its own track's clip, as long as
 * that clip plays (a stopped clip has no playhead to write along). */
static int pa_hand_records(const seq8_instance_t *inst, const seq8_track_t *tr) {
    if (!inst->playing) return 0;
    if (tr->recording) return 1;
    if (!tr->clip_playing) return 0;
    for (int t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].recording) return 1;
    return 0;
}

/* SPI thread. A knob turned while touched: the value it now holds, and
 * whether that is being RECORDED (pa_hand_records — the DSP's own flags, which
 * are the authority) or merely overriding. The mode is
 * decided on the first turn of a touch and kept until release. */
static void pa_live_set(seq8_instance_t *inst, seq8_track_t *tr, int track,
                        int target, uint16_t val, int hold_only) {
    if (target < 0) return;
    pa_live_t *l = pa_live_find(inst, track, target);
    if (!l) {
        for (int k = 0; k < PA_LIVE_MAX; k++) {
            if (inst->pa_live[track][k].used) continue;
            l = &inst->pa_live[track][k];
            memset(l, 0, sizeof(*l));
            l->target    = (uint16_t)target;
            l->last_snap = 0xFFFFFFFFu;
            /* A HOLD (a step held while the knob turns: a lock being dialled)
             * is never a recording, whatever Record says — the lock is the
             * write. It only keeps playback's hands off the target. */
            l->mode      = (!hold_only && pa_hand_records(inst, tr))
                           ? PA_LIVE_RECORD : PA_LIVE_OVERRIDE;
            /* The drum cycle a NEW lane recorded by this hand gets: the pad
             * active NOW, as the hand goes down — switching pads while it
             * records changes nothing (Josh, 2026-09-24). */
            if (tr->pad_mode == PAD_MODE_DRUM)
                pa_active_pad_cycle(tr, (int)tr->active_clip, &l->cyc_off, &l->cyc_len, &l->cyc_st);
            /* Publish the target (and the snapshot) before `used`, so the
             * audio thread never sees a used slot with a stale target. */
            __atomic_store_n(&l->used, 1, __ATOMIC_RELEASE);
            break;
        }
        if (!l) { inst->pa_store_full = PA_FULL_HANDS; return; }   /* more than PA_LIVE_MAX hands */
    } else if (!hold_only) {
        /* An existing hand: Record may have been PUNCHED in or out under it
         * (Josh, 2026-09-03: "live recording seems flakey when punching in
         * and out during playback"). The mode was decided once, at the first
         * turn, so a sweep that began before Record went on never recorded,
         * and one that began before Record went off kept writing. Re-decide
         * per write; a flip to RECORD restarts the snap so the first cell is
         * written where the hand is now, not back-filled from the old one. */
        uint8_t want = pa_hand_records(inst, tr) ? PA_LIVE_RECORD : PA_LIVE_OVERRIDE;
        if (want != l->mode) { l->mode = want; l->last_snap = 0xFFFFFFFFu; }
    }
    l->val = val;
}

/* SPI thread. The hand is off: the target goes back to playback, and playback
 * must re-assert rather than trust what it last sent — that is the
 * override-resume rule, and for a recording it re-syncs to what was written. */
static void pa_live_end(seq8_instance_t *inst, int track, int clip, int target) {
    pa_live_t *l = pa_live_find(inst, track, target);
    if (l) __atomic_store_n(&l->used, 0, __ATOMIC_RELEASE);
    pa_entry_t *e = pa_find(inst, track, clip, target);
    if (e) e->last_sent_valid = 0;
}

/* ------------------------------------------------------------------ */
/* CAPTURE (plan 6e) — the sweeps Record was not armed for                */
/*                                                                        */
/* An OVERRIDE hand is a knob the user turned while the loop ran with      */
/* Record off. It was heard; it used to be thrown away on release. These   */
/* three functions keep it against a Capture tap: the audio thread writes  */
/* cells here exactly as the recorder writes them to a lane, and the SPI   */
/* thread's commit replays them into the real lanes.                       */
/*                                                                        */
/* ⚠ The buffer is TRANSIENT: cleared at every transport edge, never in    */
/* the project file. Capturing is about what you just heard.               */

/* AUDIO THREAD, holding the writer lock (called from pa_record_tick). One
 * cell of an unarmed sweep. Points are keyed by CLIP TICK, so going round the
 * loop again replaces the cells the last lap wrote — one loop per parameter,
 * and the reason this buffer cannot grow without bound. */
static void pa_cap_write(seq8_instance_t *inst, int track, int clip, int target,
                         uint32_t tick, uint32_t cell, uint16_t val) {
    pa_cap_t *c = NULL, *free_lane = NULL;
    for (int i = 0; i < PA_CAP_LANES; i++) {
        pa_cap_t *k = &inst->pa_cap[i];
        if (!k->used) { if (!free_lane) free_lane = k; continue; }
        if (k->track == track && k->target == (uint16_t)target) {
            /* The clip changed under the capture: what was heard belongs to
             * the clip it was heard in, and that clip is no longer playing.
             * Start the lane over rather than splicing two clips' sweeps. */
            if (k->clip != clip) { k->count = 0; k->clip = (uint8_t)clip; }
            c = k; break;
        }
    }
    if (!c) {
        if (!free_lane) { inst->pa_cap_full = 1; return; }
        c = free_lane;
        c->track  = (uint8_t)track;
        c->clip   = (uint8_t)clip;
        c->target = (uint16_t)target;
        c->count  = 0;
        c->used   = 1;
    }
    c->cell = cell;
    if (val > PA_VAL_MAX) val = PA_VAL_MAX;
    int lo = 0, hi = c->count;
    while (lo < hi) {                      /* first index with points[i].tick >= tick */
        int mid = (lo + hi) / 2;
        if (c->points[mid].tick < tick) lo = mid + 1; else hi = mid;
    }
    if (lo < c->count && c->points[lo].tick == tick) { c->points[lo].val = val; return; }
    if (c->count >= PA_CAP_POINTS) { inst->pa_cap_full = 1; return; }
    memmove(&c->points[lo + 1], &c->points[lo], (size_t)(c->count - lo) * sizeof(pa_point_t));
    c->points[lo].tick = tick;
    c->points[lo].val  = val;
    c->count++;
}

/* The drum cycle a capture lane was written against (see pa_record_tick). */
static void pa_cap_cycle(seq8_instance_t *inst, int track, int target,
                         uint32_t off, uint32_t len, uint32_t st) {
    for (int i = 0; i < PA_CAP_LANES; i++) {
        pa_cap_t *k = &inst->pa_cap[i];
        if (k->used && k->track == track && k->target == (uint16_t)target) {
            k->cyc_off = off; k->cyc_len = len; k->cyc_st = st; return;
        }
    }
}

/* Drop captured sweeps. `track` < 0 means every track (a transport edge);
 * otherwise just that one (a Capture commit, or Shift+Capture). Callable from
 * either thread: it only clears `used`, and a concurrent capture write can at
 * worst re-create a lane it was in the middle of filling. */
static void pa_cap_clear(seq8_instance_t *inst, int track) {
    if (!inst) return;
    for (int i = 0; i < PA_CAP_LANES; i++) {
        pa_cap_t *c = &inst->pa_cap[i];
        if (!c->used) continue;
        if (track >= 0 && c->track != track) continue;
        c->used = 0; c->count = 0;
    }
}

/* How many parameters have a captured sweep waiting on `track`. Drives the
 * Capture LED and the "Nothing buffered" branch in JS. */
static int pa_cap_pending(const seq8_instance_t *inst, int track) {
    int n = 0;
    if (!inst) return 0;
    for (int i = 0; i < PA_CAP_LANES; i++) {
        const pa_cap_t *c = &inst->pa_cap[i];
        if (c->used && c->count && (track < 0 || c->track == track)) n++;
    }
    return n;
}

/* SPI THREAD. The Capture tap: every captured sweep on `track` becomes real
 * automation in `clip`, written the way the recorder would have written it —
 * clear the cell, set the point (the envelope glides between the cells).
 * Returns the number of lanes committed.
 *
 * ⚠ It commits into the clip the sweep was HEARD in, not whichever clip is
 * focused now: a lane captured against another clip is left alone rather than
 * being re-timed into this one.
 *
 * ⚠⚠ TAKES NO LOCK, DELIBERATELY. `set_param`'s dispatcher already brackets
 * every "pa_" sub-op in pa_lock + pa_write_begin (seq8_set_param.c, "so that a
 * key added later cannot forget it") — and pa_lock is a plain spinlock, not a
 * recursive one, so locking here DEADLOCKS the SPI thread against itself. It
 * cost a hang on the first run of this feature's own test. Any caller outside
 * that dispatcher must take the lock itself. */
static int pa_cap_commit(seq8_instance_t *inst, int track, int clip) {
    int lanes = 0;
    if (!inst) return 0;
    for (int i = 0; i < PA_CAP_LANES; i++) {
        pa_cap_t *c = &inst->pa_cap[i];
        if (!c->used || !c->count) continue;
        if (c->track != track || c->clip != clip) continue;
        if (!pa_may_write(inst, track, (int)c->target)) { c->used = 0; c->count = 0; continue; }
        pa_entry_t *e = pa_get(inst, track, clip, (int)c->target);
        if (!e) { inst->pa_store_full = PA_FULL_ENTRIES; continue; }
        pa_cycle_adopt(&inst->tracks[track], e, c->cyc_off, c->cyc_len, c->cyc_st);
        uint32_t cell = c->cell ? c->cell : 1;
        if (!pa_start_point(inst, &inst->tracks[track], e, c->points[0].val)) inst->pa_store_full = PA_FULL_POINTS;
        for (int p = 0; p < c->count; p++) {
            uint32_t s = c->points[p].tick;
            pa_clear_range(e, s, s + cell - 1);
            if (!pa_set_point(e, s, c->points[p].val)) { inst->pa_store_full = PA_FULL_POINTS; break; }
        }
        e->last_sent_valid = 0;            /* playback re-asserts from the new points */
        c->used = 0; c->count = 0;
        lanes++;
    }
    if (lanes) { inst->pa_dirty = 1; inst->state_dirty = 1; inst->pa_cap_seq++; }
    return lanes;
}

/* AUDIO THREAD, once per tick per playing track. Every RECORD-mode live
 * target writes its value at the current cell of the clip's playhead,
 * replacing whatever the cell held — overwrite recording, the way the CC
 * lanes did it. A cell is half a step (12 ticks at the default 24), which is
 * the store's density budget: 256 steps of cells fit an entry exactly. A grown
 * clip (a long song region) fills a lane after 256 steps of sweep: it then
 * says the store is full, until lanes can grow (the song pool).
 *
 * Takes the writer lock with TRYLOCK: refused (the SPI thread is mid-edit),
 * the cell is simply tried again next tick — last_snap only advances on a
 * write. Nothing here allocates or blocks. */
/* A recording hand's position `pos`, stepped back to where it was heard (the
 * lead), inside the window it is in: [ws, ws+wl) if given, else lane `e`'s,
 * else the clip's. */
static uint32_t pa_rec_heard(const seq8_instance_t *inst, const seq8_track_t *tr, const pa_entry_t *e,
                             int clip, uint32_t pos, uint32_t clip_ticks, uint32_t ws, uint32_t wl) {
    if (!wl) {
        uint32_t cs, cl_, ct_;
        if (tr->pad_mode == PAD_MODE_DRUM) pa_drum_window(tr, clip, &cs, &cl_, &ct_);
        else { const clip_t *c = &tr->clips[clip]; cs = (uint32_t)c->loop_start * c->ticks_per_step; }
        if (e) pa_lane_window(tr, e, cs, clip_ticks, &ws, &wl);
        else { ws = cs; wl = clip_ticks; }
    }
    return lead_back(inst, pos, ws, wl);
}

static void pa_record_tick(seq8_instance_t *inst, seq8_track_t *tr, int track, int clip,
                           uint32_t ct, uint32_t tps, uint32_t clip_ticks) {
    uint32_t cell = tps / 2; if (cell < 6) cell = 6;
    for (int k = 0; k < PA_LIVE_MAX; k++) {
        pa_live_t *l = &inst->pa_live[track][k];
        if (!__atomic_load_n(&l->used, __ATOMIC_ACQUIRE)) continue;
        if (l->mode != PA_LIVE_RECORD && l->mode != PA_LIVE_OVERRIDE) continue;
        uint16_t tgt = l->target;
        if (tgt >= PA_MAX_TARGETS) continue;
        if (!pa_trylock(inst)) return;            /* next tick */
        /* CAPTURE (plan 6e): Record is off, so this sweep writes nothing to
         * the lane — but it is being HEARD, so it is kept against a Capture
         * tap. Same cell, same snap, same "one write per cell" rule as the
         * recorder below; only the destination differs. No seqlock bump: the
         * capture buffer has no audio-thread reader to tear. */
        if (l->mode == PA_LIVE_OVERRIDE) {
            /* A drum capture is written against the cycle it will land in:
             * the lane's own if it has one, else the hand's snapshot. */
            uint32_t co = 0, cl = 0, cs = 0;
            uint32_t pos = ct;
            /* The lane's own Loop wins on ANY track; a drum lane without one
             * takes the hand's snapshot; a melodic one follows the clip. */
            {
                const pa_entry_t *ex = pa_find(inst, track, clip, (int)tgt);
                if (ex && ex->loop_len) { co = ex->loop_off; cl = ex->loop_len; cs = ex->step_ticks; }
                else if (tr->pad_mode == PAD_MODE_DRUM) { co = l->cyc_off; cl = l->cyc_len; cs = l->cyc_st; }
                if (cl) pos = (uint32_t)co + pa_lane_abs(inst, tr) % cl;
                pos = pa_rec_heard(inst, tr, NULL, clip, pos, clip_ticks, co, cl);   /* the lead */
            }
            uint32_t snap = (pos / cell) * cell;
            if (l->last_snap != snap) {
                uint32_t s = snap > PA_TICK_MAX - cell ? PA_TICK_MAX - cell : snap;
                pa_cap_write(inst, track, clip, (int)tgt, s, cell, l->val);
                pa_cap_cycle(inst, track, (int)tgt, co, cl, cs);
                l->last_snap = snap;
            }
            pa_unlock(inst);
            continue;
        }
        pa_write_begin(inst);
        pa_entry_t *e = pa_get(inst, track, clip, (int)tgt);
        /* A drum lane's cycle: the hand's snapshot, the first time it is
         * written. A lane that already has one keeps it (the cycle is a
         * snapshot; re-taking it would re-time every point already there). */
        if (e) pa_cycle_adopt(tr, e, l->cyc_off, l->cyc_len, l->cyc_st);
        /* ⚠ Recorded in CLIP time, whatever the lane's rate: the lane is
         * always the x1 reference and Rate is a PLAYBACK transform of the
         * whole cycle (Josh, 2026-09-03 — recording along the sped-up lane
         * clock made page 2 of a sweep overwrite page 1). A drum lane's
         * "clip time" is its own cycle at x1. */
        uint32_t snap = (pa_rec_heard(inst, tr, e, clip, e ? pa_lane_rec_tick(inst, tr, e, ct) : ct,
                                      clip_ticks, 0, 0) / cell) * cell;     /* where it was heard (the lead) */
        if (e && l->last_snap == snap) { pa_write_end(inst); pa_unlock(inst); continue; }
        if (!e) inst->pa_store_full = PA_FULL_ENTRIES;
        else {
            uint32_t s = snap > PA_TICK_MAX - cell ? PA_TICK_MAX - cell : snap;
            if (!pa_start_point(inst, tr, e, l->val)) inst->pa_store_full = PA_FULL_POINTS;
            pa_clear_range(e, s, s + cell - 1);
            if (!pa_set_point(e, s, l->val)) inst->pa_store_full = PA_FULL_POINTS;
            /* The parameter IS at the live value — the editor set it — so
             * playback need not re-send it when the hand comes off. */
            e->last_sent = l->val; e->last_sent_valid = 1;
            l->last_snap = snap;
            inst->pa_dirty = 1; inst->state_dirty = 1;
        }
        pa_write_end(inst);
        pa_unlock(inst);
    }
}

/* ------------------------------------------------------------------ */
/* Playback (AUDIO THREAD)                                              */
/*                                                                      */
/* Called once per tick per playing track. Evaluates every active entry */
/* for that (track, clip) and, where the value has moved, either emits   */
/* it directly — the MIDI targets, which the DSP can send itself — or    */
/* stages it for JS to push.                                            */
/*                                                                      */
/* ⚠ Nothing here may allocate, log, or block: this is the SPI callback  */
/* path. The whole pass is written into locals and only committed once   */
/* the seqlock confirms no write overlapped it.                          */

/* Emit callback for the MIDI targets. Supplied by the caller so this file
 * stays independent of the pfx runtime's internals. */
/* `val` is the store's 14-bit value; the emitter narrows it for CC and
 * aftertouch and sends it whole for pitch bend. */
typedef void (*pa_midi_emit_fn)(seq8_track_t *tr, int cc, uint16_t val);

#ifdef SEQ8_TESTING
/* Test seam. The end-of-pass seqlock check catches a write that STARTS AND
 * FINISHES while the pass is reading — which single-threaded code cannot
 * produce, so without this hook that check is unreachable from a test and a
 * mutation removing it survives. Set by a test to run a write mid-pass; NULL
 * and absent from the shipped build. */
void (*pa_test_midscan_hook)(seq8_instance_t *inst) = 0;
#endif

/* Is there a jump pair in (lo, hi]? */
static int pa_pair_in(const pa_entry_t *e, uint32_t lo, uint32_t hi) {
    for (int i = pa_upper_bound(e, lo); i + 1 < e->count && e->points[i].tick <= hi; i++)
        if (e->points[i + 1].tick == e->points[i].tick) return 1;
    return 0;
}
/* …in (a, b], where b below a has wrapped round the window [ws, ws+wl).
 * Bounded by the lead (a few ticks), so a short walk. */
static int pa_pair_between(const pa_entry_t *e, uint32_t a, uint32_t b, uint32_t ws, uint32_t wl) {
    if (b >= a) return pa_pair_in(e, a, b);
    return pa_pair_in(e, a, ws + wl - 1) || pa_at(e, ws, NULL) == 2 || pa_pair_in(e, ws, b);
}

/* `lead`: ticks a lane reads ahead of the playhead when a jump is due, and `hold` how
 * long its value is then held — a groove playing a step early plays that
 * step's lock early with it (groove_track_lead). With no early slot due,
 * lead is 0 and hold is the tick's own swing delay. */
static void pa_playback_scan_lead(seq8_instance_t *inst, seq8_track_t *tr, int track,
                                  int clip, uint32_t ct, uint32_t clip_ticks,
                                  uint32_t lead, uint64_t hold,
                                  pa_midi_emit_fn emit) {
    /* The lane clock's cycle count: the clip tick wrapped since last tick. */
    if (ct < tr->pa_last_ct) tr->pa_cycle++;
    tr->pa_last_ct = ct;
    tr->pa_last_clip_ticks = clip_ticks;
    tr->pa_last_abs = pa_lane_abs(inst, tr);
    /* The AUTOMATION bank's selected lane: where it is right now, in its OWN
     * lane ticks — the same pa_entry_tick the evaluation below uses, so the
     * playhead can never disagree with what plays. Before the scan (which may
     * stop at its per-tick cap before reaching the lane); O(1), one slot. */
    if (tr->pa_view_slot) {
        const pa_entry_t *ve = &inst->pa_entries[(tr->pa_view_slot - 1) % PA_MAX_ENTRIES];
        tr->pa_view_lt = (ve->used && ve->track == track && ve->clip == clip
                          && ve->target + 1 == tr->pa_view_target)
                       ? (int32_t)pa_lane_tick(inst, tr, ve, ct, clip_ticks, tr->pa_cycle) : -1;
    }
    uint32_t seq0 = pa_read_seq(inst);
    if (seq0 & 1u) return;                   /* a write is in flight; next tick */

    /* The live surface was reloaded from the clip (pfx_sync_from_clip): what
     * a sequencer lane last sent is no longer what is there. Send again. */
    if (tr->pa_seq_resync) {
        tr->pa_seq_resync = 0;
        for (int i = 0; i < PA_MAX_ENTRIES; i++) {
            if (!pa_key_hit(inst, i, track, clip)) continue;
            pa_entry_t *e = &inst->pa_entries[i];
            if (e->target < PA_MAX_TARGETS && pa_target_is_seq(inst->pa_targets[e->target], NULL, NULL))
                e->last_sent_valid = 0;
        }
    }

    /* Staged into locals first — see the note above. */
    struct { uint16_t target; uint16_t val; uint8_t midi; uint8_t stepped; int cc; } out[PA_TICK_MAX_STAGE];
    int nout = 0;

    /* Where the clip's loop window starts, in the same ticks as `ct` — what a
     * lane with no window of its own wraps inside (the loop wrap, 6b2). Once
     * per pass: the drum window walks 32 lanes. */
    uint32_t clip_start, step_ticks;   /* step_ticks: a STEP, for Punch */
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[clip]) {
        uint32_t dl;
        pa_drum_window(tr, clip, &clip_start, &dl, &step_ticks);
    } else {
        const clip_t *pcl = &tr->clips[clip];
        step_ticks = pcl->ticks_per_step ? pcl->ticks_per_step : (uint32_t)TICKS_PER_STEP;
        clip_start = (uint32_t)pcl->loop_start * step_ticks;
    }

    /* Round-robin start. The per-tick cap must not always favour the low
     * indices: under Smooth every ramping entry changes EVERY tick, so a
     * (track, clip) with more of them than the cap would otherwise never reach
     * the ones past it. Each pass starts where the last one was cut off. */
    int start = (int)(inst->pa_scan_rot % PA_MAX_ENTRIES);
    int cut = -1;
    for (int k = 0; k < PA_MAX_ENTRIES; k++) {
        int i = (start + k) % PA_MAX_ENTRIES;
        if (nout >= PA_TICK_MAX_STAGE) { cut = i; break; }
        if (!pa_key_hit(inst, i, track, clip)) continue;
        const pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || e->track != track || e->clip != clip) continue;   /* a torn key */
        if (!(e->flags & PA_FLAG_ACTIVE)) continue;

        /* Clamp everything taken from the store: this may be a torn read that
         * only the seqlock check at the end will reveal. */
        uint16_t count = e->count;
        if (count > e->pcap) continue;
        uint16_t tgt = e->target;
        if (tgt >= PA_MAX_TARGETS) continue;
        if (pa_live_has(inst, track, tgt)) continue;          /* touch wins */

        uint16_t v;
        uint32_t ws, wl;
        pa_lane_window(tr, e, clip_start, clip_ticks, &ws, &wl);
        /* A jump lands WITH its step's notes, early or swung; a glide does
         * not. A stepped target's every change is a jump; a gliding one jumps
         * only on a pair — so it reads ahead only while a pair is coming up
         * inside the lead (and, having read ahead to it, stays on it: the
         * run after a pair is flat, so nothing is taken back). */
        const int stepped = pa_target_stepped(inst, tgt);
        uint32_t lt = pa_lane_tick(inst, tr, e, ct, clip_ticks, tr->pa_cycle);
        if (lead) {
            uint32_t llt;
            if (pa_lane_cycled(tr, e)) {
                /* a drum cycle runs on the master clock: read it `lead` on */
                uint64_t abs = pa_lane_abs(inst, tr) + lead;
                if (e->resolution) {
                    uint32_t mul, div;
                    pa_rate(e->resolution, &mul, &div);
                    abs = abs * mul / div;
                }
                llt = (uint32_t)e->loop_off + (uint32_t)(abs % e->loop_len);
            } else {
                uint32_t lct = ct + lead, lcyc = tr->pa_cycle;
                if (clip_ticks && lct >= clip_start + clip_ticks) { lct -= clip_ticks; lcyc++; }
                llt = pa_entry_tick(e, lct, clip_ticks, lcyc);
            }
            if (stepped || pa_pair_between(e, lt, llt, ws, wl)) lt = llt;
        }
        if (!pa_eval_from(e, lt, ws, wl, stepped, &v)) continue;
        v = pa_scaled(e, v);                           /* the lane's scale */
        if (e->last_sent_valid && e->last_sent == v) continue;   /* unchanged */

        int cc = 0;
        int midi = pa_target_is_midi(inst->pa_targets[tgt], &cc);
        /* A MIDI target leaves as 7 bits: a 14-bit change that lands on the
         * same 7-bit value is not a change on the wire. Under Smooth that is
         * most of them. */
        if (midi && cc != PA_CC_PB && e->last_sent_valid &&
            (e->last_sent * 127u) / PA_VAL_MAX == (v * 127u) / PA_VAL_MAX) continue;
        out[nout].target = tgt;
        out[nout].val    = v;
        out[nout].midi   = (uint8_t)midi;
        out[nout].stepped = (uint8_t)(stepped || pa_at(e, lt, NULL) == 2);
        out[nout].cc     = cc;
        nout++;
    }
    if (cut >= 0) inst->pa_scan_rot = (uint16_t)cut;

#ifdef SEQ8_TESTING
    if (pa_test_midscan_hook) pa_test_midscan_hook(inst);
#endif

    /* Did anything move underneath us? Then this pass saw a store that never
     * existed as a whole — drop it rather than act on it. ⚠ This catches a
     * write that both started and finished during the pass; the check at the
     * top only catches one still in flight. */
    if (pa_read_seq_after(inst) != seq0) return;

    for (int i = 0; i < nout; i++) {
        /* last_sent is written from the audio thread only, and read by it;
         * a concurrent store write can only reset it to zero on a fresh entry,
         * which costs one redundant resend. */
        for (int j = 0; j < PA_MAX_ENTRIES; j++) {
            if (!pa_key_hit(inst, j, track, clip)) continue;
            pa_entry_t *e = &inst->pa_entries[j];
            if (e->target != out[i].target) continue;
            e->last_sent       = out[i].val;
            e->last_sent_valid = 1;
            break;
        }
        if (out[i].midi) {
            if (emit) emit(tr, out[i].cc, out[i].val);   /* the emitter narrows */
        } else {
            pa_emit_chain_swung(inst, track, out[i].target, out[i].val,
                                out[i].stepped ? hold : 0);
        }
    }
}

/* The scan with no read-ahead: every lane at the playhead. */
static void pa_playback_scan(seq8_instance_t *inst, seq8_track_t *tr, int track,
                             int clip, uint32_t ct, uint32_t clip_ticks,
                             pa_midi_emit_fn emit) {
    pa_playback_scan_lead(inst, tr, track, clip, ct, clip_ticks, 0,
                          inst->swing_step_delay, emit);
}

/* SPI THREAD: write one value at one cell of a target's lane — the recorder's
 * shape (clear the cell, set the point), for a value that arrives as a
 * set_param rather than through the audio thread's live hands: the pads'
 * channel aftertouch (sp_track_live). Takes the writer lock. */
static void pa_write_cell(seq8_instance_t *inst, int track, int clip, const char *target,
                          uint32_t tick, uint32_t cell, uint16_t val) {
    int id = pa_target_id(inst, target);
    if (id < 0) return;
    pa_lock(inst);
    pa_write_begin(inst);
    pa_entry_t *e = pa_get(inst, track, clip, id);
    if (!e) inst->pa_store_full = PA_FULL_ENTRIES;
    else {
        uint32_t snap = (tick / cell) * cell;
        uint32_t s = snap > PA_TICK_MAX - cell ? PA_TICK_MAX - cell : snap;
        if (!pa_start_point(inst, &inst->tracks[track], e, val)) inst->pa_store_full = PA_FULL_POINTS;
        pa_clear_range(e, s, s + cell - 1);
        if (!pa_set_point(e, s, val)) inst->pa_store_full = PA_FULL_POINTS;
        inst->pa_dirty = 1; inst->state_dirty = 1;
    }
    pa_write_end(inst);
    pa_unlock(inst);
}

/* Transport stopped, or the clip changed: every parameter automation was
 * driving goes back to the value it held before automation touched it.
 * Without this a parameter is simply abandoned wherever the playhead left it —
 * and for a chain parameter that value is what the slot then persists. */
/* The value a lane gives back when it stops driving its parameter: the
 * track's RESTING value for it (pa_knob). A lane whose parameter has none
 * known (a project that never recorded one) gives back what its first point
 * plays — never nothing: a lane that skipped its release once stranded the
 * parameter wherever the playhead left it, and the slot then persisted that
 * value as if dialled by hand (Josh, device, 2026-09-12). Returns 0 only when
 * there is genuinely nothing to give back. */
static int pa_rest_value(const seq8_instance_t *inst, const pa_entry_t *e, uint16_t *out) {
    if (!e || e->target >= PA_MAX_TARGETS) return 0;
    if ((inst->pa_knob_valid >> e->target) & 1u) { *out = inst->pa_knob[e->target]; return 1; }
    if (e->rest1) { *out = (uint16_t)(e->rest1 - 1); return 1; }
    if (!e->count) return 0;
    *out = pa_scaled(e, e->points[0].val);
    return 1;
}

/* ── THE TWO SCANS. No seqlock check inside: the CALLER owns that decision, and
 * that is the whole point of the split. Both push on the ring, so both are AUDIO
 * THREAD ONLY. ─────────────────────────────────────────────────────────────── */

/* The OUTGOING half: give each of this clip's driven parameters back its rest. */
/* A MIDI target's give-back (ruled 2026-11-21): pitch bend recentres (8192),
 * channel aftertouch returns to 0, and a CC is given back its resting value
 * like any other continuous parameter. `to` is the incoming clip on a switch
 * (-1 on Stop / a lane release): when it drives the same MIDI target itself,
 * nothing is sent — its own value follows on the same tick, and a centre-then-
 * jump would be heard on the wire. */
static int pa_midi_give_back(seq8_instance_t *inst, int track, const pa_entry_t *e, int to) {
    int mcc;
    uint16_t tgt = e->target;
    if (tgt >= PA_MAX_TARGETS || !pa_target_is_midi(inst->pa_targets[tgt], &mcc)) return 0;
    if (to >= 0) {
        const pa_entry_t *in = pa_find(inst, track, to, tgt);
        if (in && in->count && (in->flags & PA_FLAG_ACTIVE)) return 1;
    }
    uint16_t v;
    if (mcc == PA_CC_PB)      v = 8192;
    else if (mcc == PA_CC_AT) v = 0;
    else if (!pa_rest_value(inst, e, &v)) return 1;
    pa_emit_midi(&inst->tracks[track], mcc, v);   /* B5-rest */
    return 1;
}

static void pa_release_scan(seq8_instance_t *inst, int track, int clip, int to) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        if (!pa_key_hit(inst, i, track, clip)) continue;
        pa_entry_t *e = &inst->pa_entries[i];
        e->last_sent_valid = 0;
        if (!e->count) continue;                 /* a retired entry drives nothing */
        /* A deactivated entry was not driving the parameter, so it has nothing
         * to give back — the value there is whatever the user set by hand, and
         * Stop must not undo that. */
        if (!(e->flags & PA_FLAG_ACTIVE)) continue;
        if (pa_midi_give_back(inst, track, e, to)) continue;
        uint16_t back;
        if (!pa_rest_value(inst, e, &back)) continue;
        uint16_t tgt = e->target;
        if (tgt >= PA_MAX_TARGETS) continue;
        pa_emit_rest(inst, tgt, back, clip);
    }
}

/* The INCOMING half (Josh, 2026-09-13: the parameter "should jump immediately to
 * the new clip's resting value"). Releasing the outgoing clip alone leaves the
 * parameter at the track's resting value until the new clip's playback catches
 * up, so the sound you get on a switch is not yet the clip you switched to. A
 * lane's envelope starts at its window start, so that is what it asserts: what
 * the incoming lane plays there (its start point — the resting value it was
 * made with, or whatever was written over it), through its Scale.
 *
 * ⚠ The ENTRY FILTER is identical to the release scan's — a retired (count 0) or
 * DEACTIVATED entry drives nothing, so neither may assert, or a switch would
 * overwrite a value the user's hand put there.
 * ⚠⚠ `last_sent_valid` is deliberately cleared in DIFFERENT places in the two
 * scans, and an earlier comment claiming they were "identical" was wrong: the
 * release clears it for EVERY matching entry (before the filters) so a retired
 * lane's cache cannot outlive the clip; the assert clears it only for an entry it
 * is about to drive. Do not "tidy" one to match the other. */
static void pa_assert_scan(seq8_instance_t *inst, int track, int clip) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        if (!pa_key_hit(inst, i, track, clip)) continue;
        pa_entry_t *e = &inst->pa_entries[i];
        if (!e->count) continue;
        if (!(e->flags & PA_FLAG_ACTIVE)) continue;
        uint16_t tgt = e->target;
        if (tgt >= PA_MAX_TARGETS) continue;
        uint16_t back;
        uint32_t ws = 0, wl = 0, st = 0;
        if (pa_export_window(&inst->tracks[track], e, &ws, &wl, &st) && wl &&
            pa_eval_from(e, ws, ws, wl, pa_target_stepped(inst, tgt), &back)) back = pa_scaled(e, back);
        else if (!pa_rest_value(inst, e, &back)) continue;
        /* Playback must re-send after this, not believe its cache. */
        e->last_sent_valid = 0;
        if (!pa_target_is_midi(inst->pa_targets[tgt], NULL))
            pa_emit_rest(inst, tgt, back, clip);
    }
}

/* A transport stop: release only, there is no incoming clip.
 * AUDIO THREAD ONLY. Defers to the next block if a store write is in flight. */
static void pa_release_track(seq8_instance_t *inst, int track, int clip) {
    if (pa_read_seq(inst) & 1u) {           /* a write is in flight: retry next block */
        inst->pa_release_clip[track] = (uint8_t)clip;
        __atomic_or_fetch(&inst->pa_release_mask, (uint8_t)(1u << track), __ATOMIC_RELEASE);
        return;
    }
    pa_release_scan(inst, track, clip, -1);
    at_auto_release(&inst->tracks[track]);   /* Stop: recorded pad pressure back to 0 */
}

/* ⭐⭐ A CLIP SWITCH IS **ONE** DECISION, NOT TWO. AUDIO THREAD ONLY.
 *
 * ⚠⚠ THE BUG THIS SHAPE EXISTS TO PREVENT, found by review before it shipped:
 * when the release and the assert each sampled the seqlock for themselves, a
 * store write landing between them made the release defer to the next block while
 * the assert pushed NOW. The ring then carried assert(new) … release(old), and JS
 * keeps the LAST value per target — so the parameter landed on the OUTGOING
 * clip's rest. That is precisely the bug this whole feature fixes, reappearing
 * under a knob turn. The window was not exotic: every pa_set/pa_rest/pa_active
 * from a hand on a knob opens it.
 *
 * So: ONE seqlock sample, and BOTH halves happen or NEITHER does. Deferral uses
 * a single mask with both clip indices, so they can never be applied with
 * mismatched clips either. */
static void pa_switch_track(seq8_instance_t *inst, int track, int from, int to) {
    if (from == to) return;                 /* a relaunch of the same clip: nothing hands over */
    if (pa_read_seq(inst) & 1u) {
        inst->pa_release_clip[track] = (uint8_t)from;
        inst->pa_assert_clip[track]  = (uint8_t)to;
        __atomic_or_fetch(&inst->pa_switch_mask, (uint8_t)(1u << track), __ATOMIC_RELEASE);
        return;
    }
    pa_release_scan(inst, track, from, to);
    pa_assert_scan(inst, track, to);        /* second, so the incoming value wins the ring */
}

/* The transport stops from either thread (a button on the SPI thread, a stale
 * clock on the audio thread). Both leave a request here and the audio thread
 * serves it at the top of its next block, so the ring keeps its one producer. */
static void pa_release_request(seq8_instance_t *inst, int track, int clip) {
    inst->pa_release_clip[track] = (uint8_t)clip;
    __atomic_or_fetch(&inst->pa_release_mask, (uint8_t)(1u << track), __ATOMIC_RELEASE);
}

/* A clip switch seen from the SPI thread: leave BOTH indices and ONE mask bit, so
 * the audio thread applies them together or not at all. */
static void pa_switch_request(seq8_instance_t *inst, int track, int from, int to) {
    if (from == to) return;
    inst->pa_release_clip[track] = (uint8_t)from;
    inst->pa_assert_clip[track]  = (uint8_t)to;
    __atomic_or_fetch(&inst->pa_switch_mask, (uint8_t)(1u << track), __ATOMIC_RELEASE);
}

static void pa_release_service(seq8_instance_t *inst) {
    /* Per-entry releases: a deactivated or cleared parameter goes back to
     * rest now, whether or not the transport runs. */
    const int release_due = __atomic_exchange_n(&inst->pa_release_due, 0, __ATOMIC_ACQ_REL);
    for (int i = 0; release_due && i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (!__atomic_load_n(&e->release, __ATOMIC_ACQUIRE)) continue;
        __atomic_exchange_n(&e->release, 0, __ATOMIC_ACQ_REL);
        if (!e->used) continue;
        uint16_t tgt = e->target, back;
        if (tgt >= PA_MAX_TARGETS) continue;
        e->last_sent_valid = 0;
        if (pa_midi_give_back(inst, (int)e->track, e, -1)) continue;   /* a MIDI lane released */
        if (!pa_rest_value(inst, e, &back)) continue;
        pa_emit_rest(inst, tgt, back, (int)e->clip);
    }
    /* Release-only requests (a transport stop). */
    uint8_t mask = __atomic_exchange_n(&inst->pa_release_mask, 0, __ATOMIC_ACQ_REL);
    for (int t = 0; t < NUM_TRACKS; t++)
        if (mask & (1u << t)) pa_release_track(inst, t, (int)inst->pa_release_clip[t]);

    /* ⭐⭐ DEFERRED CLIP SWITCHES: BOTH HALVES OR NEITHER, per track.
     *
     * ⚠ The seqlock is tested ONCE for the whole batch, and the mask is only
     * CLEARED when we can act on it. Testing it per half — or clearing the mask
     * and then letting each half decide — is what allowed assert-before-release,
     * and with it the parameter landing on the clip the user just left. If a store
     * write is in flight the bits stay set and the next block tries again; a
     * deferral costs one audio block (~ms), which is why waiting is affordable and
     * splitting is not. */
    if (!(pa_read_seq(inst) & 1u)) {
        uint8_t smask = __atomic_exchange_n(&inst->pa_switch_mask, 0, __ATOMIC_ACQ_REL);
        for (int t = 0; t < NUM_TRACKS; t++) {
            if (!(smask & (1u << t))) continue;
            pa_release_scan(inst, t, (int)inst->pa_release_clip[t], (int)inst->pa_assert_clip[t]);
            pa_assert_scan(inst, t, (int)inst->pa_assert_clip[t]);
        }
    }
}


/* ---- automation lanes that grow (a long song region) ---- */

/* FEEDER: a lane three quarters full gets room for twice its points, up to
 * PA_POINTS_MAX: a block made (or more of it committed) here, adopted by the
 * SPI thread (pa_grow_apply). One answer per lane at a time. */
static void pa_grow_service(seq8_instance_t *inst) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (!__atomic_load_n(&e->used, __ATOMIC_ACQUIRE) || __atomic_load_n(&inst->pg_pending[i], __ATOMIC_ACQUIRE)) continue;
        const uint32_t cnt = __atomic_load_n(&e->count, __ATOMIC_RELAXED);
        const uint32_t pc = __atomic_load_n(&e->pcap, __ATOMIC_ACQUIRE);
        const uint32_t need = __atomic_load_n(&inst->pg_want[i], __ATOMIC_ACQUIRE);   /* a copy waiting on it */
        if (!pc || pc >= PA_POINTS_MAX || (cnt * 4 < pc * 3 && need <= pc)) continue;
        /* A copy waiting on this lane is always answered (once): the memo of a
         * larger refusal elsewhere must not leave it waiting forever. Growth
         * as a lane fills is not retried while the budget refused lately. */
        if (need > pc) { if (__atomic_load_n(&inst->pg_refused[i], __ATOMIC_ACQUIRE)) continue; }
        else if (!cb_retry_ok(&g_memo_lane)) continue;
        uint32_t dh = inst->pg_done_head;
        if (dh - __atomic_load_n(&inst->pg_done_tail, __ATOMIC_ACQUIRE) >= 16) return;
        uint32_t want = pc * 2;
        while (want < need) want *= 2;
        if (want > PA_POINTS_MAX) want = PA_POINTS_MAX;
        const uint8_t gen = __atomic_load_n(&inst->pg_gen[i], __ATOMIC_ACQUIRE);
        void *b = __atomic_load_n(&e->pblk, __ATOMIC_ACQUIRE);
        int fresh = !b, ok;
        if (fresh) b = pb_reserve();
        ok = b && pb_commit(b, want);
        if (!ok && fresh) { cb_free(b); b = NULL; }
        cb_note_result(&g_memo_lane, ok);
        inst->pg_done[dh % 16].i = (uint16_t)i; inst->pg_done[dh % 16].gen = gen;
        inst->pg_done[dh % 16].fresh = (uint8_t)fresh; inst->pg_done[dh % 16].ok = (uint8_t)ok;
        inst->pg_done[dh % 16].cap = want; inst->pg_done[dh % 16].blk = b;
        __atomic_store_n(&inst->pg_pending[i], 1, __ATOMIC_RELEASE);
        __atomic_store_n(&inst->pg_done_head, dh + 1, __ATOMIC_RELEASE);
    }
}

/* SPI thread, each block: adopt the lanes' new room, under the writer lock
 * (TRYLOCK: refused, it waits for the next block). A fresh block takes the
 * lane's points across; an answer for a lane freed since goes back. */
static void pa_grow_apply(seq8_instance_t *inst) {
    if (inst->pg_done_tail == __atomic_load_n(&inst->pg_done_head, __ATOMIC_ACQUIRE)) return;
    if (!pa_trylock(inst)) return;
    pa_write_begin(inst);
    for (;;) {
        uint32_t t = inst->pg_done_tail;
        if (t == __atomic_load_n(&inst->pg_done_head, __ATOMIC_ACQUIRE)) break;
        const int i = inst->pg_done[t % 16].i;
        const int fresh = inst->pg_done[t % 16].fresh, ok = inst->pg_done[t % 16].ok;
        const uint32_t cap = inst->pg_done[t % 16].cap;
        void *b = inst->pg_done[t % 16].blk;
        pa_entry_t *e = &inst->pa_entries[i];
        const int current = inst->pg_done[t % 16].gen == inst->pg_gen[i] && e->used;
        if (ok && fresh && !(current && !e->pblk)) {      /* not adopted: give it back first */
            if (!cb_rel_push(inst, b)) break;
        } else if (ok && fresh) {
            pa_point_t *np = (pa_point_t *)((char *)b + g_cb_pg);
            memcpy(np, e->points, (size_t)e->count * sizeof(pa_point_t));
            e->pblk = b;
            __atomic_store_n(&e->points, np, __ATOMIC_RELEASE);
            __atomic_store_n(&e->pcap, cap, __ATOMIC_RELEASE);
        } else if (ok && current && e->pblk == b && cap > e->pcap) {
            __atomic_store_n(&e->pcap, cap, __ATOMIC_RELEASE);   /* the points are already there */
        } else if (!ok && current) {
            inst->cb_full = 1;
            inst->pg_refused[i] = 1;
        }
        /* every answer naming this lane clears it: a stale one too (the lane
         * freed and reused meanwhile), or the slot would never grow again */
        __atomic_store_n(&inst->pg_pending[i], 0, __ATOMIC_RELEASE);
        __atomic_store_n(&inst->pg_done_tail, t + 1, __ATOMIC_RELEASE);
    }
    pa_write_end(inst);
    pa_unlock(inst);
}
