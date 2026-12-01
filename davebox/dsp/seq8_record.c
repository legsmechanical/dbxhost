/* seq8_record.c — THE RECORDER: a written-in copy's effects (MIDI DELAY,
 * SEQ ARP) played by the real engine, not a second, hand-written copy of it.
 * Part of the seq8.c single translation unit (included before
 * seq8_flatten.c); never compiled on its own. SPI thread only, one at a time,
 * a bounded amount per audio block: no allocation, no file I/O, no logging.
 *
 * A span with echoes or arpeggios is RECORDED from the song itself: a
 * scratch copy of the track plays the real arrangement — the regions' own
 * clips, effects, Iter, links and hand-offs (song_place_track and the rest of
 * song_tick's, one track) — through the player (track_play_tick /
 * track_advance_tick, pfx_note_on, the echo queue, arp_tick), from the
 * song's top, block by block at the song's tempo, faster than real time,
 * until every tail out of the span has ended.
 *
 * What it records is what the span ADDS on top of what sounds before it:
 * whatever was struck before the span, and what that queues, ends or
 * arpeggiates later, is a leftover (inst->rec_pre, carried by the queue's
 * events, a note's record, a ratchet's hit, a Retrig's offs) and is left
 * out — playing the copy, it sounds on live, from the region before, and the
 * copy's notes act on it as the span's did. Each note as SENT (before the
 * output's count, which then sounds the copy's notes and the leftovers
 * together as it did): a strike keyed on its key (FL_PAD_KEY), every note
 * it struck, ending when its key's note-off came (rec_key_end), which
 * playing it sends again; a note of no strike (an echo's, an arpeggio's,
 * FL_PAD_OWN) as it went out — on its tick, or queued at a block's start so
 * many blocks after its tick (note_t.pad[0], own_push) — in the order the
 * span sent it; an off of a pitch nothing of the span's sounds (a stray,
 * FL_PAD_OFF) as it went out. Echoes the span still had due past its end
 * are its TAIL (FL_PAD_TAIL), handed to the queue when the song leaves the
 * copy there (song_tail_out), with its echoes still sounding.
 *
 * The copy plays in the live track's own slot (so every per-track index the
 * engine takes from a track's place holds), swapped in for each slice and
 * out again, the live track put back as it was. Nothing it plays is sent:
 * the slot's output is captured; its lanes and pressure are not played (the
 * lanes are written by Flatten's own lane pass); the groove, the Conductor's
 * shift, mutes and Print are held off around it. */

static void track_play_tick(seq8_instance_t *inst, int t);
static void song_tail_out(seq8_instance_t *inst, int t, const clip_t *cl);
static void track_advance_tick(seq8_instance_t *inst, int t);

#define REC_EVQ   2048                 /* captured transitions in one simulated block */
#define REC_TAIL  (96u * 16u * 16u)    /* past the span: notes still sounding end within 16 bars, or are ended there */
#define REC_PEND  0xFFFFFFFFu          /* a stamp settled at the block's end */
#define REC_STRIKES 256                /* strikes with a note still sounding */
#define REC_OPEN    512                /* notes sounding at once (each as sent, before the output's count) */
#define REC_NOTES   CLIP_NOTE_CAP(CLIP_CAP_MAX)   /* as many as a copy holds */

/* A note-on or -off the copy sent, as sent (before the output's count). An
 * off says what it ends: kind REC_OFF_KEY a strike of key `tag` (sent by its
 * own note-off), REC_OFF_OWN a strike's of its pitch (its own off, queued),
 * REC_OFF_ANY whatever sounds the pitch that is no strike (an echo's, an
 * arpeggio's). */
enum { REC_OFF_ANY = 0, REC_OFF_KEY = 1, REC_OFF_OWN = 2 };
typedef struct { uint32_t stamp, seq; uint8_t on, pitch, vel, off, k; uint16_t tag; } rec_ev_t;

static struct {
    seq8_track_t scr;                  /* the copy, between slices */
    seq8_track_t live;                 /* the live track, during a slice */
    int64_t      x;                    /* ticks played (0: the span's start; below 0, the block before it) */
    uint32_t     base;                 /* the master tick of the span's start */
    uint32_t     limit;                /* the span, in ticks: a note starting there or later is not the copy's */
    uint64_t     accum;                /* the simulated clock's accumulator */
    uint8_t      in_tick, lost, done;
    uint32_t     cur;                  /* the tick being played */
    rec_ev_t     ev[REC_EVQ];
    int          evn;
    /* what the span has sounding, each note as sent: a strike's notes, or a
     * note of none (an echo, an arpeggio) */
    struct { uint32_t stamp, seq; uint8_t pitch, vel, valid, k; uint16_t tag; int16_t sk; uint8_t sc; } open[REC_OPEN];
    int          nopen;
    /* a strike (a key struck: its notes keyed on it), written once every
     * note of it has ended */
    struct { uint32_t tick, seq, end; uint16_t tag; uint8_t n, left, used, ended;
             struct { uint32_t gate; uint8_t pitch, vel; } c[MAX_GEN_NOTES]; } sk[REC_STRIKES];
    int          skn;
    song_flat_t *f;
    uint32_t     tend;                 /* past the last note written's start */
    uint8_t      tail_arp;             /* the span's end is a gap (or the song's): its arpeggio's tail is the copy's */
    /* what it sounded, as notes (one recording; then written into the row) */
    note_t       out[REC_NOTES];
    uint32_t     on, oi;               /* notes; written so far */
    uint16_t     tps;                  /* the row's step */
    int          nx;                   /* the track's region right at the span's end (a Combine), or -1 */
    uint8_t      placed, past;         /* the song has placed the copy; it is past the span's end */
    /* the song's state for the track while the copy plays (rec_sg_put) */
    uint8_t      sg_cur, sg_row, sg_lnk, sg_bits;
    uint32_t     sg_start, sg_stop_at;
    /* the order the span sent its notes in: written in it (a tick's strikes
     * struck in the order they were) — each note's place, and the notes
     * sorted by tick and place (a heapsort, resumable) */
    uint32_t     seqn, wseq, woff;
    uint32_t     oseq[REC_NOTES], offseq[REC_NOTES];
    /* when each note's on and off went out: on a tick (0), or queued, k
     * blocks after the last tick's (REC_KQ | k - 1): the copy's note queues
     * it so (own_push) */
    uint8_t      okon[REC_NOTES], okoff[REC_NOTES], wkon, wkoff;
    uint32_t     blk, ltick, lblk;     /* blocks played; the last tick played and its block */
    uint16_t     ix[REC_NOTES];
    uint32_t     hi, he;
    uint8_t      sorted;
    uint32_t     s0;                   /* the span's first tick, from where the recording starts */
} rec;

static void rec_stamp(rec_ev_t *e);
/* What the copy sends, as it sends it (rec_out's caller counts nothing: the
 * copy's notes sound through the output's own count when played, on top of
 * what sounds live there, as they did). A leftover of what sounded before
 * the span (inst->rec_pre) is not the copy's: it sounds on live. */
static void rec_emit(play_fx_t *fx, uint8_t status, uint8_t d1, uint8_t d2) {
    const uint8_t st = status & 0xF0;
    if (d1 >= 128 || (st != 0x80 && st != 0x90)) return;   /* (pressure, a CC: not notes) */
    const int on = st == 0x90 && d2 > 0;
    /* the output's own count, as pfx_emit_now keeps it */
    if (on) fx->pitch_refcount[d1]++;
    else if (fx->pitch_refcount[d1]) fx->pitch_refcount[d1]--;
    if (g_inst->rec_pre) return;
    if (rec.evn >= REC_EVQ) { rec.lost = 1; return; }
    rec_ev_t *e = &rec.ev[rec.evn++];
    e->seq = rec.seqn++;
    rec_stamp(e);
    e->on = (uint8_t)on;
    e->pitch = d1; e->vel = d2;
    if (on) {
        e->off = 0;
        e->tag = fx->arp_emitting ? 0x800 : g_inst->in_queue_drain ? (g_inst->au_echo ? 0x200 : 0) : g_inst->rec_tag;
    } else {
        e->off = (uint8_t)(g_inst->rec_off >> 8);
        e->tag = (uint16_t)(g_inst->rec_off & 0xFF);
    }
}

/* When an event went out: on the tick being played, or queued at a block's
 * start — after the last tick played, `k` blocks on from its block. */
#define REC_KQ 0x04
static void rec_stamp(rec_ev_t *e) {
    if (rec.in_tick) { e->stamp = rec.cur; e->k = 0; return; }
    e->stamp = rec.ltick;
    const uint32_t k = rec.blk - rec.lblk;
    e->k = (uint8_t)(REC_KQ | ((k < 1 ? 1 : k > 4 ? 4 : k) - 1));
}

/* Key `key`'s strike ends now (its note-off: what it sounds goes out now or
 * queued from here, as playing the copy's note ends it then does). */
static void rec_key_end(uint8_t key) {
    if (!g_inst->rec_on || g_inst->rec_pre) return;
    if (rec.evn >= REC_EVQ) { rec.lost = 1; return; }
    rec_ev_t *e = &rec.ev[rec.evn++];
    e->seq = rec.seqn++;
    rec_stamp(e);
    e->on = 2; e->pitch = key; e->vel = 0; e->off = 0; e->tag = 0;
}

static void rec_out(uint32_t tick, uint32_t gate, uint8_t pitch, uint8_t vel, uint8_t k) {
    if (rec.on >= REC_NOTES) { rec.lost = 1; return; }
    rec.oseq[rec.on] = rec.wseq; rec.offseq[rec.on] = rec.woff;
    rec.okon[rec.on] = rec.wkon; rec.okoff[rec.on] = rec.wkoff;
    note_t *n = &rec.out[rec.on++];
    n->tick = tick - rec.s0;
    n->gate = (uint16_t)(gate > 65535u ? 65535u : gate);   /* (0: a note of no strike queued on and off after one tick) */
    n->pitch = pitch; n->vel = vel ? vel : 1; n->active = 1; n->suppress_until_wrap = 0;
    n->pad[0] = 0; n->pad[1] = k;
}

/* A note the copy sounded, from `on` to `off`: a strike's keyed on its key,
 * any other a note of its own — or, starting past the span (an echo the
 * span's notes still had due, or an arpeggio of them into a gap), its TAIL,
 * handed to the queue when the song leaves the copy there (song_tail_out). */
static void rec_note(uint32_t on, uint32_t off, uint8_t pitch, uint8_t vel, uint16_t tag) {
    if (on >= rec.limit && !((tag & 0x200) || (rec.tail_arp && (tag & 0x800)))) return;
    if (on + 1u > rec.tend) rec.tend = on + 1u;
    const uint8_t k = (tag & 0x100) ? (uint8_t)(FL_PAD_KEY | (tag & 0x7F))
                    : on >= rec.limit ? (uint8_t)(FL_PAD_TAIL | ((tag & 0x800) ? FL_PAD_ARPT : 0)) : FL_PAD_OWN;
    rec_out(on, off > on ? off - on : k == FL_PAD_OWN ? 0u : 1u, pitch, vel, k);
}

/* A strike every note of which has ended. */
static void rec_strike_out(int k) {
    rec.wseq = rec.sk[k].seq; rec.woff = 0; rec.wkon = 0; rec.wkoff = 0;
    for (int a = 0; a < rec.sk[k].n; a++)
        rec_note(rec.sk[k].tick, rec.sk[k].tick + (rec.sk[k].ended ? (rec.sk[k].end > rec.sk[k].tick ? rec.sk[k].end - rec.sk[k].tick : 1u) : rec.sk[k].c[a].gate), rec.sk[k].c[a].pitch, rec.sk[k].c[a].vel, rec.sk[k].tag);
    rec.sk[k].used = 0;
}
/* Open note o ended at s, by the note-off sent `oseq`-th (k: when, rec_stamp). */
static void rec_close(int o, uint32_t s, uint32_t oseq, uint8_t koff) {
    const int k = rec.open[o].sk;
    if (k >= 0) {
        const int c = rec.open[o].sc;
        rec.sk[k].c[c].gate = s > rec.sk[k].tick ? s - rec.sk[k].tick : 1u;
        if (--rec.sk[k].left == 0) rec_strike_out(k);
    } else {
        rec.wseq = rec.open[o].seq; rec.woff = oseq; rec.wkon = rec.open[o].k; rec.wkoff = koff;
        rec_note(rec.open[o].stamp, s, rec.open[o].pitch, rec.open[o].vel, rec.open[o].tag);
    }
    rec.open[o].valid = 0; rec.nopen--;
}
/* The open note an off of `pitch` ends: the oldest of its kind. */
static int rec_find(const rec_ev_t *e, uint32_t s) {
    int best = -1, newest = -1, n = 0;
    for (int pass = 0; pass < 2 && best < 0; pass++)
        for (int o = 0; o < REC_OPEN; o++) {
            if (!rec.open[o].valid || rec.open[o].pitch != e->pitch) continue;
            const int strike = rec.open[o].sk >= 0;
            int ok;
            if (e->off == REC_OFF_KEY) ok = strike && (pass || rec.sk[rec.open[o].sk].tag == (uint16_t)(0x100 | e->tag));
            else if (e->off == REC_OFF_OWN) ok = pass || strike;
            else ok = pass || !strike;
            if (!ok) continue;
            n++;
            if (best < 0 || rec.open[o].seq < rec.open[best].seq) best = o;
            if (newest < 0 || rec.open[o].seq > rec.open[newest].seq) newest = o;
        }
    /* an echo's off right behind an echo of its pitch struck on this tick,
     * another sounding it: the two left the output as they found it (the
     * count went up and down again) — the new one goes, the older plays on */
    if (e->off == REC_OFF_ANY && n > 1 && rec.open[newest].sk < 0 && rec.open[newest].stamp == s) return -2 - newest;
    return best;
}

/* The block's notes, in the order they were sent, with their ticks. */
static void rec_flush(uint32_t pend) {
    for (int i = 0; i < rec.evn; i++) {
        const rec_ev_t *e = &rec.ev[i];
        const uint32_t s = e->stamp;
        (void)pend;
        if (e->on == 2) {                  /* a strike's end: its latest of the key */
            int k = -1;
            for (int q = 0; q < REC_STRIKES; q++)
                if (rec.sk[q].used && !rec.sk[q].ended && rec.sk[q].tag == (uint16_t)(0x100 | e->pitch) && (k < 0 || rec.sk[q].seq > rec.sk[k].seq)) k = q;
            if (k >= 0) { rec.sk[k].ended = 1; rec.sk[k].end = s; }
            continue;
        }
        if (!e->on) {
            const int o = rec_find(e, s);
            if (o >= 0) { rec_close(o, s, e->seq, e->k); continue; }
            if (o <= -2) { rec.open[-2 - o].valid = 0; rec.nopen--; continue; }
            /* an off of a pitch the span has not sounding (a stray): sent so again */
            rec.wseq = e->seq; rec.woff = 0; rec.wkon = e->k; rec.wkoff = 0;
            if (s >= rec.s0 && s < rec.limit) rec_out(s, 1, e->pitch, 1, FL_PAD_OFF);
            continue;
        }
        int o = 0;
        while (o < REC_OPEN && rec.open[o].valid) o++;
        if (o >= REC_OPEN) { rec.lost = 1; continue; }
        rec.nopen++;
        rec.open[o].valid = 1; rec.open[o].stamp = s; rec.open[o].seq = e->seq;
        rec.open[o].pitch = e->pitch; rec.open[o].vel = e->vel; rec.open[o].tag = e->tag; rec.open[o].k = e->k;
        rec.open[o].sk = -1;
        if (e->tag & 0x100) {
            /* a note of the strike just struck (its key, on this tick), or a new one */
            int k = rec.skn;
            if (!(k >= 0 && rec.sk[k].used && rec.sk[k].tick == s && rec.sk[k].tag == e->tag && rec.sk[k].n < MAX_GEN_NOTES && rec.sk[k].seq + rec.sk[k].n == e->seq)) {
                for (k = 0; k < REC_STRIKES && rec.sk[k].used; k++) {}
                if (k < REC_STRIKES) { rec.sk[k].used = 1; rec.sk[k].ended = 0; rec.sk[k].tick = s; rec.sk[k].seq = e->seq; rec.sk[k].tag = e->tag; rec.sk[k].n = 0; rec.sk[k].left = 0; }
                else k = -1;
            }
            rec.skn = k;
            if (k >= 0) {
                const int c = rec.sk[k].n++;
                rec.sk[k].c[c].pitch = e->pitch; rec.sk[k].c[c].vel = e->vel;
                rec.sk[k].left++;
                rec.open[o].sk = (int16_t)k; rec.open[o].sc = (uint8_t)c;
            } else { rec.lost = 1; rec.open[o].tag = 0; }
        }
    }
    rec.evn = 0;
}

/* Does any region the walk covers sound an effect the recorder plays? */
static int rec_needed(seq8_instance_t *inst) {
    const song_flat_t *f = &inst->song.fl;
    clip_pfx_params_t p;
    for (int i = 0; i < f->rn; i++) {
        if (!fl_usrc(inst, i)) continue;
        fl_upfx(inst, i, &p);
        if ((p.repeat_times > 0 && p.delay_level > 0) || p.seq_arp_style != 0) return 1;
    }
    return 0;
}

static uint64_t rec_thr(const seq8_instance_t *inst) { return inst->tick_threshold ? inst->tick_threshold : 44100u * 60u; }
static uint64_t rec_dlt(const seq8_instance_t *inst) {
    return inst->tick_delta ? inst->tick_delta : (uint64_t)((double)MOVE_FRAMES_PER_BLOCK * 120.0 * (double)PPQN);
}

static void rec_clock_at(seq8_instance_t *inst, seq8_track_t *tr, uint32_t x);

/* The copy as it starts: the live track's settings and clips, nothing
 * playing; the song places it at the span's start as a play from there does. */
static void rec_begin(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    const int t = f->t;
    seq8_track_t *tr = &rec.scr;
    memcpy(tr, &inst->tracks[t], sizeof *tr);
    const uint8_t route = tr->pfx.route, slot = tr->pfx.slot, midi_to = tr->pfx.midi_to;
    const double bpm = tr->pfx.cached_bpm;
    pfx_init_defaults(&tr->pfx);
    tr->pfx.route = route; tr->pfx.slot = slot; tr->pfx.midi_to = midi_to;
    tr->pfx.cached_bpm = bpm;
    tr->pfx.track_idx = (uint8_t)t;
    tr->pfx.looper_on = 0;
    tr->pfx.rng = 0x5EC0DE00u ^ (uint32_t)t;
    for (int l = 0; l < DRUM_LANES; l++) {
        drum_pfx_t *px = &tr->drum_lane_pfx[l];
        const double lb = px->cached_bpm;
        const uint8_t lr = px->route, ls = px->slot, lm = px->midi_to;
        drum_pfx_init_defaults(px, (uint8_t)t, (uint8_t)l);
        px->cached_bpm = lb; px->route = lr; px->slot = ls; px->midi_to = lm;
    }
    tr->queued_clip = -1;
    tr->current_step = 0; tr->tick_in_step = 0; tr->current_clip_tick = 0;
    tr->note_active = 0; tr->step_dispatch_mask = 0; tr->next_early_mask = 0;
    tr->pending_note_count = 0; tr->gate_ticks_remaining = 0;
    tr->clip_playing = 0; tr->will_relaunch = 0; tr->pending_page_stop = 0;
    tr->recording = 0; tr->record_armed = 0; tr->recording_pending_page = 0; tr->recording_adaptive_arm = 0;
    tr->rec_pending_count = 0; tr->fx_pending_count = 0;
    tr->play_pending_count = 0; tr->carry_count = 0; tr->ratchet_pending_count = 0; tr->own_pending_count = 0;
    tr->early_tok_n = 0; tr->song_origin = 0;
    tr->transpose = 0;                 /* (the track's transpose stays live) */
    tr->tarp_on = 0; memset(&tr->tarp, 0, sizeof tr->tarp); tr->tarp_physical = 0;
    tr->drum_repeat_active = 0; tr->drum_repeat2_active = 0;
    tr->drum_repeat_pending = 0; tr->drum_repeat2_pending = 0;
    tr->fx_post = 0; tr->fx_pre = 0;
    tr->last_poly_at_press = 0;
    tr->drum_lane_mute = 0; tr->drum_lane_solo = 0;
    memset(tr->at_last_sent, 0xFF, sizeof tr->at_last_sent);
    NIDX_DROP(tr);
    memset(tr->drum_tick_in_step, 0, sizeof tr->drum_tick_in_step);
    memset(tr->drum_current_step, 0, sizeof tr->drum_current_step);
    rec.x = 0;
    /* from the song's top: whatever the span starts with still sounding from
     * before it is played as it was, and left out (rec_emit) */
    rec.base = 0;
    rec.s0 = f->a0 * (uint32_t)TICKS_PER_STEP;
    rec.limit = rec.s0 + f->span;

    rec.placed = 0; rec.past = 0;
    /* the song's own state for the track, as a play has it (kept, put back) */
    rec.sg_cur = SONG_RG_NONE; rec.sg_row = SONG_RG_NONE; rec.sg_lnk = 0; rec.sg_start = 0;
    rec.sg_bits = 0; rec.sg_stop_at = 0;
    /* the clock as a play from the song's top has it there: the blocks
     * before the one the span's first tick falls in, the accumulator left
     * over, every sample counter at their end — so each note and echo falls
     * in the very block (and before or after the very tick) it did */
    rec_clock_at(inst, tr, 0);
    rec.in_tick = 0; rec.lost = 0; rec.done = 0;
    rec.evn = 0;
    memset(rec.open, 0, sizeof rec.open);
    rec.nopen = 0;
    for (int k = 0; k < REC_STRIKES; k++) rec.sk[k].used = 0;
    rec.skn = -1;
    rec.f = f;
    rec.tend = 0;
    {   /* another region of the track right at the span's end (it brings its own effects) */
        const int nx = f->i0 + f->rn;
        rec.nx = f->comb && nx < s->rg_n[t] && s->rg[t][nx].start == f->cb ? nx : -1;
        rec.tail_arp = rec.nx < 0;
    }
    rec.on = 0; rec.oi = 0;
    rec.seqn = 0; rec.wseq = 0; rec.hi = 0; rec.he = 0; rec.sorted = 0;
    rec.blk = 0; rec.ltick = 0; rec.lblk = 0;
    rec.tps = f->tps_out ? f->tps_out : TICKS_PER_STEP;
}

/* The clock put at the start of the block the span's tick x falls in, as a
 * play from the song's top has it: the accumulator left over, the sample
 * counters at the blocks' end. */
static void rec_clock_at(seq8_instance_t *inst, seq8_track_t *tr, uint32_t x) {
    const uint64_t thr = rec_thr(inst), dlt = rec_dlt(inst), B = (uint64_t)rec.base + x;
    const uint64_t b = ((B + 1u) * thr + dlt - 1u) / dlt - 1u;
    const uint64_t F = b * dlt / thr;
    rec.accum = b * dlt - F * thr;
    rec.x = (int64_t)F - (int64_t)rec.base;
    tr->pfx.sample_counter = b * MOVE_FRAMES_PER_BLOCK;
    for (int l = 0; l < DRUM_LANES; l++) tr->drum_lane_pfx[l].sample_counter = b * MOVE_FRAMES_PER_BLOCK;
}
/* Nothing of the copy's is under way: nothing queued, nothing it ends at a
 * gate, no arpeggio running. */
static int rec_idle(const seq8_track_t *tr) {
    const arp_engine_t *a = &tr->pfx.arp;
    if (tr->pfx.event_count || tr->play_pending_count || tr->ratchet_pending_count || tr->carry_count || rec.evn) return 0;
    if (a->style && (a->held_count || a->sounding_active || a->tail_active || a->pending_retrigger)) return 0;
    if (tr->pad_mode == PAD_MODE_DRUM)
        for (int l = 0; l < DRUM_LANES; l++) if (tr->drum_lane_pfx[l].event_count || tr->drum_lane_pfx[l].active_note.active) return 0;
    return 1;
}

/* The song's per-track playback state for track t: the recorder's own while
 * it plays (rec.sg_*), the live one's (none: the transport is stopped) kept
 * and put back around each slice. */
#define REC_SG_BITS(s, t) ((uint8_t)((((s)->lnk_on >> (t)) & 1u) | ((((s)->done >> (t)) & 1u) << 1) \
                          | ((((s)->stop_mask >> (t)) & 1u) << 2) | ((((s)->replace >> (t)) & 1u) << 3) | ((((s)->off >> (t)) & 1u) << 4)))
static void rec_sg_put(song_t *s, int t, uint8_t cur, uint8_t row, uint8_t lnk, uint32_t start, uint8_t bits, uint32_t stop_at) {
    const uint8_t m = (uint8_t)(1u << t);
    s->cur[t] = cur; s->cur_row[t] = row; s->cur_lnk[t] = lnk; s->cur_start[t] = start; s->stop_at[t] = stop_at;
    s->lnk_on = (uint8_t)((s->lnk_on & ~m) | ((bits & 1u) ? m : 0));
    s->done = (uint8_t)((s->done & ~m) | ((bits & 2u) ? m : 0));
    s->stop_mask = (uint8_t)((s->stop_mask & ~m) | ((bits & 4u) ? m : 0));
    s->replace = (uint8_t)((s->replace & ~m) | ((bits & 8u) ? m : 0));
    s->off = (uint8_t)((s->off & ~m) | ((bits & 16u) ? m : 0));
}

/* The song on master step pos, for track t (song_tick's, one track): the
 * first one places it as a play from there does. */
static void rec_song_step(seq8_instance_t *inst, int t, uint32_t pos) {
    song_t *s = &inst->song;
    if (!rec.placed) { rec.placed = 1; song_place_track(inst, t, pos, 0); return; }
    const int i = song_rg_at(s, t, pos);
    if ((i < 0 ? SONG_RG_NONE : (uint8_t)i) != s->cur[t] || ((s->replace >> t) & 1u) || song_part_moved(inst, t, i, pos)) {
        if (song_continues(inst, t, i)) {
            s->cur[t] = (uint8_t)i;
            s->cur_start[t] = s->rg[t][i].start;
        } else if (song_edge_cont_now(inst, t, i))
            song_edge_go_on(inst, t, i);
        else
            song_place_track(inst, t, pos, 1);
    } else if (i >= 0 && !s->rg[t][i].loop && !((s->done >> t) & 1u)) {
        const song_rg_t *r = &s->rg[t][i];
        const uint32_t el = (r->off + (pos - r->start)) * (uint32_t)TICKS_PER_STEP;
        if (el >= song_content_ticks(&inst->tracks[t], CLIP_HID0 + r->row)) {
            seq8_track_t *tr = &inst->tracks[t];
            song_carry_hand_off(inst, tr);
            tr->clip_playing = 0;
            tr->will_relaunch = 0;
            s->done |= (uint8_t)(1u << t);
        }
    }
}
/* ...and every master tick: a play-once region running out (song_stop_check's). */
static void rec_song_stop(seq8_instance_t *inst, int t) {
    song_t *s = &inst->song;
    seq8_track_t *tr = &inst->tracks[t];
    const uint32_t now = inst->global_tick * (uint32_t)TICKS_PER_STEP + inst->master_tick_in_step;
    if (!((s->stop_mask >> t) & 1u) || now < s->stop_at[t]) return;
    s->stop_mask &= (uint8_t)~(1u << t);
    song_carry_hand_off(inst, tr);
    tr->clip_playing = 0;
    tr->will_relaunch = 0;
    s->done |= (uint8_t)(1u << t);
}
/* The span's end: the song goes on into what follows (a region carrying the
 * clip straight on there hands nothing off); the copy plays nothing more. */
static void rec_song_end(seq8_instance_t *inst, int t) {
    song_t *s = &inst->song;
    seq8_track_t *tr = &inst->tracks[t];
    const uint32_t pos = (rec.base + rec.limit) / (uint32_t)TICKS_PER_STEP;
    rec.past = 1;
    const int on = rec.nx >= 0 && (song_continues(inst, t, rec.nx) || song_edge_cont_now(inst, t, rec.nx));
    if (!on && tr->clip_playing) {
        song_tail_at_end(inst, t, pos);
        song_carry_hand_off(inst, tr);
    } else if (!on) song_carry_hand_off(inst, tr);
    tr->clip_playing = 0;
    tr->will_relaunch = 0;
    s->stop_mask &= (uint8_t)~(1u << t);
}

/* What the copy changes outside its own slot, kept around a slice. */
static struct {
    uint32_t global_tick, arp_master_tick;
    uint8_t  mtis;
    uint64_t swing_step_delay;
    uint8_t  park_explicit, groove_ahead;
    groove_t groove, tgroove;
    uint8_t  grt[sizeof(((seq8_instance_t *)0)->grt[0])];
    int8_t   conductor_track;
    uint8_t  printing, xpose;
    uint8_t  in_tick;
    uint32_t origin;
    uint8_t  sg_cur, sg_row, sg_lnk, sg_bits;
    uint32_t sg_start, sg_stop_at;
} rec_keep;

/* The copy in its slot and the live track out, or back: a melodic track's
 * drum lanes are not its to play, and stay. */
static void rec_swap(seq8_instance_t *inst, seq8_track_t *dst, const seq8_track_t *src, int drum) {
    (void)inst;
    if (drum) { memcpy(dst, src, sizeof *dst); return; }
    const size_t a = offsetof(seq8_track_t, drum_lane_pfx), b = a + sizeof dst->drum_lane_pfx;
    memcpy(dst, src, a);
    memcpy((uint8_t *)dst + b, (const uint8_t *)src + b, sizeof *dst - b);
}

/* One slice: at most `budget` ticks played (and as many blocks with none).
 * 1 = the copy has played out. */
static int rec_run(seq8_instance_t *inst, int budget) {
    song_flat_t *f = rec.f;
    song_t *s = &inst->song;
    const int t = f->t;
    const int drum = inst->tracks[t].pad_mode == PAD_MODE_DRUM;
    if (rec.done) return 1;
    /* the copy into the slot, the live track out */
    rec_swap(inst, &rec.live, &inst->tracks[t], drum);
    rec_swap(inst, &inst->tracks[t], &rec.scr, drum);
    seq8_track_t *tr = &inst->tracks[t];
    rec_keep.global_tick = inst->global_tick; rec_keep.arp_master_tick = inst->arp_master_tick;
    rec_keep.mtis = (uint8_t)inst->master_tick_in_step;
    rec_keep.swing_step_delay = inst->swing_step_delay;
    rec_keep.park_explicit = inst->park_explicit; rec_keep.groove_ahead = inst->groove_ahead;
    rec_keep.groove = inst->groove; rec_keep.tgroove = inst->tgroove[t];
    memcpy(rec_keep.grt, &inst->grt[t], sizeof rec_keep.grt);
    rec_keep.conductor_track = inst->conductor_track;
    rec_keep.printing = inst->printing; rec_keep.xpose = inst->xpose_preview_active;
    rec_keep.in_tick = inst->in_tick;
    rec_keep.origin = s->origin;
    rec_keep.sg_cur = s->cur[t]; rec_keep.sg_row = s->cur_row[t]; rec_keep.sg_lnk = s->cur_lnk[t];
    rec_keep.sg_start = s->cur_start[t]; rec_keep.sg_bits = REC_SG_BITS(s, t); rec_keep.sg_stop_at = s->stop_at[t];
    rec_sg_put(s, t, rec.sg_cur, rec.sg_row, rec.sg_lnk, rec.sg_start, rec.sg_bits, rec.sg_stop_at);
    s->origin = 0;
    memset(&inst->groove, 0, sizeof inst->groove);
    memset(&inst->tgroove[t], 0, sizeof inst->tgroove[t]);
    memset(&inst->grt[t], 0, sizeof inst->grt[t]);
    inst->swing_step_delay = 0; inst->park_explicit = 0; inst->groove_ahead = 0;
    inst->conductor_track = -1;
    inst->printing = 0; inst->xpose_preview_active = 0;
    inst->rec_on = 1; inst->rec_t = (uint8_t)t; inst->rec_tag = 0;
    const uint64_t thr = rec_thr(inst), dlt = rec_dlt(inst);

    int ticks = 0, blocks = 0;
    while (ticks < budget && blocks < 4 * budget && !rec.done) {
        blocks++;
        /* nothing under way in a gap: on to the block before the song's next
         * region (or the span's end) */
        if (rec.x >= 0 && rec.x < (int64_t)rec.limit && rec.placed && !tr->clip_playing && rec_idle(tr)) {
            const uint32_t x = (uint32_t)rec.x;
            const uint32_t pos = (rec.base + x + (uint32_t)TICKS_PER_STEP - 1u) / (uint32_t)TICKS_PER_STEP;
            uint32_t n = rec.limit;
            for (int i = 0; i < s->rg_n[t]; i++)
                if (s->rg[t][i].start >= pos) {
                    const uint32_t xs = s->rg[t][i].start * (uint32_t)TICKS_PER_STEP - rec.base;
                    if (xs < n) n = xs;
                    break;
                }
            if (n > x + 2u) {
                rec_clock_at(inst, tr, n - 1u);
                if (rec.x < (int64_t)x) rec_clock_at(inst, tr, x);   /* (never back) */
                rec.lblk = rec.blk;            /* (nothing queued is under way: no block to count from) */
            }
        }
        /* a block: the clocks, what the queues hold due, then its ticks */
        rec.blk++;
        tr->pfx.sample_counter += MOVE_FRAMES_PER_BLOCK;
        pfx_q_fire(&tr->pfx, tr->pfx.sample_counter);
        if (drum)
            for (int l = 0; l < DRUM_LANES; l++) {
                tr->drum_lane_pfx[l].sample_counter += MOVE_FRAMES_PER_BLOCK;
                drum_pfx_q_fire(&tr->drum_lane_pfx[l], tr->drum_lane_pfx[l].sample_counter);
            }
        rec.accum += dlt;
        const int64_t x0 = rec.x;
        while (rec.accum >= thr) {
            rec.accum -= thr;
            const int64_t xs = rec.x++;
            const uint32_t abs = (uint32_t)((int64_t)rec.base + xs);
            if (xs < 0) continue;              /* (a tick of the block before the span) */
            const uint32_t x = (uint32_t)xs;
            ticks++;
            inst->global_tick = abs / (uint32_t)TICKS_PER_STEP;
            inst->master_tick_in_step = abs % (uint32_t)TICKS_PER_STEP;
            inst->arp_master_tick = abs;
            /* the song on this tick, before the track plays it (what its
             * hand-off at the span's start ends is a leftover's) */
            inst->rec_pre = x <= rec.s0;
            if (!rec.past) {
                if (x >= rec.limit) rec_song_end(inst, t);
                else {
                    if (inst->master_tick_in_step == 0) rec_song_step(inst, t, inst->global_tick);
                    rec_song_stop(inst, t);
                }
            }
            if (x >= rec.limit) tr->clip_playing = 0;   /* (past the span: what sounds rings out) */
            rec.in_tick = 1; rec.cur = x; rec.ltick = x; rec.lblk = rec.blk;
            inst->in_tick = 1;
            inst->rec_pre = x < rec.s0;        /* (before the span: everything is a leftover) */
            track_play_tick(inst, t);
            track_advance_tick(inst, t);
            rec.in_tick = 0;
            inst->in_tick = 0;
        }
        /* what the queue sent at the block's start: on the tick it played, or
         * the one before (a block with none) */
        {
            const int64_t ps = rec.x > x0 ? x0 : x0 - 1;
            rec_flush(ps > 0 ? (uint32_t)ps : 0u);
        }
        if (rec.lost) break;
        if (rec.x >= (int64_t)rec.limit) {
            /* what the span sounded still sounding, or its echoes still due */
            int sounding = tr->pfx.event_count > 0
                           || (rec.tail_arp && tr->pfx.arp.style && tr->pfx.arp.held_count > 0);   /* (an arpeggio playing on into the gap: its tail) */
            for (int o = 0; o < REC_OPEN && !sounding; o++)
                sounding = rec.open[o].valid && (rec.open[o].stamp < rec.limit || (rec.open[o].tag & 0x200)
                                                 || (rec.tail_arp && (rec.open[o].tag & 0x800)));
            if (!sounding || rec.x >= (int64_t)rec.limit + REC_TAIL) {
                for (int o = 0; o < REC_OPEN; o++)          /* (still sounding: ended where the recording stops) */
                    if (rec.open[o].valid) rec_close(o, (uint32_t)rec.x, rec.seqn, 0);
                rec.nopen = 0;
                rec.done = 1;
            }
        }
    }

    inst->rec_on = 0; inst->rec_tag = 0; inst->rec_pre = 0; inst->rec_off = 0;
    rec.sg_cur = s->cur[t]; rec.sg_row = s->cur_row[t]; rec.sg_lnk = s->cur_lnk[t];
    rec.sg_start = s->cur_start[t]; rec.sg_bits = REC_SG_BITS(s, t); rec.sg_stop_at = s->stop_at[t];
    rec_sg_put(s, t, rec_keep.sg_cur, rec_keep.sg_row, rec_keep.sg_lnk, rec_keep.sg_start, rec_keep.sg_bits, rec_keep.sg_stop_at);
    s->origin = rec_keep.origin;
    inst->global_tick = rec_keep.global_tick; inst->arp_master_tick = rec_keep.arp_master_tick;
    inst->master_tick_in_step = rec_keep.mtis;
    inst->swing_step_delay = rec_keep.swing_step_delay;
    inst->park_explicit = rec_keep.park_explicit; inst->groove_ahead = rec_keep.groove_ahead;
    inst->groove = rec_keep.groove; inst->tgroove[t] = rec_keep.tgroove;
    memcpy(&inst->grt[t], rec_keep.grt, sizeof rec_keep.grt);
    inst->conductor_track = rec_keep.conductor_track;
    inst->printing = rec_keep.printing; inst->xpose_preview_active = rec_keep.xpose;
    inst->in_tick = rec_keep.in_tick;
    rec_swap(inst, &rec.scr, &inst->tracks[t], drum);
    rec_swap(inst, &inst->tracks[t], &rec.live, drum);
    inst->note_epoch_t[t]++;           /* (the clips' note index: the live track's own again) */
    return rec.done || rec.lost;
}

/* What the recording sounded, into the copy's row d: a bounded number of
 * notes a call. 1 = all written. */
static int rec_after(uint16_t a, uint16_t b) {
    if (rec.out[a].tick != rec.out[b].tick) return rec.out[a].tick > rec.out[b].tick;
    return rec.oseq[a] > rec.oseq[b];
}
static void rec_sift(uint32_t i, uint32_t n) {
    for (;;) {
        uint32_t c = 2 * i + 1;
        if (c >= n) return;
        if (c + 1 < n && rec_after(rec.ix[c + 1], rec.ix[c])) c++;
        if (!rec_after(rec.ix[c], rec.ix[i])) return;
        const uint16_t q = rec.ix[c]; rec.ix[c] = rec.ix[i]; rec.ix[i] = q;
        i = c;
    }
}
/* The recording sorted by tick and the order it was sent in, a bounded
 * number of steps a call. 1 = sorted. */
static int rec_sort_step(void) {
    if (rec.sorted) return 1;
    if (!rec.hi && !rec.he) {
        for (uint32_t k = 0; k < rec.on; k++) rec.ix[k] = (uint16_t)k;
        rec.hi = rec.on / 2 + 1; rec.he = rec.on;
    }
    for (int b = 0; b < 2048 && rec.hi > 0; b++) rec_sift(--rec.hi, rec.on);
    if (rec.hi) return 0;
    for (int b = 0; b < 2048 && rec.he > 1; b++) {
        const uint16_t q = rec.ix[0]; rec.ix[0] = rec.ix[rec.he - 1]; rec.ix[rec.he - 1] = q;
        rec.he--;
        rec_sift(0, rec.he);
    }
    if (rec.he > 1) return 0;
    rec.sorted = 1;
    return 1;
}

/* What the recording sounded, into the copy's row d, in the order it was
 * sent: a bounded number of notes a call. 1 = all written. */
static int rec_write(clip_t *d) {
    if (!rec_sort_step()) return 0;
    const uint32_t gmax = (uint32_t)d->cap * d->ticks_per_step;   /* (no longer than a saved copy keeps) */
    for (int b = 0; b < 4096 && rec.oi < rec.on; b++, rec.oi++) {
        const uint16_t q = rec.ix[rec.oi];
        const note_t *n = &rec.out[q];
        const int ni = fl_write_k(rec.f, d, n->tick, n->gate > gmax ? gmax : n->gate, n->pitch, n->vel, n->pad[1]);
        if (ni < 0) continue;
        if (n->pad[1] == FL_PAD_OFF) { d->notes[ni].pad[0] = (uint8_t)(rec.okon[q] << 5); continue; }
        if (n->pad[1] != FL_PAD_OWN) continue;
        d->notes[ni].gate = n->gate;       /* (0 kept: on and off queued after one tick) */
        d->notes[ni].pad[0] = (uint8_t)(rec.okon[q] << 5 | (rec.okoff[q] & REC_KQ ? rec.okoff[q] << 2 : 0));
        if (rec.okoff[q] & REC_KQ) continue;
        /* its off's place among the copy's notes on its tick (rank): sent
         * after as many of them as were sent before it live (own_due) */
        const uint32_t ot = n->tick + n->gate;
        uint32_t lo = 0, hi = rec.on;
        while (lo < hi) {                  /* the first note struck at or after (ot, its off) */
            const uint32_t m = (lo + hi) / 2;
            const note_t *x = &rec.out[rec.ix[m]];
            if (x->tick < ot || (x->tick == ot && rec.oseq[rec.ix[m]] < rec.offseq[q])) lo = m + 1; else hi = m;
        }
        uint32_t r = 0;
        for (uint32_t m = lo; m > 0 && rec.out[rec.ix[m - 1]].tick == ot && r < 15; m--) r++;
        d->notes[ni].pad[0] |= (uint8_t)r;
    }
    return rec.oi >= rec.on;
}
static uint32_t rec_count(void) { return rec.on; }

/* The recording lost events (a block sent more than it holds). */
static int rec_failed(void) { return rec.lost; }

/* Past the last note's start the recording wrote (a tail's included). */
static uint32_t rec_tend(void) { return rec.tend > rec.s0 ? rec.tend - rec.s0 : 0; }

/* A written-in copy's TAIL: the echoes its span's notes still had to sound
 * past its end, stored past the copy's length (the recorder writes them
 * there). The track leaving the copy at its end (the song crossing on by
 * itself) hands them to its echo queue, each as far past the end as it was,
 * so they ring on into what comes next as live echoes do — a Retrig there
 * drops them, a SEQ ARP takes them. */
static void song_tail_out(seq8_instance_t *inst, int t, const clip_t *cl) {
    seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode == PAD_MODE_DRUM) {
        /* a baked drum copy: each lane's tail echoes into that lane's own
         * echo queue, as its echoes were queued live (a Retrig there drops
         * them; one waiting ends no earlier than its hit, drum_echo_queue) */
        drum_clip_t *dc = tr->drum_clips[tr->active_clip];
        const double spt = (double)MOVE_FRAMES_PER_BLOCK * (double)rec_thr(inst) / (double)rec_dlt(inst);
        for (int l = 0; dc && l < DRUM_LANES; l++) {
            if (!dl_owned(dc, l)) continue;
            const clip_t *lc = &dl_r(dc, l)->clip;
            drum_pfx_t *px = &tr->drum_lane_pfx[l];
            const uint32_t ltps = lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP;
            const uint32_t lend = (uint32_t)lc->length * ltps;
            for (uint16_t i = 0; i < lc->note_count; i++) {
                const note_t *n = &lc->notes[i];
                if (!n->active || n->tick < lend || (n->pad[1] & (uint8_t)~FL_PAD_WAIT) != FL_PAD_TAIL) continue;
                drum_echo_queue(inst, tr, px, px->sample_counter + (uint64_t)((double)(n->tick - lend) * spt + 0.5),
                                dl_r(dc, l)->midi_note, n->vel, n->gate, n->pad[1] & FL_PAD_WAIT);
            }
        }
        return;
    }
    if (pad_mode_sampled(tr->pad_mode)) return;
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t end = (uint32_t)cl->length * tps;
    const double spt = (double)MOVE_FRAMES_PER_BLOCK * (double)rec_thr(inst) / (double)rec_dlt(inst);
    play_fx_t *fx = &tr->pfx;
    const uint8_t ch = tr->channel;
    /* its echoes and arpeggios still sounding: their offs queued as an
     * echo's are (a Retrig after cuts them, as live), but sent as the notes
     * were, past the arpeggiator (PFX_EV_ARP, own_send): a SEQ ARP playing
     * after the copy took one for an off of its own and kept it, and the
     * note never ended — a stuck note */
    for (int i = 0; i < (int)tr->own_pending_count && fx->event_count < MAX_PFX_EVENTS; i++)
        pfx_q_insert(fx, fx->sample_counter + (uint64_t)((double)tr->own_pending[i].ticks * spt + 0.5),
                     (uint8_t)(0x80 | ch), tr->own_pending[i].pitch, 0, PFX_EV_ARP);
    tr->own_pending_count = 0;
    for (uint16_t i = 0; i < cl->note_count; i++) {
        const note_t *n = &cl->notes[i];
        if (!n->active || n->tick < end) continue;
        if ((n->pad[1] & (uint8_t)~FL_PAD_ARPT) != FL_PAD_TAIL) continue;
        if (fx->event_count + 2 > MAX_PFX_EVENTS) break;
        const uint64_t on = fx->sample_counter + (uint64_t)((double)(n->tick - end) * spt + 0.5);
        const uint64_t off = on + (uint64_t)((double)(n->gate ? n->gate : 1u) * spt + 0.5);
        const uint8_t p = (uint8_t)clamp_i((int)n->pitch + (int)tr->transpose, 0, 127);
        /* an arpeggio's note goes out past the arpeggiator, as it did (one
         * still playing there would take it as a note to arpeggiate) */
        const int arpn = (n->pad[1] & FL_PAD_ARPT) != 0;
        pfx_q_insert(fx, on, (uint8_t)(0x90 | ch), p, n->vel ? n->vel : 1, arpn ? PFX_EV_ARP : PFX_EV_ECHO);
        pfx_q_insert(fx, off, (uint8_t)(0x80 | ch), p, 0, arpn ? PFX_EV_ARP : 0);
    }
}
