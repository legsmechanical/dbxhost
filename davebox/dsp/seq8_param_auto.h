#ifndef SEQ8_PARAM_AUTO_H
#define SEQ8_PARAM_AUTO_H

/* seq8_param_auto.h — per-parameter automation store: sizes and types.
 *
 * Split from seq8_param_auto.c because the instance struct embeds the pool,
 * so the types must be visible before it while the functions need the
 * instance type. Included by seq8.c; NOT a translation unit.
 *
 * The model, per docs/working/param-automation-spec.md: automation is one
 * thing you do to a parameter, and every parameter the editor shows can carry
 * it. There are no lanes and no 8-lane cap — an entry is created the moment a
 * parameter is automated, keyed by WHAT it addresses rather than by a knob
 * index.
 *
 * A target is an opaque string owned by JS: "<slot>:<comp>:<key>" for a chain
 * parameter, "bus:<n>:<field>" for a bus level, "cc:<n>" / "at" for the MIDI
 * Out device. The DSP interprets ONLY the cc:/at forms, which it can emit
 * itself; everything else it evaluates and stages for JS to push, because a
 * module DSP has no way to set another chain slot's parameters (the host API
 * gives it MIDI callbacks and nothing else — see plugin_api_v1.h).
 *
 * Storage is a fixed pool: entries and their points are resident, never
 * malloc'd. Writes arrive on the SPI thread via set_param, where allocation is
 * not safe, and playback reads them from the audio thread.
 *
 * Rest values: playback WRITES real parameters, and for a chain parameter that
 * write persists in the slot's own state. So an entry records the value the
 * parameter held when it was first automated, and that value is restored when
 * automation is deactivated, cleared, or the transport stops. Without it a
 * parameter would simply be stranded wherever the playhead left it.
 */

#define PA_MAX_ENTRIES     640   /* automated (track, clip, target) triples in a project */
/* The furthest tick a lane can hold: well past the longest clip (16,384
 * steps at 384 ticks a step), and safe to add a span to without wrapping. */
#define PA_TICK_MAX        0x7FFFFFFFu
#define PA_ENTRY_POINTS    512   /* points a lane holds in itself */
#define PA_POINTS_MAX      (PA_ENTRY_POINTS * 64)   /* ...and grown (a long song region), at most */   /* points per entry: 16 bars at 1/32, or a dense recorded sweep */
#define PA_MAX_TARGETS      64   /* distinct parameters automated anywhere in the project */
#define PA_TARGET_LEN       64   /* "<slot>:<comp>:<key>" — longest real target seen is 37 (a JV-880 nvram key) */
#define PA_SHAPE_MAX_SAMPLES 1024 /* tN_cC_pa_shape_<n>: the most samples a lane's shape may ask for */
#define PA_VAL_MAX       16383   /* values are 14-bit normalized; JS maps to/from wire units */
#define PA_VAL_UNSET     0xFFFF
#define PA_UNDO_ENTRIES     16   /* automated params per clip an undo slot can hold */
#define PA_RING_SLOTS      256   /* staged (target, value) changes awaiting the JS push; > 8 tracks x PA_TICK_MAX_STAGE x a few ticks */
#define PA_TICK_MAX_STAGE   16   /* changes one tick may stage — see pa_playback_scan */
/* Chain parameters the engine writes ITSELF, per render_block (pa_emit_chain).
 * Past this the rest of the block's values take the ring: each write costs
 * whatever the target module's set_param costs, on the audio thread. */
#define PA_HOST_WRITES_PER_BLOCK 32
/* Direct writes held back to land with a SWUNG step's notes — see
 * pa_emit_chain_swung. One per target at most; a full queue writes at once. */
#define PA_DEFER_MAX 16
typedef struct {
    uint64_t fire_at;     /* in the owning track's pfx.sample_counter */
    uint16_t target, val;
    uint8_t  track, used;
} pa_defer_t;
/* A RESOLUTION: where one target lives and how its 14-bit value becomes the
 * string the parameter takes. Only JS has the metadata (a module's
 * chain_params), so JS pushes one of these per target it can describe
 * (set_param "pa_resolve"); the engine never guesses. Runtime only — never
 * saved; JS resolves again after a load. `name` is the target it was made
 * for: an id is reused when its target is freed or renamed, and a resolution
 * for the old name must not be applied to the new one. */
#define PA_RES_FLOAT 0   /* min + (max-min)*t, quantised to step            */
#define PA_RES_INT   1   /* round(min + (max-min)*t)                        */
#define PA_RES_ENUM  2   /* round(t * (nopt-1)) — an option index           */
typedef struct {
    uint8_t valid;
    uint8_t kind;
    uint8_t slot;
    double  min, max, step;          /* ENUM: max = nopt-1, min = 0 */
    char    key[PA_TARGET_LEN];      /* the chain key: "synth:cutoff", "move_fx:1:volume" */
    char    name[PA_TARGET_LEN];     /* the target this describes */
} pa_res_t;
/* The lane clock RESETS ON PLAY (Josh, 2026-09-03: "reset on play"): a lane
 * slower than x1 spans several clip cycles, and the clip and its lanes must
 * start together — at every transport start (all tracks) and every clip
 * launch (that track). Two fields, one macro, so no site can reset half. */
#define PA_LANE_CLOCK_RESET(tr) do { (tr)->pa_cycle = 0; (tr)->pa_last_ct = 0; (tr)->pa_origin = 0; } while (0)
/* A clip LAUNCH: cycled lanes restart from their beginning at Launch 1-bar
 * (launch_quant 5), and stay in step with the song at every other setting. */
#define PA_LANE_ORIGIN_AT_LAUNCH(inst, tr) do { (tr)->pa_origin = (inst)->launch_quant == 5 \
        ? (uint32_t)(inst)->global_tick * (uint32_t)TICKS_PER_STEP + (uint32_t)(inst)->master_tick_in_step : 0; } while (0)
#define PA_LANE_CLOCK_RESET_ALL(inst) do { for (int _pt = 0; _pt < NUM_TRACKS; _pt++) PA_LANE_CLOCK_RESET(&(inst)->tracks[_pt]); } while (0)

#define PA_LIVE_MAX          8   /* targets one track can have under a hand at once */
/* pa_store_full is a REASON, not a bit (2026-09-05): JS turns it into words on
 * the OLED. A refused write used to be one console line nobody saw, and Josh
 * spent an evening on "automation isn't being recorded — sometimes it works".
 * It was the 64-target table, filled by a session of experimenting: targets
 * were never freed and a cleared lane kept its entry as a zombie. */
#define PA_FULL_ENTRIES      1   /* PA_MAX_ENTRIES (track,clip,target) triples */
#define PA_FULL_TARGETS      2   /* PA_MAX_TARGETS distinct parameters */
#define PA_FULL_POINTS       3   /* PA_ENTRY_POINTS in one lane */
#define PA_FULL_HANDS        4   /* PA_LIVE_MAX targets under a hand on one track */
#define PA_LIVE_RECORD       1   /* the knob is writing along the playhead */
#define PA_LIVE_OVERRIDE     2   /* the knob is overriding; automation resumes on release */

/* CAPTURE (plan 6e, Josh 2026-09-11: "same as move native and davebox
 * retrospective note capture"). A knob turned while the transport runs and
 * Record is OFF is an OVERRIDE hand: it was heard, and until now it was
 * discarded on release. Capture keeps it — the same cell snap the recorder
 * uses, written to this buffer instead of the lane — so a Capture tap can
 * commit what was just played into the real lanes.
 *
 * PLAYING ONLY (Josh's ruling): a knob moved while stopped has no timeline,
 * and stopped moves already mean "move the resting value".
 *
 * ONE LOOP PER PARAMETER (Josh's ruling): points are keyed by CLIP TICK, so a
 * second lap round the loop overwrites the cells the first one wrote —
 * exactly what recording would have done. That is what bounds this buffer:
 * a 256-step clip at a cell per half step cannot outnumber PA_CAP_POINTS
 * however long the knob is held. A grown clip (a long song region) can: past
 * 256 steps of sweep the capture is full and says so (pa_cap_full), until
 * lanes grow with the song pool. */
#define PA_CAP_LANES         8   /* parameters that can be captured at once, all tracks */
#define PA_CAP_POINTS      512   /* cells one captured parameter can hold — one full clip */

#define PA_FLAG_ACTIVE     0x01  /* cleared by Mute+knob: kept, but not played */
#define PA_FLAG_SMOOTH     0x02  /* RESERVED (pav:1 only): Smooth on. The envelope
                                  * model glides always; a pav:1 file carries the
                                  * bit and the conversion (pa_migrate_v1) reads it.
                                  * Never reuse the value. */
#define PA_FLAG_UNLINKED   0x04  /* Link: Off — the lane stays put when its notes
                                  * move (plan 6c, Josh 2026-09-11). Clear = linked,
                                  * the default: every existing file reads linked. */
#define PA_FLAG_WRAP_RESET 0x08  /* Wrap: Reset — the last value holds to the loop
                                  * end, then the lane jumps back to its start (a new
                                  * lane's default). Clear = Carry: it glides from the
                                  * last point into the start across the loop end. */
#define PA_FLAG_PUNCH      0x10  /* RESERVED (pav:1 only): Mode: Punch. Read by the
                                  * conversion; never reuse the value. */
#define PA_FLAG_KEEP       0x20  /* CLEARED, KEPT (Josh, 2026-09-25: Clear "clears
                                  * the automation data on the lane (undoable) but
                                  * leaves it in place to add new automation to").
                                  * An entry with no points and this bit is a real,
                                  * listed, saved lane with all its settings — it
                                  * just plays nothing. Without it a pointless
                                  * entry is a retired zombie. Older builds ignore
                                  * the bit and drop the empty lane on load. */

typedef struct {
    uint32_t tick;               /* clip-relative tick: a long song region passes 65,535 */
    uint16_t val;                /* 0..PA_VAL_MAX */
} pa_point_t;

/* One staged change: a parameter the DSP cannot write itself, and the value it
 * should now hold. Produced on the audio thread, consumed on the SPI thread. */
typedef struct {
    uint16_t target;
    uint16_t val;
} pa_change_t;

/* A target currently under a hand on one track. Written on the SPI thread
 * (pa_live / pa_live_end), read on the audio thread: the playback scan skips a
 * live target — touch wins — and, in RECORD mode, the latch writes `val` along
 * the playhead one cell at a time. last_snap is audio-thread owned. */
typedef struct {
    uint8_t  used;
    uint8_t  mode;               /* PA_LIVE_RECORD / PA_LIVE_OVERRIDE */
    uint16_t target;             /* interned target id */
    uint16_t val;                /* the live value, 0..PA_VAL_MAX */
    uint32_t last_snap;          /* last cell written (RECORD); 0xFFFFFFFF = none */
    /* DRUM CYCLE SNAPSHOT: the active pad's (loop start, length, step) in
     * ticks at the moment the hand went down — what a NEW lane recorded by
     * this hand is given as its cycle. Written on the SPI thread BEFORE the
     * `used` release store, like `target`. cyc_len 0 = not a drum track. */
    uint32_t cyc_off, cyc_len, cyc_st;   /* ticks */
} pa_live_t;

/* One parameter's captured sweep, awaiting a Capture tap. Written on the
 * AUDIO thread (pa_record_tick, under the writer lock, alongside the
 * recorder's own writes), read and consumed on the SPI thread by the commit.
 * `cell` travels with the lane because the commit must clear the same range
 * width the capture wrote at — the clip's tps can change under it. */
typedef struct {
    uint8_t  used;
    uint8_t  track;
    uint8_t  clip;
    uint16_t target;             /* index into pa_targets */
    uint16_t count;
    uint32_t cell;               /* cell width in ticks, as written */
    /* The drum cycle the points were captured against (the lane's own, or the
     * hand's snapshot for a new lane); cyc_len 0 = none. The commit gives it
     * to a lane that has none yet. */
    uint32_t cyc_off, cyc_len, cyc_st;   /* ticks */
    pa_point_t points[PA_CAP_POINTS];
} pa_cap_t;

/* What a per-tick scan needs of an entry, packed (see pa_keys). */
typedef struct { uint8_t used, track, clip; } pa_key_t;

typedef struct {
    uint8_t  used;
    uint8_t  track;
    uint8_t  clip;
    uint8_t  flags;
    uint16_t target;             /* index into pa_targets */
    uint16_t count;
    /* Independent loop window and resolution. Zero means "follow the clip",
     * which is the whole of v1 behaviour — nothing in the UI writes these yet.
     * They exist so that per-parameter polymetric automation, which the old
     * lane system could do, can be restored later as UI work rather than as a
     * storage change. */
    uint32_t loop_len;           /* ticks */
    uint32_t loop_off;
    uint16_t resolution;
    /* A DRUM lane's step, in ticks: the unit of the pad it was recorded on
     * (Punch lasts one; the AUTOMATION bank's grid counts in it). With
     * loop_len/loop_off it is the lane's CYCLE — a snapshot, never a follow:
     * on a drum track every lane carries one, set when it is first written,
     * and nothing but its own Loop / Match changes it. 0 on melodic lanes. */
    uint32_t step_ticks;
    /* Last value playback sent, so an unchanged parameter is not re-pushed
     * every tick — at ~2.9 ms a push, that is the difference between a
     * working feature and a stalled one. Audio-thread owned. */
    uint16_t last_sent;
    uint8_t  last_sent_valid;
    /* Set on the SPI thread when the parameter must go back to rest NOW
     * (deactivated, cleared): the audio thread — the ring's one producer —
     * stages the rest on its next block and clears this. Its own byte, not a
     * flag bit, so the two threads never read-modify-write the same byte. */
    uint8_t  release;
    /* THE SCALE (Josh, 2026-09-05: "automation scale 0-200 % that scales the
     * value of all automation on the lane up or down"). Stored as percent
     * MINUS 100, so a zeroed entry — every entry a v1 file loads, and every
     * fresh one — is 100 % and bit-identical to before this field existed.
     * The recorded points are never touched: the scale is applied at EVAL
     * (playback) and on the way OUT (pa_export), out = clamp(v * pct / 100).
     * -100..+100 ⇒ 0..200 %. */
    int8_t   scale_off;
    /* BIPOLAR (Josh, 2026-09-05, automating pan: "scale toward center and out
     * rather than full knob travel"). A parameter with a centre — pan, pitch,
     * anything whose range straddles a rest point — scales its DISTANCE FROM
     * THAT CENTRE, not its distance from zero. Only JS knows a parameter's
     * centre (the DSP holds 14-bit values and no metadata), so JS sends it
     * with the scale as an optional 4th token of pa_scale. Stored as centre+1
     * so a zeroed entry — every fresh one, every v1 file — reads as UNIPOLAR. */
    uint16_t scale_ctr1;
    /* What the lane gives back when no resting value was recorded for its
     * target (pa_knob), + 1; 0: its first point's (pa_rest_value). A song's
     * combined lane holds the give-back of the region that ended its span */
    uint16_t rest1;
    /* The points: the lane's own (pts_inl), or its block once it has grown
     * past PA_ENTRY_POINTS (pblk, made by the feeder; pcap points usable).
     * Never copy a lane with = or memcpy: pa_entry_copy keeps each lane's
     * points in its own storage. */
    pa_point_t *points;
    void      *pblk;
    uint32_t   pcap;
    pa_point_t pts_inl[PA_ENTRY_POINTS];
} pa_entry_t;

/* A lane the user can see: it has points, or it was cleared and kept. */
static inline int pa_entry_live(const pa_entry_t *e) {
    return e->used && (e->count || (e->flags & PA_FLAG_KEEP));
}

#define PA_SCALE_MIN   0
#define PA_SCALE_MAX 200
static inline int pa_scale_pct(const pa_entry_t *e) { return 100 + (int)e->scale_off; }
/* The lane's law: unipolar out = clamp(v × pct / 100); bipolar
 * out = clamp(c + (v − c) × pct / 100). 100 % is the identity either way. */
static inline uint16_t pa_scaled(const pa_entry_t *e, uint16_t v) {
    if (e->scale_ctr1) {
        int32_t c = (int32_t)e->scale_ctr1 - 1;
        int32_t s = c + ((int32_t)v - c) * (int32_t)pa_scale_pct(e) / 100;
        return (uint16_t)(s < 0 ? 0 : s > PA_VAL_MAX ? PA_VAL_MAX : s);
    }
    uint32_t s = (uint32_t)v * (uint32_t)pa_scale_pct(e) / 100u;
    return (uint16_t)(s > PA_VAL_MAX ? PA_VAL_MAX : s);
}

/* The raw value that PLAYS as `v` through the lane's scale (pa_scaled's
 * inverse, to the nearest step). Scale 0 % has no inverse: `v` itself. */
static inline uint16_t pa_unscaled(const pa_entry_t *e, uint16_t v) {
    const int32_t pct = (int32_t)pa_scale_pct(e);
    if (pct <= 0) return v;
    int32_t c = e->scale_ctr1 ? (int32_t)e->scale_ctr1 - 1 : 0;
    int32_t d = ((int32_t)v - c) * 100, r = c + (d >= 0 ? (d + pct / 2) / pct : (d - pct / 2) / pct);
    return (uint16_t)(r < 0 ? 0 : r > PA_VAL_MAX ? PA_VAL_MAX : r);
}


#endif /* SEQ8_PARAM_AUTO_H */
