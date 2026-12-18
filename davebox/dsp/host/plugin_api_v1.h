/*
 * Schwung Plugin API v1
 *
 * Stable ABI for DSP modules loaded by the host runtime.
 * Modules are .so files loaded via dlopen(). Export move_plugin_init_v2(): it is
 * required for Signal Chain and recommended everywhere else. The v1 entry point,
 * move_plugin_init_v1(), is deprecated and kept only for old modules.
 * Audio FX and MIDI FX have their own headers: audio_fx_api_v2.h and
 * midi_fx_api_v1.h.
 */

#ifndef MOVE_PLUGIN_API_V1_H
#define MOVE_PLUGIN_API_V1_H

#include <stdint.h>
#include <stddef.h>   /* offsetof, for the host_api_v1_t static asserts */

#define MOVE_PLUGIN_API_VERSION 1

/* Audio constants */
#define MOVE_SAMPLE_RATE 44100
#define MOVE_FRAMES_PER_BLOCK 128
#define MOVE_AUDIO_OUT_OFFSET 256
#define MOVE_AUDIO_IN_OFFSET (2048 + 256)
#define MOVE_AUDIO_BYTES_PER_BLOCK 512

/* MIDI source identifiers */
#define MOVE_MIDI_SOURCE_INTERNAL 0
#define MOVE_MIDI_SOURCE_EXTERNAL 2
#define MOVE_MIDI_SOURCE_HOST 3  /* Host-generated (clock, etc) */
#define MOVE_MIDI_SOURCE_FX_BROADCAST 4  /* Broadcast to audio FX only (skip synth) */
/* A physical knob (notes 0-7) or jog (note 9) capacitive-touch edge, sent
 * ONLY to a sound generator that declared capabilities.touch_observe. It skips
 * the MIDI FX, the LFO retrigger, Pre-mode injection and the audio FX, so a
 * touch is never mistaken for a played note 0-9 by anything else in the slot;
 * this source value is how the generator tells the two apart. */
#define MOVE_MIDI_SOURCE_TOUCH 5
/* To the slot's synth and audio FX, SKIPPING its MIDI FX
 * (move_host_ext_v1_t.midi_send_slot_direct). This host's own source: the
 * chain rewrites it to EXTERNAL before any module sees it. Its value sits far
 * from Schwung's, which number theirs upward from 0 (TOUCH took 5), so a
 * module built against Schwung's header never receives a value that means
 * something else here. */
#define MOVE_MIDI_SOURCE_DIRECT 64

/* Clock status identifiers for host_api_v1.get_clock_status() */
#define MOVE_CLOCK_STATUS_UNAVAILABLE 0  /* Clock output not available/configured */
#define MOVE_CLOCK_STATUS_STOPPED 1      /* Clock available, transport stopped */
#define MOVE_CLOCK_STATUS_RUNNING 2      /* Clock available, transport running */

/* Optional modulation callbacks for chain-owned runtime modulation buses.
 * Sub-plugins can publish temporary modulation contributions without writing
 * target base values directly.
 */
typedef int (*move_mod_emit_value_fn)(void *ctx,
                                      const char *source_id,
                                      const char *target,
                                      const char *param,
                                      float signal,
                                      float depth,
                                      float offset,
                                      int bipolar,
                                      int enabled);
typedef void (*move_mod_clear_source_fn)(void *ctx, const char *source_id);

/*
 * Host API - provided by host to plugin during initialization
 */
typedef struct host_api_v1 {
    uint32_t api_version;

    /* Audio constants */
    int sample_rate;
    int frames_per_block;

    /* Direct mailbox access (use with care) */
    uint8_t *mapped_memory;
    int audio_out_offset;
    int audio_in_offset;

    /* Logging */
    void (*log)(const char *msg);

    /* MIDI send functions
     * msg: 4-byte USB-MIDI packet [cable|CIN, status, data1, data2]
     * len: number of bytes (typically 4)
     * Returns: bytes queued, or 0 on failure
     */
    int (*midi_send_internal)(const uint8_t *msg, int len);
    int (*midi_send_external)(const uint8_t *msg, int len);

    /* Clock status query for sync-aware plugins.
     * Returns one of MOVE_CLOCK_STATUS_*.
     */
    int (*get_clock_status)(void);

    /* Optional runtime modulation callbacks (NULL if unsupported). */
    move_mod_emit_value_fn mod_emit_value;
    move_mod_clear_source_fn mod_clear_source;
    void *mod_host_ctx;

    /* Tempo query — returns current BPM (120.0 default).
     * STEADY: on a steady tempo it returns the same value every call, so a
     * module may resize a delay line from it per block without bending pitch.
     * A running clock is measured over a 16-beat window and held. Uses
     * sampler_get_bpm() fallback chain: running clock → set tempo → last
     * measured → settings → 120. NULL if host does not support tempo. */
    float (*get_bpm)(void);

    /* Inject a USB-MIDI packet into Move's MIDI_IN as if it came from
     * internal hardware (pads/knobs). The drain forces cable 0 so Move
     * treats the event as native input — no MIDI_OUT cable-2 echo.
     *
     * msg: 4-byte USB-MIDI packet [cable|CIN, status, data1, data2]
     *      The cable nibble is ignored (always forced to 0 by the drain).
     * len: must be 4
     * Returns: bytes queued, or 0 on failure (SHM unavailable, ring full).
     *
     * NULL if host does not support MIDI-IN injection (non-shadow host).
     * Rate-limited to 8 packets/tick at the drain; callers should not
     * burst more than that per render block. */
    int (*midi_inject_to_move)(const uint8_t *msg, int len);

    /* Return the receive channel for the slot owning this plugin instance.
     * -1 = All (no filter), 0-15 = specific channel byte, -2 = instance not
     * registered (e.g. master FX, host-level plugin).
     *
     * Use this to address Move tracks via midi_inject_to_move: the inject
     * channel must be the slot's recv channel, NOT the slot's
     * forward_channel (which is purely an internal synth-side routing hint,
     * e.g. minijv part 6). NULL if the host doesn't expose slot context. */
    int (*slot_recv_channel)(void *instance);

    /* Beats since transport start of the active clock source (Move's native
     * sequencer, or an internal module's emitted clock), derived from
     * 24-PPQN realtime ticks and interpolated per block. Returns < 0 when
     * no transport is running — callers must fall back (e.g. LFO free-run).
     * Appended in 2026-07; may be NULL on older hosts, always guard. */
    double (*get_beat_position)(void);

    /* NULL RUN at +120..+167 -- load-bearing, do not put a field here.
     *
     * Upstream Schwung ends this struct in `void *reserved[8]` starting at
     * exactly +120 (sizeof 184), because a module's copy of this header can
     * declare a field the host does not have and then call it behind its own
     * `if (host->fn)` guard. breakbeat does exactly that: its header appends
     * `float (*get_project_bpm)(void)` after get_beat_position, which resolves
     * to +120. With a live pointer at +120 the guard passes and the call lands
     * on whatever is there -- upstream saw a SIGSEGV on the SPI callback and a
     * boot loop; here it would have called midi_send_internal_slot with a
     * garbage slot and message pointer.
     *
     * So this fork keeps upstream's geometry: sizeof stays 184 and its two
     * extra callbacks sit in the LAST two slots of upstream's reserved run.
     * That is also what keeps a dAVEBOx binary safe under STOCK Schwung: there
     * +168/+176 are upstream's zeroed reserved[6]/[7], so the module's
     * `if (host->fn)` guard reads NULL instead of reading past the end of a
     * 184-byte struct. Every instance is zeroed by construction (BSS statics,
     * mm_init's memset, chain_host's memcpy of sizeof()).
     *
     * A NEW host capability goes in as a dlsym'd export, not a field here:
     * taking from the front of this run re-creates the +120 hazard, and
     * growing the struct past 184 makes dAVEBOx over-read on stock. */
    void *reserved[6];

    /* Send an internal MIDI message directly to one chain slot (0-based),
     * bypassing receive-channel matching. Same 4-byte message form as
     * midi_send_internal ([type-nibble, status, d1, d2]); system realtime
     * (Clock/Start/Continue/Stop) is broadcast to every slot exactly as
     * midi_send_internal does — transport has no slot. The slot's forward
     * channel remap and transpose still apply on delivery.
     * Returns len on success, 0 on failure. NULL if the host doesn't
     * support slot-addressed dispatch. */
    int (*midi_send_internal_slot)(int slot, const uint8_t *msg, int len);

    /* Move's "MIDI Clock Out" preference as a cached word: 1 = output (or
     * unknown/unavailable), 0 = off / input. The host refreshes it off the
     * audio thread (~1 s); a plugin may call this from render. NULL if the
     * host does not provide it — treat as 1. (2026-09-05: the chain used to
     * read Settings.json itself, from the SPI callback.) */
    int (*clock_output_enabled)(void);

} host_api_v1_t;

/* The geometry above is the contract; these are its enforcement (a memset
 * probe cannot be -- a real field at +120 reads NULL in a zeroed struct). */
_Static_assert(offsetof(host_api_v1_t, reserved) == 120,
               "host_api_v1_t NULL run must start at +120 (breakbeat reads +120)");
_Static_assert(offsetof(host_api_v1_t, midi_send_internal_slot) == 168,
               "fork fields must sit in upstream's reserved[6]/[7]");
_Static_assert(sizeof(host_api_v1_t) == 184,
               "host_api_v1_t must stay 184 bytes, the same as upstream");

/*
 * HOST EXTENSIONS — capabilities added after the struct above was frozen.
 *
 * The host_api_v1_t geometry cannot grow (see the note at `reserved`), so a new
 * host capability is handed over by a call the HOST makes into the module:
 * after create_instance, the host looks up MOVE_PLUGIN_HOST_EXT_V1_SYMBOL in
 * the module and, if the module exports it, calls it once with a pointer to a
 * move_host_ext_v1_t that lives as long as the host does. A module that does
 * not export the symbol is not called; a host that does not know the symbol
 * never calls it, and the module's stored pointer stays NULL.
 *
 * `size` is sizeof the struct the host was built with: a module reads a member
 * only if it lies inside `size`, so the struct can grow at its end.
 */
#define MOVE_PLUGIN_HOST_EXT_V1_SYMBOL "move_plugin_host_ext_v1"

struct move_midi_fx_offline_ev;   /* below: one event of an offline MIDI FX job */
struct move_offline_take;         /* below: an offline take (offline_take_*) */

typedef struct move_host_ext_v1 {
    uint32_t size;

    /* Set one parameter of chain slot `slot` (0-based) NOW, from the caller's
     * render_block or set_param — i.e. on the audio thread, in program order
     * with the caller's own midi_send_internal_slot calls. A value written
     * here before a note is sent to the same slot is in place when that note
     * is voiced.
     *
     * `key` is what a chain parameter write takes ("synth:cutoff",
     * "fx2:mix", "slot:volume", "move_fx:1:volume"...). Keys that LOAD or
     * replace anything (a module, a patch, a state blob) are refused: this
     * moves values, it does not change what is loaded. The write is
     * transient — it does not mark the slot as edited.
     *
     * Returns 1 if the write was dispatched, 0 if it was refused (bad slot,
     * a key this entry does not carry, key or value too long). A refusal
     * changes nothing. */
    int (*set_slot_param)(int slot, const char *key, const char *value);

    /* Declare the caller's own tempo, for a module that runs its own clock
     * (it sends Start / Clock / Stop through midi_send_internal). get_bpm()
     * then answers with exactly this — playing or stopped — instead of a
     * tempo measured from those ticks, which is block-quantized and unknown
     * until the first Start. Call it when the tempo changes; pass 0 to
     * withdraw (e.g. while following Move's clock, which the host measures
     * itself). A running Move transport still takes precedence. Callable from
     * render_block or set_param; it stores one value. The host withdraws it
     * when the module is unloaded. */
    void (*set_tempo)(float bpm);

    /* Send MIDI to chain slot `slot`'s INSTRUMENT, skipping the slot's MIDI
     * FX — the same message form and channel handling as
     * midi_send_internal_slot, delivered with MOVE_MIDI_SOURCE_DIRECT -- so
     * past the knob-mapping intercept that stands in front of the MIDI FX
     * too (CCs 71-78 / 102-109 reach the instrument). For a
     * sequencer that runs a slot's MIDI FX on what is PLAYED but not on what
     * it plays back (the effect's output was already recorded), and for
     * sending on what the effect handed back (midi_fx_host_route). Audio
     * thread; returns what midi_send_internal_slot returns. */
    int (*midi_send_slot_direct)(int slot, const uint8_t *msg, int len);

    /* Publish what the session's key, scale, tempo and transport are, for
     * every module that reads move_info.h (schwung_move_info()). `info`
     * points at a move_info_t (move_info.h) and `size` is the caller's
     * sizeof it; the host copies it, so the caller's struct need not live.
     * For a module that owns the session (an overtake sequencer) and so is
     * the truth about these, rather than Move's own set. Call it when a field
     * changes, not every block; pass NULL to withdraw (readers then get 0,
     * "not provided"). Audio thread or set_param: a copy under a seqlock, no
     * syscalls. The host withdraws it when the module is unloaded. */
    void (*set_move_info)(const void *info, size_t size);

    /* OFFLINE MIDI FX: run chain slot `slot`'s MIDI FX (loaded, not bypassed,
     * in order) on a note list, as fast as the CPU allows, against a virtual
     * transport -- for a sequencer that bakes a clip through them. Each
     * module runs as a private COPY (a separate load of its code, so none of
     * its globals are the live one's), given the live instance's parameters
     * and "state", fed Start at tick 0, Clock at 24 PPQN, `in`, and Stop at
     * `length_ticks`, and ticked `tail_ticks` past it for late note-offs, at
     * `bpm`. The live instances are not touched after begin returns.
     *
     * begin: the caller's set_param or render_block. Takes the live settings
     * (no I/O) and BORROWS `in` (sorted by tick, any count): the job thread
     * reads it until poll answers DONE, FAILED or IDLE, so it stays the
     * caller's, unchanged, until then (after a cancel too). Returns 1 queued,
     * 0 refused (a job is running or not yet taken, nothing active in the
     * slot, a setting that does not fit). One job at a time. The rendering
     * itself runs on a host thread, which keeps the output on its heap.
     * poll: any thread. Returns the state; on FAILED, *err is the reason
     * (MOVE_MIDI_FX_OFFLINE_ERR_*).
     * take: a DONE job's output HANDED OVER, off the SPI thread: *out (the
     * caller's to free(), NULL when empty) holds *out_count events in tick
     * order, and the job is IDLE again. A FAILED job goes back to IDLE with
     * *out_count = the reason. Any other state is left as it is. Neither
     * allocates nor frees. Returns the state it found.
     * cancel: any thread; the job ends at its next block, a finished one
     * unread (its output is the host's, freed by the next job). */
    int  (*midi_fx_offline_begin)(int slot, float bpm, uint32_t length_ticks, uint32_t tail_ticks,
                                  const struct move_midi_fx_offline_ev *in, int in_count);
    int  (*midi_fx_offline_poll)(int *err);
    void (*midi_fx_offline_cancel)(void);

    /* RECORD THE SESSION'S AUDIO to a WAV: the full mix after Master FX,
     * before master volume (what the sampler's Resample source records),
     * 16-bit stereo 44.1 kHz, at `path` (absolute; its directory is created).
     * For a sequencer that resamples what it plays, bar-exact.
     *
     * capture_start: the caller's render_block or set_param. Called during
     * render_block of block k, the take begins with the mix that block's
     * render is part of, so audio started in that render is its first frame.
     * `frames` > 0 ends the take after exactly that many frames, inside a
     * block if need be, so a loop is its exact length; 0 runs until
     * capture_stop. MIDI Stop does not end it, and the host draws and
     * announces nothing for it (no dot, no "saved"): the caller shows its
     * own. Returns 1 armed, 0 refused (the sampler is busy -- a recording,
     * a save, or the user's sampler menu is open -- or no path). One take at
     * a time, shared with the host's own sampler. File I/O happens on a host
     * thread; the caller learns the file is complete when
     * host_sampler_is_recording() goes false.
     * capture_stop: the same contexts; ends the caller's take at this block
     * (it never stops a recording the caller did not start). What capture_feed
     * was given earlier in the same render is in the file. */
    int  (*capture_start)(const char *path, uint32_t frames);
    void (*capture_stop)(void);

    /* capture_start, from one SOURCE instead of the mix. MOVE_CAPTURE_SLOT n =
     * chain slot n's output after its own FX, at its fader and pan -- no send
     * returns, no Master FX (a "dry" stem). A block the slot does not render
     * (parked, idle) is silence. MOVE_CAPTURE_MIX ignores `index` and is
     * exactly capture_start. Everything else -- contexts, timing, the one-take
     * rule, capture_stop -- is capture_start's. */
    int  (*capture_start_src)(const char *path, uint32_t frames, int kind, int index);

    /* AUDIO INTO A CHAIN SLOT: hand the host one block of interleaved stereo
     * int16 for slot `slot`, mixed into that slot's instrument output BEFORE
     * its FX -- so it runs through the slot's FX, fader, pan, mute, solo and
     * sends exactly like the slot's own instrument (and a Dry take records
     * it). Call it from render_block only; audio handed over in render k is
     * heard in k+1, the block a note sent in k is voiced in. Several calls for
     * one slot in one render add up. A slot with no instrument still plays
     * what it is fed, and is kept awake while it is fed and while its FX ring
     * out. Returns 1 taken, 0 refused (outside render_block, a bad slot). */
    int  (*slot_audio_feed)(int slot, const int16_t *lr, uint32_t frames);

    /* SEVERAL CHAIN SLOTS AT ONCE, each to its own WAV: stem i records slot
     * slots[i]'s INSTRUMENT before its FX (what MOVE_CAPTURE_SLOT_PRE takes)
     * to paths[i] (absolute; its directory is created), 16-bit stereo
     * 44.1 kHz, every stem the same length. For a sequencer's live take of
     * several tracks. Separate from capture_start: the two run side by side.
     *
     * stems_start: the caller's render_block or set_param, with capture_start's
     * timing (started in render k, the take's first frame is that render's).
     * n is 1..MOVE_STEMS_MAX. `frames` > 0 ends the take after exactly that
     * many frames; 0 runs until stems_limit or stems_stop. Returns 1 armed, 0
     * refused (a stem take still running or being written, bad arguments).
     * stems_limit: the same contexts; the take ends after `frames` frames in
     * all, counted from its first -- or now, if it has passed that already.
     * stems_stop: ends it at this block.
     * stems_state: any thread. MOVE_STEMS_*; `peaks` (may be NULL) gets each
     * stem's largest sample magnitude so far, up to `cap` -- 0 is a stem that
     * recorded silence. The files are complete when it leaves WRITING. A take
     * the disk fell behind on, or whose file would not open, is VOIDED as a
     * whole: every file removed, MOVE_STEMS_FAILED until the next start. */
    int  (*stems_start)(int n, const int *slots, const char *const *paths, uint32_t frames);
    void (*stems_limit)(uint32_t frames);
    void (*stems_stop)(void);
    int  (*stems_state)(uint16_t *peaks, int cap);

    /* AN OFFLINE TAKE: one chain slot's instrument recorded FASTER THAN REAL
     * TIME, on a host thread, by a private copy of the CALLER and copies of
     * the slot's modules. The copy of the caller (its own code, loaded again
     * with globals of its own) is created with config "{\"offline\":1}",
     * loads the caller's state (take->state, which the host writes to a file
     * of its own, off the audio thread) through set_param "offline_load"
     * <that file>, is given each line of take->setup ("key value") and then
     * set_param(take->key, take->val): the same command a real-time take
     * would get. Then the host renders it block by
     * block in the live order -- the slot's copy, then the caller's copy, whose
     * sends reach the slot's copy (heard the next block) through copies of the
     * slot's playing MIDI FX, as the chain plays them; the copy's slot:volume /
     * slot:pan writes move a Dry take's fader and pan -- and when the copy
     * calls capture_start_src(path, frames, kind, take->slot) the host writes
     * the slot copy's output at `kind` (MOVE_CAPTURE_SLOT_PRE / _FX, or
     * MOVE_CAPTURE_SLOT: after the FX at the slot's fader and pan as set,
     * mute and solo ignored) to `path`
     * from that block, `frames` long. What the copy feeds the slot
     * (slot_audio_feed) is mixed into the slot copy's next block, as live; a
     * slot with no instrument (or a bypassed one) is silence plus that feed.
     * The copy's sends to other slots, to Move or out go nowhere; its tempo
     * and move_info stay its own.
     *
     * offline_take_begin: the caller's set_param or render_block (it reads the
     * slot's settings there). take->state and take->setup are READ BY THE TAKE:
     * the caller keeps them unchanged until the state leaves RUNNING. Returns
     * 1 started, or a negative MOVE_OFFLINE_*
     * reason the slot cannot be copied (record it in real time instead).
     * offline_take_state: any thread. MOVE_OFFLINE_*; `done` / `total` (may be
     * NULL) the frames written and the take's length (0 until it starts). The
     * file is complete at DONE; FAILED removes it.
     * offline_take_cancel: any thread; the take ends, its file is removed, the
     * state returns to IDLE. A DONE / FAILED outcome is cleared by it too. */
    int  (*offline_take_begin)(const struct move_offline_take *take);
    int  (*offline_take_state)(uint32_t *done, uint32_t *total);
    void (*offline_take_cancel)(void);

    /* AUDIO THE CALLER COMPOSES, RECORDED: for a take started with
     * capture_start_src(path, frames, MOVE_CAPTURE_FEED, 0), hand the host the
     * take's next `frames` frames of interleaved stereo int16. The file is
     * exactly what was handed over, in order -- a render that feeds nothing
     * adds nothing (not silence), and `frames` may be under a block, so the
     * caller starts and ends the take on any frame it chooses (a sequencer
     * that lines up what it records with what it plays). Several calls in one
     * render append. render_block only. Returns 1 taken, 0 refused (no feed
     * take running, outside render_block, more than MOVE_CAPTURE_FEED_MAX
     * frames in one render). A refused feed is the caller's to handle: the
     * host keeps nothing of it. */
    int  (*capture_feed)(const int16_t *lr, uint32_t frames);

    /* OFFLINE MIDI FX, the output: see midi_fx_offline_begin. */
    int  (*midi_fx_offline_take)(struct move_midi_fx_offline_ev **out, int *out_count);
} move_host_ext_v1_t;

typedef struct move_offline_take {
    const char *state;        /* the caller's state, for its copy's offline_load */
    uint32_t    state_len;
    const char *setup;        /* "key value" lines for the copy after the load, or NULL */
    char  key[32];            /* the command its copy is given */
    char  val[512];
    int   slot;               /* the chain slot recorded (its instrument and feed) */
    int   kind;               /* MOVE_CAPTURE_SLOT_PRE, _SLOT_FX or _SLOT (Dry) */
    float bpm;                /* the copy's tempo until it declares its own */
    unsigned absent;          /* modules that must NOT play for the copy to sound the same
                               * (automation on them the caller cannot write itself): bit 0
                               * the instrument, bit n fx<n> (1..4); one that plays refuses
                               * the take, MOVE_OFFLINE_ERR_LANE */
} move_offline_take_t;

#define MOVE_OFFLINE_IDLE      0
#define MOVE_OFFLINE_RUNNING   1
#define MOVE_OFFLINE_DONE      2
#define MOVE_OFFLINE_FAILED    3
/* offline_take_begin's refusals: the slot's own (the chain's SLC_ERR_*), then the host's */
#define MOVE_OFFLINE_ERR_NO_SYNTH  -1  /* the chain could not be read */
#define MOVE_OFFLINE_ERR_MOD       -2
#define MOVE_OFFLINE_ERR_SPLIT     -3
#define MOVE_OFFLINE_ERR_MIDI_FX   -4
#define MOVE_OFFLINE_ERR_FX_MIDI   -5
#define MOVE_OFFLINE_ERR_LINE_IN   -6
#define MOVE_OFFLINE_ERR_TOO_BIG   -7
#define MOVE_OFFLINE_ERR_MFX_HOST  -8  /* its MIDI FX output goes to the caller (midi_fx_to_host / _host_route) */
#define MOVE_OFFLINE_ERR_LANE      -9  /* a module take->absent names plays */
#define MOVE_OFFLINE_ERR_BUSY      -20  /* a take is running, or its outcome not yet cleared */
#define MOVE_OFFLINE_ERR_ARGS      -21
#define MOVE_OFFLINE_ERR_NO_HOST   -22  /* no chain on the slot, or no export to read it */

#define MOVE_STEMS_MAX        8
#define MOVE_STEMS_IDLE       0
#define MOVE_STEMS_RECORDING  1
#define MOVE_STEMS_WRITING    2
#define MOVE_STEMS_FAILED    -1

#define MOVE_CAPTURE_MIX   0
#define MOVE_CAPTURE_SLOT  1
/* capture_start_src: chain slot n's INSTRUMENT, before its FX -- its output at
 * its synth level, no FX, fader, pan or sends (to bounce an instrument to audio
 * and keep its effects live). A block the instrument does not render is
 * silence. On a slot rendering without separate FX it is the slot's output. */
#define MOVE_CAPTURE_SLOT_PRE 2
/* chain slot n after its own FX, at unity: no fader, pan, mute or sends (a
 * bounce that goes on playing through the same slot's fader keeps its level). */
#define MOVE_CAPTURE_SLOT_FX  3
/* MOVE TRACK n (0-based; its Move FX bus) — the same three points for Move's
 * own instruments: after the bus's insert FX at its fader and pan (MOVE, the
 * bus's "dry" stem: no send returns, no Master FX), before the inserts (PRE:
 * the track as Move plays it), after the inserts at unity (FX). A block the
 * bus does not render (no Move audio, asleep) is silence. */
#define MOVE_CAPTURE_MOVE     4
#define MOVE_CAPTURE_MOVE_PRE 5
#define MOVE_CAPTURE_MOVE_FX  6
/* what the caller hands over with capture_feed, nothing else (`index` 0) */
#define MOVE_CAPTURE_FEED     7
#define MOVE_CAPTURE_FEED_MAX 512   /* frames capture_feed takes per render */

/* One event of an offline MIDI FX job (midi_fx_offline_*). */
typedef struct move_midi_fx_offline_ev {
    uint32_t tick;            /* 96 PPQN from the take's start */
    uint8_t  status, d1, d2;  /* a channel message; the clock is the host's to make */
    uint8_t  len;             /* 2 or 3 */
} move_midi_fx_offline_ev_t;

#define MOVE_MIDI_FX_OFFLINE_IDLE     0
#define MOVE_MIDI_FX_OFFLINE_QUEUED   1
#define MOVE_MIDI_FX_OFFLINE_RUNNING  2
#define MOVE_MIDI_FX_OFFLINE_DONE     3
#define MOVE_MIDI_FX_OFFLINE_FAILED   4
/* why a job FAILED */
#define MOVE_MIDI_FX_OFFLINE_ERR_LOAD     1   /* a module's copy could not be made or loaded */
#define MOVE_MIDI_FX_OFFLINE_ERR_CREATE   2   /* create_instance failed */
#define MOVE_MIDI_FX_OFFLINE_ERR_MEMORY   3   /* no room for the output */
#define MOVE_MIDI_FX_OFFLINE_ERR_CANCEL   4   /* cancelled */

typedef void (*move_plugin_host_ext_v1_fn)(const move_host_ext_v1_t *ext);

/*
 * SLOT MIDI — a chain slot's generated MIDI FX output, delivered to a module.
 *
 * The other direction from the extension above: not a service the module
 * calls, but something the host DELIVERS, like on_midi. A module that wants it
 * exports MOVE_PLUGIN_SLOT_MIDI_V1_SYMBOL; the host looks it up once after
 * create_instance, and a module that does not export it is never called.
 *
 * What arrives: the channel-voice messages a slot's MIDI FX GENERATED (from
 * the clock or from its per-block tick — never a transform of a note the slot
 * was sent), for every slot whose chain key `midi_fx_to_host` is 1. They have
 * already sounded on that slot's synth: this is a copy for a sequencer to
 * RECORD, not something to play.
 *
 * Called on the audio thread, once per message, right AFTER the module's own
 * render_block for the frame — never during it, whichever thread or call
 * stack the slot produced the message on. `slot` is 0-based; `msg` is 2 or 3
 * bytes. Realtime-safe code only.
 */
#define MOVE_PLUGIN_SLOT_MIDI_V1_SYMBOL "move_plugin_slot_midi_v1"

typedef void (*move_plugin_slot_midi_v1_fn)(void *instance, int slot,
                                            const uint8_t *msg, int len);

/*
 * Plugin API - implemented by plugin, returned to host
 */
typedef struct plugin_api_v1 {
    uint32_t api_version;

    /* Lifecycle */

    /* Called after dlopen, before any other calls
     * module_dir: path to module directory (e.g., "/data/.../modules/sf2")
     * json_defaults: JSON string from module.json "defaults" section, or NULL
     * Returns: 0 on success, non-zero on failure
     */
    int (*on_load)(const char *module_dir, const char *json_defaults);

    /* Called before dlclose */
    void (*on_unload)(void);

    /* Events */

    /* Called for each MIDI message
     * msg: 3 bytes [status, data1, data2]
     * len: number of bytes (typically 3)
     * source: MOVE_MIDI_SOURCE_INTERNAL or MOVE_MIDI_SOURCE_EXTERNAL
     */
    void (*on_midi)(const uint8_t *msg, int len, int source);

    /* Set a parameter by name (stringly-typed for v1 simplicity)
     * key: parameter name (e.g., "preset", "soundfont_path")
     * val: parameter value as string
     */
    void (*set_param)(const char *key, const char *val);

    /* Get a parameter by name
     * key: parameter name
     * buf: output buffer
     * buf_len: size of output buffer
     * Returns: length written, or -1 if not found
     */
    int (*get_param)(const char *key, char *buf, int buf_len);

    /* Get error message if module is in error state
     * buf: output buffer
     * buf_len: size of output buffer
     * Returns: length written, or 0 if no error
     */
    int (*get_error)(char *buf, int buf_len);

    /* Audio rendering */

    /* Render one block of audio
     * out_interleaved_lr: output buffer for stereo interleaved int16 samples
     *                     layout: [L0, R0, L1, R1, ..., L127, R127]
     * frames: number of frames to render (always MOVE_FRAMES_PER_BLOCK)
     */
    void (*render_block)(int16_t *out_interleaved_lr, int frames);

} plugin_api_v1_t;

/*
 * v1 entry point (deprecated). New modules export move_plugin_init_v2, below.
 *
 * host: pointer to host API struct (valid for plugin lifetime)
 * Returns: pointer to plugin API struct (must remain valid until on_unload)
 */
typedef plugin_api_v1_t* (*move_plugin_init_v1_fn)(const host_api_v1_t *host);

#define MOVE_PLUGIN_INIT_SYMBOL "move_plugin_init_v1"

/*
 * Plugin API v2 - Instance-based API for multi-instance support
 *
 * v2 plugins return an instance pointer from create_instance() and all
 * subsequent calls pass that instance pointer. This allows multiple
 * instances of the same plugin to coexist with independent state.
 *
 * Plugins can export BOTH v1 and v2 symbols during migration.
 * Hosts should prefer v2 when available.
 */

#define MOVE_PLUGIN_API_VERSION_2 2

typedef struct plugin_api_v2 {
    uint32_t api_version;

    /* Create instance - returns opaque instance pointer, or NULL on failure
     * module_dir: path to module directory
     * json_defaults: JSON string from module.json "defaults" section, or NULL
     */
    void* (*create_instance)(const char *module_dir, const char *json_defaults);

    /* Destroy instance - clean up and free instance */
    void (*destroy_instance)(void *instance);

    /* All callbacks take instance as first parameter */
    void (*on_midi)(void *instance, const uint8_t *msg, int len, int source);
    void (*set_param)(void *instance, const char *key, const char *val);
    int (*get_param)(void *instance, const char *key, char *buf, int buf_len);
    int (*get_error)(void *instance, char *buf, int buf_len);
    void (*render_block)(void *instance, int16_t *out_interleaved_lr, int frames);

} plugin_api_v2_t;

typedef plugin_api_v2_t* (*move_plugin_init_v2_fn)(const host_api_v1_t *host);

#define MOVE_PLUGIN_INIT_V2_SYMBOL "move_plugin_init_v2"

#endif /* MOVE_PLUGIN_API_V1_H */
