/* seq8_record.c — THE RECORDER: a written-in copy's effects (MIDI DELAY,
 * SEQ ARP) played by the real engine, not a second, hand-written copy of it.
 * Part of the seq8.c single translation unit (included before
 * seq8_flatten.c); never compiled on its own. SPI thread only, one at a time,
 * a bounded amount per audio block: no allocation, no file I/O, no logging.
 *
 * Flatten / Combine write a span's notes in first (the Unroll walk: Iter,
 * direction, ratchets, Random, NOTE FX — each strike's copies keyed on the
 * clip note that struck them). That row is exact. What its echoes and
 * arpeggios then sound depends on where each note and each echo falls in the
 * audio blocks (an echo is timed in samples, a note in ticks), on the output's
 * pitch counts, on Retrig and on the arp's clock — so the row is PLAYED, on a
 * scratch copy of the track, by the player itself (track_play_tick /
 * track_advance_tick, pfx_note_on, the echo queue, arp_tick), block by block
 * at the song's tempo, faster than real time, each region's DELAY and SEQ ARP
 * switched in where it launches, as its launch does. What the copy sends is
 * captured (rec_emit) through the output's own pitch count and written as the
 * copy's notes: a strike's copies keyed on its key (FL_PAD_KEY), an echo's or
 * an arpeggio's a strike of its own (FL_PAD_OWN). Timing: a note fired on a
 * tick is written on that tick; one the queue fires at a block's start (an
 * echo, a note's own sample-timed end) on the tick that block plays (or the
 * one before, a block with none) — the one tick of difference a tick-stored
 * copy can carry.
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
#define REC_STRIKES 256                /* strikes with a copy still sounding */
#define REC_NOTES   CLIP_NOTE_CAP(CLIP_CAP_MAX)   /* as many as a copy holds */

typedef struct {
    uint32_t xo, end;                  /* its ticks in the copy: launch, end of what it plays */
    uint32_t pos0, cyc;                /* where its clip is at the launch, and its playback cycle (SEQ ARP's wrap retrigger) */
    uint8_t  launch;                   /* it launches its clip (its effects come in) */
    uint32_t xe;                       /* its end (a play-once region may stop before) */
    uint8_t  sc, copy;                 /* its clip's slot; a copy (a hidden row: it may hand on a tail) */
    clip_pfx_params_t p;               /* its DELAY and SEQ ARP (NOTE FX already in the notes) */
} rec_rg_t;
/* What the song does to the track on a tick, before it plays it: hands off
 * what sounds (song_carry_hand_off: a region's start, its end into a gap, a
 * play-once region running out), a region's launch bringing its effects. */
enum { REC_HAND = 0, REC_LAUNCH = 1, REC_OUT = 2 };
typedef struct { uint32_t x; uint8_t kind, ri; } rec_bev_t;

typedef struct { uint32_t stamp; uint8_t on, pitch, vel; uint16_t tag; } rec_ev_t;

static struct {
    seq8_track_t scr;                  /* the copy, between slices */
    seq8_track_t live;                 /* the live track, during a slice */
    rec_rg_t     rg[SONG_ROWS];
    int          rn, ri;               /* (ri: the region playing + 1; 0 none) */
    rec_bev_t    bev[SONG_ROWS * 3 + 1];
    int          bn, bi;
    int64_t      x;                    /* ticks played (0: the span's start; below 0, the block before it) */
    uint32_t     base;                 /* the master tick of the span's start */
    uint32_t     limit;                /* the span, in ticks: a note starting there or later is not the copy's */
    uint64_t     accum;                /* the simulated clock's accumulator */
    uint8_t      in_tick, lost, done;
    uint32_t     cur;                  /* the tick being played */
    rec_ev_t     ev[REC_EVQ];
    int          evn;
    struct { uint32_t stamp; uint8_t vel, valid; uint16_t tag; int16_t sk; uint8_t sc, qoff; } open[128];
    int          nopen;
    /* a strike's copies, written once every one has ended: keyed where they
     * end together (playback ends a strike's copies at one gate), a copy held
     * on past them by another sounding its pitch a strike of its own */
    struct { uint32_t tick; uint16_t tag; uint8_t n, left, used;
             struct { uint32_t gate; uint8_t pitch, vel; } c[MAX_GEN_NOTES]; } sk[REC_STRIKES];
    int          skn;
    song_flat_t *f;
    uint32_t     tend;                 /* past the last note written's start */
    uint8_t      tail_arp;             /* the span's end is a gap (or the song's): its arpeggio's tail is the copy's */
    /* what it sounded, as notes (one recording; then written into the row) —
     * and, before it starts, room to sort the row it plays */
    note_t       out[REC_NOTES];
    uint32_t     on, oi;               /* notes; written so far */
    uint32_t     ixn, ixp;             /* ...how many, the next one */
    const note_t *Tn;
    const clip_t *T;
    uint16_t     tps;                  /* the row's step */
    /* what the copy plays: a WINDOW of the row (its notes from w0 to w1, a
     * few dozen), slid along as it plays, so a tick looks at the notes about
     * it instead of a section's thousands */
    clip_t       win;
    uint8_t      win_ok;
    uint32_t     w0, w1, wi;           /* (wi: the row's first note at or past w0) */
} rec;

/* What the copy sends: through the output's pitch count (pfx_emit_now's), a
 * note-on that sounds opens its pitch, the note-off that ends it closes it. */
static void rec_emit(play_fx_t *fx, uint8_t status, uint8_t d1, uint8_t d2) {
    const uint8_t st = status & 0xF0;
    if (d1 >= 128) return;
    if (st == 0x90 && d2 > 0) {
        if (fx->pitch_refcount[d1]++ != 0) return;
    } else if (st == 0x80 || st == 0x90) {
        if (!fx->pitch_refcount[d1] || --fx->pitch_refcount[d1] != 0) return;
    } else return;                     /* (pressure, a CC: not notes) */
    if (rec.evn >= REC_EVQ) { rec.lost = 1; return; }
    rec_ev_t *e = &rec.ev[rec.evn++];
    e->stamp = rec.in_tick ? rec.cur : REC_PEND;
    e->on = st == 0x90 && d2 > 0;
    e->pitch = d1; e->vel = d2;
    e->tag = !e->on ? 0 : fx->arp_emitting ? 0x800 : g_inst->in_queue_drain ? (g_inst->au_echo ? 0x200 : 0) : g_inst->rec_tag;
}

static void rec_out(uint32_t tick, uint32_t gate, uint8_t pitch, uint8_t vel, uint8_t k) {
    if (rec.on >= REC_NOTES) { rec.lost = 1; return; }
    note_t *n = &rec.out[rec.on++];
    n->tick = tick; n->gate = (uint16_t)(gate > 65535u ? 65535u : gate);
    n->pitch = pitch; n->vel = vel ? vel : 1; n->active = 1; n->suppress_until_wrap = 0;
    n->pad[0] = 0; n->pad[1] = k;
}

/* A note the copy sounded, from `on` to `off`. */
static void rec_note(uint32_t on, uint32_t off, uint8_t pitch, uint8_t vel, uint16_t tag) {
    /* after the span only an echo is the copy's: its TAIL, ringing on past
     * its end as the queue rang it on (song_tail_out) */
    if (on >= rec.limit && !((tag & 0x200) || (rec.tail_arp && (tag & 0x800)))) return;
    if (on + 1u > rec.tend) rec.tend = on + 1u;
    if ((tag & 0x400) && on < rec.limit && off > rec.limit) {   /* an echo sounding across the end, its off queued */
        rec_out(rec.limit, off - rec.limit, pitch, vel, FL_PAD_TOFF);
        if (rec.limit + 1u > rec.tend) rec.tend = rec.limit + 1u;
    }
    const uint8_t k = (tag & 0x100) ? (uint8_t)(FL_PAD_KEY | (tag & 0x7F)) : on >= rec.limit ? FL_PAD_TAIL : FL_PAD_OWN;
    /* (past the end into a gap, the arpeggio the echoes still feed plays on
     * as the span's last region's — the copy's own effects then are none:
     * what it played goes, played) */
    rec_out(on, off > on ? off - on : 1u, pitch, vel, k);
}

/* A strike every copy of which has ended: the copies sharing its most
 * common length keyed on its key, any other its own. */
static void rec_strike_out(int k) {
    const uint32_t tick = rec.sk[k].tick;
    uint32_t g = rec.sk[k].c[0].gate;
    int best = 0;
    for (int a = 0; a < rec.sk[k].n; a++) {
        int m = 0;
        for (int b = 0; b < rec.sk[k].n; b++) m += rec.sk[k].c[b].gate == rec.sk[k].c[a].gate;
        if (m > best || (m == best && rec.sk[k].c[a].gate < g)) { best = m; g = rec.sk[k].c[a].gate; }
    }
    for (int a = 0; a < rec.sk[k].n; a++)
        rec_note(tick, tick + rec.sk[k].c[a].gate, rec.sk[k].c[a].pitch, rec.sk[k].c[a].vel,
                 rec.sk[k].c[a].gate == g ? rec.sk[k].tag : 0);
    rec.sk[k].used = 0;
}
/* A pitch ended at s. */
static void rec_close(int p, uint32_t s) {
    const int k = rec.open[p].sk;
    if (k >= 0) {
        const int c = rec.open[p].sc;
        rec.sk[k].c[c].gate = s > rec.sk[k].tick ? s - rec.sk[k].tick : 1u;
        if (--rec.sk[k].left == 0) rec_strike_out(k);
    } else rec_note(rec.open[p].stamp, s, (uint8_t)p, rec.open[p].vel, (uint16_t)(rec.open[p].tag | (rec.open[p].qoff ? 0x400 : 0)));
    rec.open[p].valid = 0; rec.nopen--;
}

/* The block's transitions, in the order they were sent, with their ticks. */
static void rec_flush(uint32_t pend) {
    for (int i = 0; i < rec.evn; i++) {
        const rec_ev_t *e = &rec.ev[i];
        const uint32_t s = e->stamp == REC_PEND ? pend : e->stamp;
        if (e->on) {
            if (rec.open[e->pitch].valid) rec_close(e->pitch, s);   /* (not by the count: never) */
            rec.nopen++;
            rec.open[e->pitch].valid = 1; rec.open[e->pitch].stamp = s;
            rec.open[e->pitch].vel = e->vel; rec.open[e->pitch].tag = e->tag;
            rec.open[e->pitch].sk = -1; rec.open[e->pitch].qoff = 0;
            if (e->tag & 0x100) {
                /* a copy of the strike just struck (its key, on this tick), or a new one */
                int k = rec.skn;
                if (!(k >= 0 && rec.sk[k].used && rec.sk[k].tick == s && rec.sk[k].tag == e->tag && rec.sk[k].n < MAX_GEN_NOTES)) {
                    for (k = 0; k < REC_STRIKES && rec.sk[k].used; k++) {}
                    if (k < REC_STRIKES) { rec.sk[k].used = 1; rec.sk[k].tick = s; rec.sk[k].tag = e->tag; rec.sk[k].n = 0; rec.sk[k].left = 0; }
                    else k = -1;
                }
                rec.skn = k;
                if (k >= 0) {
                    const int c = rec.sk[k].n++;
                    rec.sk[k].c[c].pitch = e->pitch; rec.sk[k].c[c].vel = e->vel;
                    rec.sk[k].left++;
                    rec.open[e->pitch].sk = (int16_t)k; rec.open[e->pitch].sc = (uint8_t)c;
                } else rec.open[e->pitch].tag = 0;   /* (too many strikes sounding at once: each its own) */
            }
        } else if (rec.open[e->pitch].valid) rec_close(e->pitch, s);
    }
    rec.evn = 0;
}

/* The DELAY and SEQ ARP of region i, the rest neutral (its NOTE FX, Gate and
 * velocity are in the notes already). */
static void rec_params(seq8_instance_t *inst, int i, clip_pfx_params_t *p) {
    fl_upfx(inst, i, p);
    p->octave_shift = 0; p->note_offset = 0; p->gate_time = 100; p->velocity_offset = 0;
    p->quantize = 0; p->octaver = 0; p->harmonize_1 = p->harmonize_2 = p->harmonize_3 = 0;
    p->note_random = 0;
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

/* The copy as it starts: the live track's settings, nothing playing, the
 * written row (slot `row`) launched from its top, the regions' launches
 * mapped. Its notes are made playable as written-in copies (keyed). */
static void rec_begin(seq8_instance_t *inst, int row) {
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
    tr->active_clip = (uint8_t)(CLIP_HID0 + row);
    tr->queued_clip = -1;
    tr->current_step = 0; tr->tick_in_step = 0; tr->current_clip_tick = 0;
    tr->note_active = 0; tr->step_dispatch_mask = 0; tr->next_early_mask = 0;
    tr->pending_note_count = 0; tr->gate_ticks_remaining = 0;
    tr->clip_playing = 1; tr->will_relaunch = 0; tr->pending_page_stop = 0;
    tr->recording = 0; tr->record_armed = 0; tr->recording_pending_page = 0; tr->recording_adaptive_arm = 0;
    tr->rec_pending_count = 0; tr->fx_pending_count = 0;
    tr->play_pending_count = 0; tr->carry_count = 0; tr->ratchet_pending_count = 0;
    tr->early_tok_n = 0; tr->song_origin = 0;
    tr->transpose = 0;                 /* (the track's transpose stays live) */
    tr->tarp_on = 0; memset(&tr->tarp, 0, sizeof tr->tarp); tr->tarp_physical = 0;
    tr->drum_repeat_active = 0; tr->drum_repeat2_active = 0;
    tr->drum_repeat_pending = 0; tr->drum_repeat2_pending = 0;
    tr->fx_post = 0; tr->fx_pre = 0;
    tr->last_poly_at_press = 0;
    tr->drum_lane_mute = 0; tr->drum_lane_solo = 0;
    memset(tr->at_last_sent, 0xFF, sizeof tr->at_last_sent);
    tr->at_last_clip = tr->active_clip;
    NIDX_DROP(tr);
    memset(tr->drum_tick_in_step, 0, sizeof tr->drum_tick_in_step);
    memset(tr->drum_current_step, 0, sizeof tr->drum_current_step);
    /* the row's notes in the order playback plays them (fl_ix: by tick, a
     * ratchet's later hit before a note struck on its tick — the hits it
     * scheduled fire first), each struck as a written-in copy's is */
    clip_t *T = &inst->tracks[t].clips[CLIP_HID0 + row];
    const uint32_t nn = f->hn < T->note_count ? f->hn : T->note_count;
    for (uint32_t i = 0; i < nn; i++) rec.out[i] = T->notes[fl_ix[i]];
    for (uint32_t i = 0; i < nn; i++) {
        note_t *n = &T->notes[i];
        *n = rec.out[i];
        n->suppress_until_wrap = 0;
        n->pad[1] = n->pad[1] == 0xFF ? FL_PAD_OWN : (uint8_t)(FL_PAD_KEY | (n->pad[1] & 0x7F));
        n->pad[0] = 0;
    }
    T->occ_dirty = 1;
    rec.ixn = nn; rec.ixp = 0;
    rec.Tn = T->notes; rec.T = T;
    if (!rec.win_ok) { clip_init(&rec.win); rec.win_ok = 1; }
    rec.w0 = rec.w1 = 0; rec.wi = 0;
    tr->clips = &rec.win;              /* (the copy's clip: the window, slot 0) */
    tr->active_clip = 0;
    tr->at_last_clip = 0;
    inst->note_epoch_t[t]++;
    /* the regions' launches */
    rec.rn = 0; rec.bn = 0;
    for (int i = 0; i < f->rn && rec.rn < SONG_ROWS; i++) {
        const song_rg_t *r = fl_rg(s, i);
        const uint32_t xo = (r->start - f->a0) * (uint32_t)TICKS_PER_STEP, xe = xo + r->len * (uint32_t)TICKS_PER_STEP;
        /* a link carrying its clip straight on from the one before: no launch, nothing handed off */
        const int cont = i > 0 && song_link_cont(inst, t, f->i0 + i);
        if (!cont) rec.bev[rec.bn++] = (rec_bev_t){ xo, REC_HAND, 0 };
        if (fl_launches(inst, i) && fl_region_setup(inst, i, 0)) {
            const int k = rec.rn++;
            rec_rg_t *g = &rec.rg[k];
            const song_unroll_t *u = &s->ur;
            g->xo = u->xo; g->end = u->xo + u->R;
            g->pos0 = u->pos0; g->cyc = u->cyc ? u->cyc : 1u;
            g->launch = 1;
            g->xe = xe; g->sc = (uint8_t)fl_src_slot(s, t, i); g->copy = !SONG_RG_LINKED(r);
            rec_params(inst, i, &g->p);
            rec.bev[rec.bn++] = (rec_bev_t){ xo, cont ? (uint8_t)REC_OUT : (uint8_t)REC_LAUNCH, (uint8_t)k };
            /* a play-once region running out before its end: the track stops there */
            if (g->end < xe) rec.bev[rec.bn++] = (rec_bev_t){ g->end, REC_HAND, 0xFF };
        }
        /* its end into a gap (or the span's end): handed off there */
        const int next = i + 1 < f->rn && fl_rg(s, i + 1)->start == r->start + r->len;
        if (!next) rec.bev[rec.bn++] = (rec_bev_t){ xe, REC_HAND, 0xFF };
    }
    /* (in time order; a tick's hand-off before its launch) */
    for (int a = 1; a < rec.bn; a++)
        for (int b = a; b > 0 && rec.bev[b - 1].x > rec.bev[b].x; b--) { const rec_bev_t q = rec.bev[b]; rec.bev[b] = rec.bev[b - 1]; rec.bev[b - 1] = q; }
    memset(&s->ur, 0, sizeof s->ur);
    rec.ri = 0; rec.bi = 0;
    rec.x = 0;
    rec.base = f->a0 * (uint32_t)TICKS_PER_STEP;
    rec.limit = f->len_out * (uint32_t)f->tps_out;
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
        rec.tail_arp = !(f->comb && nx < s->rg_n[t] && s->rg[t][nx].start == f->cb);
    }
    rec.on = 0; rec.oi = 0;
    rec.tps = f->tps_out ? f->tps_out : TICKS_PER_STEP;
}

/* The copy's playhead on the row at tick x (forward from its top). */
static void rec_seek(seq8_track_t *tr, uint32_t x) {
    (void)tr; (void)x;
    rec.w1 = 0;                        /* (the window is laid again where it now plays) */
}
/* The window laid from tick x (on its step): the row's notes from there, as
 * many steps as hold about REC_WIN of them (at least one step, at most 256),
 * with the steps' own settings (a Slicer step's sound). */
#define REC_WIN 48
static int rec_window(seq8_track_t *tr, uint32_t x) {
    clip_t *w = &rec.win;
    const clip_t *T = rec.T;
    const uint32_t tps = rec.tps;
    const uint32_t w0 = x - x % tps;
    while (rec.wi < rec.ixn && rec.Tn[rec.wi].tick < w0) rec.wi++;
    uint32_t k = rec.wi, steps = 0;
    while (steps < 256) {
        const uint32_t e = w0 + (steps + 1u) * tps;
        uint32_t k2 = k;
        while (k2 < rec.ixn && rec.Tn[k2].tick < e) k2++;
        if (steps && k2 - rec.wi > REC_WIN) break;
        if (k2 - rec.wi > w->note_cap) { if (!steps) { rec.lost = 1; return 0; } break; }
        k = k2; steps++;
    }
    w->note_count = 0;
    for (uint32_t i = rec.wi; i < k; i++) {
        w->notes[w->note_count] = rec.Tn[i];
        w->notes[w->note_count].tick -= w0;
        w->note_count++;
    }
    const uint32_t s0 = w0 / tps;
    for (uint32_t j = 0; j < steps; j++) {
        const uint32_t sj = s0 + j < T->cap ? s0 + j : 0;
        w->step_xrev[j] = T->step_xrev[sj]; w->step_xsemi[j] = T->step_xsemi[sj];
        w->step_xstart[j] = T->step_xstart[sj]; w->step_xlen[j] = T->step_xlen[sj];
    }
    w->ticks_per_step = (uint16_t)tps;
    w->length = (uint16_t)steps; w->loop_start = 0;
    w->playback_dir = 0; w->playback_audio_reverse = 0; w->pp_dir_state = +1;
    w->occ_dirty = 1;
    rec.w0 = w0; rec.w1 = w0 + steps * tps;
    tr->current_step = (uint16_t)((x - w0) / tps);
    tr->tick_in_step = (x - w0) % tps;
    tr->current_clip_tick = x - w0;
    NIDX_DROP(tr);
    return 1;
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
        /* nothing under way: on to the block before the next thing that
         * happens (a note of the row, the song's next move, the span's end) */
        if (rec.x >= 0 && rec.x < (int64_t)rec.limit && rec_idle(tr)) {
            const uint32_t x = (uint32_t)rec.x;
            while (rec.ixp < rec.ixn && rec.Tn[rec.ixp].tick < x) rec.ixp++;
            uint32_t n = rec.limit;
            if (rec.ixp < rec.ixn && rec.Tn[rec.ixp].tick < n) n = rec.Tn[rec.ixp].tick;
            if (rec.bi < rec.bn && rec.bev[rec.bi].x < n) n = rec.bev[rec.bi].x;
            if (n > x + 2u) {
                rec_clock_at(inst, tr, n - 1u);
                if (rec.x < (int64_t)x) rec_clock_at(inst, tr, x);   /* (never back) */
                if (rec.x >= 0) rec_seek(tr, (uint32_t)rec.x);
            }
        }
        /* a block: the clocks, what the queues hold due, then its ticks */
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
            /* the song on this tick: what sounds handed off, a region's
             * launch bringing its effects in (as song_place_track does) */
            while (rec.bi < rec.bn && rec.bev[rec.bi].x <= x) {
                const rec_bev_t *e = &rec.bev[rec.bi++];
                if (e->x != x) continue;
                if (e->kind == REC_HAND) {
                    /* a written-in copy ending here hands its tail on (song_tail_at_end) */
                    if (rec.ri > 0) {
                        const rec_rg_t *g = &rec.rg[rec.ri - 1];
                        if (g->copy && g->xe == x && g->end == x) song_tail_out(inst, t, &rec.live.clips[g->sc]);
                    }
                    song_carry_hand_off(inst, tr);
                    if (e->ri == 0xFF) rec.ri = 0;
                }
                else {
                    if (e->kind == REC_LAUNCH) pfx_apply_params(&tr->pfx, &rec.rg[e->ri].p);
                    rec.ri = e->ri + 1;
                }
            }
            if (x >= rec.limit) tr->clip_playing = 0;   /* (past the span: what sounds rings out) */
            if (x == rec.limit) {
                /* the span's end: an echo sounding on whose note-off the
                 * queue holds (not one still waiting on its note's end) is
                 * handed on so (FL_PAD_TOFF: a Retrig after may cut it) */
                rec_flush(x);
                for (int q = 0; q < tr->pfx.event_count; q++) {
                    const pfx_event_t *ev = &tr->pfx.events[q];
                    if (ev->flags || (ev->msg[0] & 0xF0) != 0x80) continue;
                    if (rec.open[ev->msg[1] & 0x7F].valid && (rec.open[ev->msg[1] & 0x7F].tag & 0x200)) rec.open[ev->msg[1] & 0x7F].qoff = 1;
                }
            }
            if (x >= rec.w1 && x < rec.limit && !rec_window(tr, x)) break;
            rec.in_tick = 1; rec.cur = x;
            inst->in_tick = 1;
            track_play_tick(inst, t);
            /* the row plays straight through; SEQ ARP's retrigger follows the
             * region's own clip wrapping (render's), never the row's */
            const uint8_t pr = tr->pfx.arp.pending_retrigger;
            track_advance_tick(inst, t);
            uint8_t wrap = 0;
            if (rec.ri > 0) {
                const rec_rg_t *g = &rec.rg[rec.ri - 1];
                if (x >= g->xo && x < g->end && (g->pos0 + (x - g->xo) + 1u) % g->cyc == 0) wrap = 1;
            }
            tr->pfx.arp.pending_retrigger = (uint8_t)(pr | (wrap && tr->pfx.arp.style != 0 && tr->pfx.arp.retrigger));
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
            int sounding = tr->pfx.event_count > 0;
            for (int p = 0; p < 128 && !sounding; p++) sounding = rec.open[p].valid && (rec.open[p].stamp < rec.limit || (rec.open[p].tag & 0x200));
            if (!sounding || rec.x >= (int64_t)rec.limit + REC_TAIL) {
                for (int p = 0; p < 128; p++)                /* (still sounding: ended where the recording stops) */
                    if (rec.open[p].valid) rec_close(p, (uint32_t)rec.x);
                rec.nopen = 0;
                rec.done = 1;
            }
        }
    }

    inst->rec_on = 0; inst->rec_tag = 0;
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
    return rec.done || rec.lost;
}

/* What the recording sounded, into the copy's row d: a bounded number of
 * notes a call. 1 = all written. */
static int rec_write(clip_t *d) {
    const uint32_t gmax = (uint32_t)d->cap * d->ticks_per_step;   /* (no longer than a saved copy keeps) */
    for (int b = 0; b < 4096 && rec.oi < rec.on; b++, rec.oi++) {
        const note_t *n = &rec.out[rec.oi];
        (void)fl_write_k(rec.f, d, n->tick, n->gate > gmax ? gmax : n->gate, n->pitch, n->vel, n->pad[1]);
    }
    return rec.oi >= rec.on;
}
static uint32_t rec_count(void) { return rec.on; }

/* The recording lost events (a block sent more than it holds). */
static int rec_failed(void) { return rec.lost; }

/* Past the last note's start the recording wrote (a tail's included). */
static uint32_t rec_tend(void) { return rec.tend; }

/* A written-in copy's TAIL: the echoes its span's notes still had to sound
 * past its end, stored past the copy's length (the recorder writes them
 * there). The track leaving the copy at its end (the song crossing on by
 * itself) hands them to its echo queue, each as far past the end as it was,
 * so they ring on into what comes next as live echoes do — a Retrig there
 * drops them, a SEQ ARP takes them. */
static void song_tail_out(seq8_instance_t *inst, int t, const clip_t *cl) {
    seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode == PAD_MODE_DRUM || pad_mode_sampled(tr->pad_mode)) return;
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t end = (uint32_t)cl->length * tps;
    const double spt = (double)MOVE_FRAMES_PER_BLOCK * (double)rec_thr(inst) / (double)rec_dlt(inst);
    play_fx_t *fx = &tr->pfx;
    const uint8_t ch = tr->channel;
    for (uint16_t i = 0; i < cl->note_count; i++) {
        const note_t *n = &cl->notes[i];
        if (!n->active || n->tick < end) continue;
        if (n->pad[1] == FL_PAD_TOFF) {
            /* an echo sounding on: its note-off queued as an echo's is */
            for (int pp = 0; pp < (int)tr->play_pending_count; pp++) {
                if (tr->play_pending[pp].src_pitch != n->pitch || tr->play_pending[pp].lane_idx != 0xFF) continue;
                pfx_active_t *an = &fx->active_notes[n->pitch & 0x7F];
                if (!an->active || fx->event_count + an->gen_count > MAX_PFX_EVENTS) break;
                const uint64_t off = fx->sample_counter + (uint64_t)((double)(n->gate ? n->gate : 1u) * spt + 0.5);
                for (int g = 0; g < an->gen_count; g++) pfx_q_insert(fx, off, (uint8_t)(0x80 | an->channel), an->gen_notes[g], 0, 0);
                an->active = 0;
                tr->play_pending[pp] = tr->play_pending[--tr->play_pending_count];
                break;
            }
            continue;
        }
        if (n->pad[1] != FL_PAD_TAIL) continue;
        if (fx->event_count + 2 > MAX_PFX_EVENTS) break;
        const uint64_t on = fx->sample_counter + (uint64_t)((double)(n->tick - end) * spt + 0.5);
        const uint64_t off = on + (uint64_t)((double)(n->gate ? n->gate : 1u) * spt + 0.5);
        const uint8_t p = (uint8_t)clamp_i((int)n->pitch + (int)tr->transpose, 0, 127);
        pfx_q_insert(fx, on, (uint8_t)(0x90 | ch), p, n->vel ? n->vel : 1, PFX_EV_ECHO);
        pfx_q_insert(fx, off, (uint8_t)(0x80 | ch), p, 0, 0);
    }
}
