/* seq8_flatten.c — Flatten: every region of a track written into ONE region,
 * from the first region's start to the last one's end, loop off. Part of the
 * seq8.c single translation unit (included after seq8_unroll.c); never
 * compiled on its own. Runs on the SPI thread as a song job, a bounded amount
 * per audio block: no allocation, no file I/O, no logging.
 *
 * Each region is walked with the Unroll engine (song_t.ur): its notes as they
 * play — passes, Iter, direction, offset, a play-once region's end — written
 * at the region's place in the one clip (ur.xo), built in a fresh row; the
 * swap (the regions go, the one region comes, their rows are let go) is one
 * change on this thread. An edit to the track's regions or their clips
 * meanwhile starts it again. Only with the transport stopped (Josh,
 * 2026-11-30, as Combine): asked for while it runs, or the transport started
 * before the swap, it is refused (SONG_JOB_PLAYING) and nothing changes.
 *
 * SAME settings (every region's clip: play effects, quantize, step size, and
 * its steps on the one clip's grid): the notes keep their micro-timing and the
 * clip carries the settings, live, as each region did. Ratchet, Random and a
 * Slicer step's sound stay step settings.
 *
 * Automation: each target any region automates becomes one lane over the
 * whole span, written as playback hands it over — inside a region what its
 * lane plays (its Scale written into the values); after a region the value
 * its lane left holds until the next region launches; a region launching
 * without the lane gets the outgoing lane's give-back (pa_midi_give_back /
 * its rest); before the first region with it, that lane's rest. Pad pressure
 * the same, 0 at each launch (at_auto_release), nothing before its first
 * point. */

_Static_assert(FL_TARGETS == PA_MAX_TARGETS, "song_flat_t.tgt holds every target");
_Static_assert(sizeof(((song_flat_t *)0)->apitch) == AT_MAX_LANES, "song_flat_t.apitch holds every pressure lane");

enum { FL_SETUP = 0, FL_COUNT, FL_GROW, FL_WRITE, FL_LANES, FL_AT, FL_SWAP,
       FL_SORT, FL_FXC, FL_FXROW, FL_FXW, FL_UDONE };
enum { FLL_COUNT = 0, FLL_GROW, FLL_WRITE };
static void fl_pick_tps(seq8_instance_t *inst);
static int fl_comb_qo(const seq8_instance_t *inst, int i, const clip_pfx_params_t *p);

/* Region i of the walk: the track's region i0 + i (i0 0 for a whole-track
 * Flatten; a Combine's range starts at its first region inside it). Every
 * index here is the walk's. */

static const song_rg_t *fl_rg(const song_t *s, int i) {
    return &s->rg[s->fl.t][s->fl.i0 + i];
}

/* The slot a region's content is read from: its row, or — a split's right
 * half still waiting for its copy — the row that copy reads; a link (only a
 * Combine walks one: Flatten refuses it) its Session clip, read, never
 * written. */
static int fl_src_slot(const song_t *s, int t, int i) {
    const song_rg_t *r = &s->rg[t][s->fl.i0 + i];
    if (SONG_RG_LINKED(r)) return SONG_RG_SLOT(r);
    return song_job_root(s, t, CLIP_HID0 + r->row);
}

/* The play effects of two clips the same (the struct up to its last field:
 * no padding inside it, only after). */
static int fl_pfx_same(const clip_pfx_params_t *a, const clip_pfx_params_t *b) {
    return !memcmp(a, b, offsetof(clip_pfx_params_t, rmx_bdep) + sizeof a->rmx_bdep);
}

/* ---- units ---------------------------------------------------------------- */

/* Region i's lane of the unit (a drum track): its n-th lane of the unit's
 * note, in lane order; or NULL. */
static const drum_lane_t *fl_dlane(const seq8_instance_t *inst, int i) {
    const song_t *s = &inst->song;
    const song_flat_t *f = &s->fl;
    const drum_clip_t *dc = inst->tracks[f->t].drum_clips[fl_src_slot(s, f->t, i)];
    for (int l = 0; dc && l < DRUM_LANES; l++)
        if (l == f->uocc[f->ui] && dl_owned(dc, l) && dl_r(dc, l)->midi_note == f->unote[f->ui]) return dl_r(dc, l);
    return NULL;
}
/* Region i's clip of the unit: the region's clip, or its lane of the note. */
static const clip_t *fl_usrc(const seq8_instance_t *inst, int i) {
    const song_t *s = &inst->song;
    if (!s->fl.drum) return &inst->tracks[s->fl.t].clips[fl_src_slot(s, s->fl.t, i)];
    const drum_lane_t *dl = fl_dlane(inst, i);
    return dl ? &dl->clip : NULL;
}
/* ...and its play effects, as a melodic clip's (a drum lane's are a subset:
 * no pitch, no harmony, no arpeggio). */
static void fl_upfx(const seq8_instance_t *inst, int i, clip_pfx_params_t *p) {
    if (!inst->song.fl.drum) { *p = fl_usrc(inst, i)->pfx_params; return; }
    clip_pfx_params_init(p);
    const drum_lane_t *dl = fl_dlane(inst, i);
    if (!dl) return;
    const drum_pfx_params_t *d = &dl->pfx_params;
    p->gate_time = d->gate_time; p->velocity_offset = d->velocity_offset; p->quantize = d->quantize;
    p->delay_time_idx = d->delay_time_idx; p->delay_level = d->delay_level; p->repeat_times = d->repeat_times;
    p->fb_velocity = d->fb_velocity; p->fb_gate_time = d->fb_gate_time; p->fb_clock = d->fb_clock;
    p->delay_retrig = d->delay_retrig; p->note_length_mode = d->note_length_mode;
}
/* The unit's clip in row `row` of the one clip being built (a drum lane:
 * once it is owned), or NULL. */
static clip_t *fl_udst(seq8_instance_t *inst, int row) {
    song_flat_t *f = &inst->song.fl;
    seq8_track_t *tr = &inst->tracks[f->t];
    if (!f->drum) return &tr->clips[CLIP_HID0 + row];
    drum_clip_t *dc = tr->drum_clips[CLIP_HID0 + row];
    return dc && dl_owned(dc, f->ulane[f->ui]) ? &dc->lane_p[f->ulane[f->ui]]->clip : NULL;
}

/* The track's regions and everything about their clips the one clip is built
 * from, folded into one number: a change meanwhile starts Flatten again. */
static uint32_t fl_sig(const seq8_instance_t *inst, int t) {
    const song_t *s = &inst->song;
    const seq8_track_t *tr = &inst->tracks[t];
    uint32_t h = 2166136261u;
#define FLH(v) do { h ^= (uint32_t)(v); h *= 16777619u; } while (0)
    FLH(s->rg_n[t]);
    /* the regions walked: all of them, or a Combine's range (any edit to the
     * track moves rg_n or what these indices hold, and starts it again) */
    const int n = s->fl.comb ? (s->fl.i0 + s->fl.rn <= s->rg_n[t] ? s->fl.rn : 0) : s->rg_n[t];
    FLH(s->fl.i0); FLH(n);
    for (int i = 0; i < n; i++) {
        const song_rg_t *r = fl_rg(s, i);
        const int sc = fl_src_slot(s, t, i);
        FLH(r->start); FLH(r->len); FLH(r->off); FLH((uint32_t)r->row | (uint32_t)r->loop << 8 | (uint32_t)r->lnk << 16); FLH(sc);
        if (tr->pad_mode == PAD_MODE_DRUM) {
            const drum_clip_t *dc = tr->drum_clips[sc];
            FLH(ur_drum_sig(dc));
            for (int l = 0; dc && l < DRUM_LANES; l++) {   /* each lane's note and effects too */
                if (!dl_owned(dc, l)) continue;
                const uint8_t *p = (const uint8_t *)&dl_r(dc, l)->pfx_params;
                FLH(dl_r(dc, l)->midi_note);
                for (size_t k = 0; k < sizeof(drum_pfx_params_t); k++) FLH(p[k]);
            }
        }
        const clip_t *c = &tr->clips[sc];
        FLH(c->length); FLH(c->loop_start); FLH(c->ticks_per_step);
        FLH((uint32_t)c->playback_dir << 8 | c->playback_audio_reverse); FLH(c->note_count);
        if (tr->pad_mode != PAD_MODE_DRUM) {
            const uint8_t *p = (const uint8_t *)&c->pfx_params;
            for (size_t k = 0; k < offsetof(clip_pfx_params_t, rmx_bdep) + 1; k++) FLH(p[k]);
        }
        for (int e = 0; e < PA_MAX_ENTRIES; e++) {
            const pa_entry_t *pe = &inst->pa_entries[e];
            if (pe->used && pe->track == t && pe->clip == sc) { FLH(pe->target); FLH(pe->count); FLH(pe->flags); }
        }
        const at_auto_t *a = at_r((seq8_track_t *)tr, sc);
        for (int l = 0; l < AT_MAX_LANES; l++) { FLH(a->pitch[l]); FLH(a->count[l]); }
    }
#undef FLH
    return h;
}

/* ---- effects written in ------------------------------------------------ */

/* The region being walked, when its effects are written in: its play effects
 * as its track plays them, and the instance (the engine's note writer has
 * neither). SPI thread, one Flatten at a time. */
static play_fx_t fl_fx;
static clip_pfx_params_t fl_up;                   /* ...and its settings (a drum lane's, as a clip's) */
static seq8_instance_t *fl_inst;

/* Does a clip's sound need its notes walked in time order (an echo or an
 * arpeggio depends on the notes around it)? */
static int fl_needs_order(const clip_pfx_params_t *p) {
    return (p->repeat_times > 0 && p->delay_level > 0) || p->seq_arp_style != 0;
}

/* A remixed note's sound on its step (ur_rmx_ni): its source step's Dir and
 * pitch with the remix's flip and semitones on top, written as a step's own
 * (a flip turns a set Dir round, and a step that followed its slice into the
 * slice's opposite: a Dir has no "follow, flipped") — as Bake writes REMIX
 * (rmx_slicer_apply). */
static void fl_rmx_sound(seq8_instance_t *inst, int t, const clip_t *src, uint16_t sidx, uint8_t pitch,
                         uint8_t *xrev, uint8_t *xsemi) {
    const uint16_t k = ur_rmx_ni;
    const int semi = (int)(int8_t)src->step_xsemi[sidx] + ur_rmx_ss[k];
    uint8_t dir = src->step_xrev[sidx] <= AU_SDIR_REV ? src->step_xrev[sidx] : AU_SDIR_SLICE;
    if (ur_rmx_sr[k]) {
        if (dir == AU_SDIR_SLICE) {
            const int sl = (int)pitch - AU_NOTE_BASE;
            const au_clip_t *sc = au_slot(inst, t, AU_SLC);
            const int srev = sl >= 0 && sl < AU_MAX_SLICES ? sc->sl[sl].rev : 0;
            dir = srev ? AU_SDIR_FWD : AU_SDIR_REV;
        } else dir = dir == AU_SDIR_FWD ? AU_SDIR_REV : AU_SDIR_FWD;
    }
    *xrev = dir;
    *xsemi = (uint8_t)(int8_t)(semi < -48 ? -48 : semi > 48 ? 48 : semi);
}

/* Slot c of track t's notes as its REMIX plays them, into ur_rmx_n: built as
 * playback builds them (au_rmx_slicer_build), the track's own remix state
 * put back after, so what it is playing is untouched. What the build writes
 * is exactly what is kept: the fields below and the remixed notes. (Its
 * scratch, inst->rmx_w, carries nothing from one rmx_bar_ex to the next:
 * every track in it is emptied where that call first writes it.) */
static void fl_rmx_build(seq8_instance_t *inst, int t, int c) {
    au_track_t *at = &inst->au_trk[t];
    static note_t sn[AU_RMX_SN];
    static uint8_t sv[AU_RMX_SN], sr[AU_RMX_SN];
    static int8_t ss[AU_RMX_SN];
    const uint8_t on = at->rmx_on, type = at->rmx_type, var = at->rmx_var, rvel = at->rmx_rvel;
    const uint8_t sclip = at->rmx_sclip, slive = at->rmx_slive;
    const uint16_t snn = at->rmx_sn_n;
    const rmx_dials_t dl = at->rmx_dl;
    memcpy(sn, inst->rmx_sn[t], sizeof sn); memcpy(sv, inst->rmx_sv[t], sizeof sv);
    memcpy(sr, inst->rmx_sr[t], sizeof sr); memcpy(ss, inst->rmx_ss[t], sizeof ss);
    au_rmx_slicer_build(inst, t, c);
    ur_rmx_nn = at->rmx_sn_n;
    memcpy(ur_rmx_n, inst->rmx_sn[t], (size_t)ur_rmx_nn * sizeof(note_t));
    memcpy(ur_rmx_sr, inst->rmx_sr[t], ur_rmx_nn);
    memcpy(ur_rmx_ss, inst->rmx_ss[t], ur_rmx_nn);
    memcpy(ur_rmx_sv, inst->rmx_sv[t], ur_rmx_nn);
    at->rmx_on = on; at->rmx_type = type; at->rmx_var = var; at->rmx_rvel = rvel;
    at->rmx_dl = dl; at->rmx_sclip = sclip; at->rmx_slive = slive; at->rmx_sn_n = snn;
    memcpy(inst->rmx_sn[t], sn, sizeof sn); memcpy(inst->rmx_sv[t], sv, sizeof sv);
    memcpy(inst->rmx_sr[t], sr, sizeof sr); memcpy(inst->rmx_ss[t], ss, sizeof ss);
}

/* Note n of the source, firing on F of the one clip, written as it sounds
 * (dst NULL: counted): Random rolled, NOTE FX (gate, Len, velocity, octave,
 * offset, note random, octaver, harmonies), the ratchet as its hits (each a
 * 1/r step apart, as long as one), cut at the region's end; a Slicer step's
 * sound with it. Returns the notes it makes. */
static int fl_wi_note(song_unroll_t *u, const clip_t *src, clip_t *dst, int64_t F, const note_t *n, uint16_t sidx) {
    seq8_instance_t *inst = fl_inst;
    play_fx_t *fx = &fl_fx;
    fx->rng = fx->rng * 1664525u + 1013904223u;       /* as step_trig_pass rolls */
    const uint8_t rp = src->step_random[sidx];
    if (rp && rp < 100 && ((fx->rng >> 8) % 100u) >= rp) return 0;
    const seq8_track_t *tr = &inst->tracks[u->t];
    const uint32_t gate = compute_effective_gate_ticks(u->tps, n->gate, fl_up.note_length_mode, fx->gate_time);
    /* a drum lane's note ends at its gate or the lane's own (GATE_TICKS x Gate),
     * whichever is later (drum_pfx_note_off): the one clip's lane plays it so */

    const int vel = clamp_i((int)n->vel + fx->velocity_offset, 1, 127);
    const int sa = inst->scale_aware && (tr->pad_mode == PAD_MODE_MELODIC_SCALE || tr->pad_mode == PAD_MODE_CONDUCT);
    uint8_t gen[MAX_GEN_NOTES];
    const int gc = pfx_build_gen_notes(inst, sa, fx, (int)n->pitch, 0 /* the track's transpose stays live */, gen);
    const uint32_t r = src->step_ratchet[sidx] < 2 ? 1u : src->step_ratchet[sidx];
    const uint32_t sub = r > 1 ? u->tps / r : 0;
    uint32_t g = r > 1 ? (sub ? sub : 1u) : gate;
    /* a drum lane's hit sounds at least its lane's own GATE_TICKS x Gate
     * (drum_pfx_note_off): the one clip's lane plays that floor at its own
     * Gate (f->ugt) — the regions' own where they share it, else their
     * lowest, and this region's floor written into the hit (a ratchet's too) */
    if (inst->song.fl.drum && (uint32_t)fx->gate_time != inst->song.fl.ugt) {
        const uint32_t lg = (GATE_TICKS * (uint32_t)fx->gate_time + 50u) / 100u;
        if (lg > g) g = lg;
    }
    if (g > 65535u) g = 65535u;
    const uint32_t end = u->xo + (u->Rx ? u->Rx : u->R);
    int made = 0;
    for (uint32_t k = 0; k < r; k++) {
        const int64_t tk64 = F + (int64_t)k * sub;
        if (tk64 < 0) continue;                    /* (a hit before the span: it played before) */
        const uint32_t tk = (uint32_t)tk64;
        if (k && tk >= end) break;
        for (int gi = 0; gi < gc; gi++) {
            made++;
            int ni;
            if (!dst || (ni = clip_insert_note(dst, tk, (uint16_t)g, gen[gi], (uint8_t)vel)) < 0) continue;
            dst->notes[ni].pad[0] = gen[0];        /* its primary: a scale-aware echo moves every copy by the primary's degrees */
            ur_snd(ni, src, n, sidx, u->rmx, u->t);   /* (a Slicer's: its own sound) */
            dst->notes[ni].suppress_until_wrap = k ? 1 : 0;   /* (a ratchet's later hit: fl_after; this row is never played) */
            /* its source's key (playback's retrigger guard): a written-in
             * copy's note keeps the key it was struck by; 0xFF, a strike of
             * its own (an echo's or arpeggio's note written in before) */
            dst->notes[ni].pad[1] = n->pad[1] == FL_PAD_OWN ? 0xFF
                                  : n->pad[1] == (FL_PAD_OWN | FL_PAD_WAIT) ? 0xFE   /* (a drum echo waiting for its hit's end: still so) */
                                  : (n->pad[1] & FL_PAD_KEY) ? (uint8_t)(n->pad[1] & 0x7F) : n->pitch;
            const uint16_t d = note_step(tk, dst->cap, u->tps_out);
            if (ur_own[d]) continue;
            ur_own[d] = 2;
            dst->step_xrev[d] = src->step_xrev[sidx]; dst->step_xsemi[d] = src->step_xsemi[sidx];
            dst->step_xstart[d] = src->step_xstart[sidx]; dst->step_xlen[d] = src->step_xlen[sidx];
            if (u->rmx) fl_rmx_sound(inst, u->t, src, sidx, n->pitch, &dst->step_xrev[d], &dst->step_xsemi[d]);
        }
    }
    return made;
}

static int fl_launches(const seq8_instance_t *inst, int i);
static int fl_region_setup(seq8_instance_t *inst, int i, int notes);
/* the recorder (seq8_record.c) */
#ifndef REC_BUDGET
#define REC_BUDGET 1536                /* ticks the recorder plays per audio block */
#endif
static int  rec_needed(seq8_instance_t *inst);
static void rec_begin(seq8_instance_t *inst);
static int  rec_run(seq8_instance_t *inst, int budget);
static int  rec_write(clip_t *d);
static uint32_t rec_count(void);
static int  rec_failed(void);
static uint32_t rec_tend(void);

/* ---- echoes and arpeggios, in time order ---------------------------------- */

/* The notes written so far, sorted by tick: an index into their row, built a
 * bounded number of steps per block (a heapsort: it resumes anywhere). */
static uint16_t fl_ix[CLIP_NOTE_CAP(CLIP_CAP_MAX)];
_Static_assert(CLIP_NOTE_CAP(CLIP_CAP_MAX) <= 65536, "fl_ix holds note indices in 16 bits");

/* by tick, then by the order they were written in: notes on one tick go out
 * in the order playback plays them (a heapsort alone is not stable, and which
 * of two strikes on a tick comes first decides what a shared pitch does) */
static int fl_after(const note_t *nt, uint16_t a, uint16_t b) {
    if (nt[a].tick != nt[b].tick) return nt[a].tick > nt[b].tick;
    /* a ratchet's later hit (marked in the row being sorted:
     * suppress_until_wrap) before a note struck on its tick — playback fires
     * the hits it scheduled before it plays the tick's notes */
    if (nt[a].suppress_until_wrap != nt[b].suppress_until_wrap) return nt[b].suppress_until_wrap;
    return a > b;
}
static void fl_sift(const note_t *nt, uint32_t i, uint32_t n) {
    for (;;) {
        uint32_t c = 2 * i + 1;
        if (c >= n) return;
        if (c + 1 < n && fl_after(nt, fl_ix[c + 1], fl_ix[c])) c++;
        if (!fl_after(nt, fl_ix[c], fl_ix[i])) return;
        const uint16_t q = fl_ix[c]; fl_ix[c] = fl_ix[i]; fl_ix[i] = q;
        i = c;
    }
}

/* 1 = sorted. */
static int fl_sort_step(song_flat_t *f, const clip_t *T) {
    uint32_t b = 0;
    if (!f->sorted) {
        f->hn = T->note_count;
        for (uint32_t k = 0; k < f->hn; k++) fl_ix[k] = (uint16_t)k;
        f->hi = f->hn / 2; f->he = f->hn;
        f->sorted = 1;
        return 0;
    }
    while (f->hi > 0 && b < 2048) { f->hi--; fl_sift(T->notes, f->hi, f->hn); b++; }
    while (!f->hi && f->he > 1 && b < 2048) {
        const uint16_t q = fl_ix[0]; fl_ix[0] = fl_ix[f->he - 1]; fl_ix[f->he - 1] = q;
        f->he--;
        fl_sift(T->notes, 0, f->he);
        b++;
    }
    return !f->hi && f->he <= 1;
}

/* The walk's events (an arpeggio's input: notes and echoes, on and off), a
 * min-heap by tick, ons before offs on one tick (as the bake reads them). */
typedef struct { uint32_t key; uint16_t gate; uint8_t pitch, vel; uint32_t src; } fl_ev_t;   /* src: a drum echo's hit's tick + 1, its off waiting for that hit's end (0: not) */
static uint32_t fl_ev_src, fl_cur_src;          /* the src pushed; the src of the echo going out (fl_out) */
#define FL_EVQ 8192
static fl_ev_t fl_evq[FL_EVQ];
static uint32_t fl_evn, fl_evlost;
static arp_engine_t fl_arp;
static uint16_t fl_rate;
/* the arpeggio's last two notes, held back: one still ringing past 100 % is
 * cut where the next of its pitch starts (arp_fire_step's hand-over) */
static struct { uint32_t t; uint32_t g; uint8_t p, v, used; } fl_pend[2];

static void fl_ev_push_g(uint32_t t, int on, uint8_t pitch, uint8_t vel, uint32_t gate) {
    if (fl_evn >= FL_EVQ) { fl_evlost++; return; }
    uint32_t i = fl_evn++;
    const uint32_t key = t * 2u + (on ? 0u : 1u);
    while (i && fl_evq[(i - 1) / 2].key > key) { fl_evq[i] = fl_evq[(i - 1) / 2]; i = (i - 1) / 2; }
    fl_evq[i] = (fl_ev_t){ key, (uint16_t)(gate > 65535u ? 65535u : gate), pitch, vel, fl_ev_src };
}
static void fl_ev_push(uint32_t t, int on, uint8_t pitch, uint8_t vel) { fl_ev_push_g(t, on, pitch, vel, 0); }
static fl_ev_t fl_ev_pop(void) {
    const fl_ev_t top = fl_evq[0], last = fl_evq[--fl_evn];
    uint32_t i = 0;
    for (;;) {
        uint32_t c = 2 * i + 1;
        if (c >= fl_evn) break;
        if (c + 1 < fl_evn && fl_evq[c + 1].key < fl_evq[c].key) c++;
        if (fl_evq[c].key >= last.key) break;
        fl_evq[i] = fl_evq[c]; i = c;
    }
    if (fl_evn) fl_evq[i] = last;
    return top;
}

/* What is struck, as playback strikes it, one note per strike, each keyed
 * as playback keys it — so the copy plays as the regions did: playback
 * counts each pitch's notes and strikes it once while any sounds, as it did
 * live. A note of the clip is keyed by its own pitch before NOTE FX (its
 * key): the copies one strike of it makes are written each with that key
 * (note_t pad[1] = FL_PAD_KEY | key, which playback strikes as one note of
 * that key: seq8_render.c), and the same key struck again ends them first
 * (the retrigger guard). An echo or an arpeggio's note is a strike of its
 * own (FL_PAD_OWN). Sources start in time order; their ends wait in a heap,
 * and an end on a tick goes before a start on it. Saved with the note (its
 * fifth field), so a copy loaded from a file plays the same. */
static struct { uint32_t t, id; uint8_t live; } fl_src[128];
static uint32_t fl_src_id;
typedef struct { uint32_t t, id; uint8_t key, kind; } fl_off_t;   /* kind 0: source key's end (id), 1: an echo's own (id: its note) */
#define FL_OFFQ 8192
static fl_off_t fl_offq[FL_OFFQ];
static uint32_t fl_offn;

/* the row walked's note being written (its sound, ur_nsnd, goes with it to
 * the second row: fl_nsnd); -1 none */
static int32_t fl_wsrc = -1;
static uint8_t fl_nsnd[CLIP_NOTE_CAP(CLIP_CAP_MAX)][5];
static int fl_write_k(song_flat_t *f, clip_t *d, uint32_t t, uint32_t g, uint8_t p, uint8_t v, uint8_t k) {
    f->made++;
    if (!d) return -1;
    if (g < 1) g = 1;
    /* a drum lane written in plays at its regions' lowest Gate (f->ugt), so
     * its own floor never lengthens a note: the gate stored is what that
     * Gate scales back to the length it sounded (each region's floor is in it) */
    if (f->drum && f->ugt && f->ugt != 100 && !k) {   /* (a struck note, k: its gate is played as written, seq8_render.c) */
        /* the stored gate that Gate plays as exactly g (compute_effective_gate_ticks) */
        const uint32_t want = g;
        uint32_t x = (want * 100u + f->ugt - 1u) / f->ugt;
        while (x > 1u && (((x - 1u) * f->ugt + 50u) / 100u) >= want) x--;
        while (((x * f->ugt + 50u) / 100u) < want) x++;
        g = x < 1u ? 1u : x;
    }
    if (g > 65535u) g = 65535u;
    const int ni = clip_insert_note(d, t, (uint16_t)g, p, v);
    if (ni >= 0) { d->notes[ni].pad[0] = 0; d->notes[ni].pad[1] = k; }
    if (ni >= 0 && fl_wsrc >= 0 && (uint32_t)ni < CLIP_NOTE_CAP(CLIP_CAP_MAX)) memcpy(fl_nsnd[ni], ur_nsnd[fl_wsrc], 5);
    return ni;
}
static void fl_write(song_flat_t *f, clip_t *d, uint32_t t, uint32_t g, uint8_t p, uint8_t v) { (void)fl_write_k(f, d, t, g, p, v, 0); }
/* a written note ended at t (no longer than it was) */
static void fl_cut(clip_t *d, int ni, uint32_t t) {
    if (!d || ni < 0 || ni >= d->note_count) return;
    note_t *n = &d->notes[ni];
    if (n->tick + n->gate > t) n->gate = (uint16_t)(t > n->tick ? t - n->tick : 1u);
}
static void fl_off_push(uint32_t t, uint8_t key, uint8_t kind, uint32_t id) {
    if (fl_offn >= FL_OFFQ) { fl_evlost++; return; }
    uint32_t i = fl_offn++;
    while (i && fl_offq[(i - 1) / 2].t > t) { fl_offq[i] = fl_offq[(i - 1) / 2]; i = (i - 1) / 2; }
    fl_offq[i] = (fl_off_t){ t, id, key, kind };
}
static fl_off_t fl_off_pop(void) {
    const fl_off_t top = fl_offq[0], last = fl_offq[--fl_offn];
    uint32_t i = 0;
    for (;;) {
        uint32_t c = 2 * i + 1;
        if (c >= fl_offn) break;
        if (c + 1 < fl_offn && fl_offq[c + 1].t < fl_offq[c].t) c++;
        if (fl_offq[c].t >= last.t) break;
        fl_offq[i] = fl_offq[c]; i = c;
    }
    if (fl_offn) fl_offq[i] = last;
    return top;
}
/* every end up to and including tick t */
static void fl_settle(song_flat_t *f, clip_t *d, uint32_t t) {
    (void)f; (void)d;
    while (fl_offn && fl_offq[0].t <= t) {
        const fl_off_t o = fl_off_pop();
        if (o.kind) continue;
        if (fl_src[o.key].live && fl_src[o.key].id == o.id) fl_src[o.key].live = 0;   /* (struck again since: already ended) */
    }
}
/* a copy p of the clip's note keyed `key`, struck on t for g */
static void fl_src_on(song_flat_t *f, clip_t *d, uint32_t t, uint8_t key, uint8_t p, uint8_t v, uint32_t g) {
    if (p > 127 || key > 127) return;
    if (f->drum) { (void)fl_write_k(f, d, t, g, p, v, (uint8_t)(FL_PAD_KEY | f->uocc[f->ui])); return; }   /* a drum lane: each note its own, keyed on the lane it played on */
    fl_settle(f, d, t);
    /* the same key again: its copies end first — written whole all the
     * same: played on its key, the copy's strike ends them there itself, as
     * live (its retrigger guard; a note cut short to the tick would end by
     * its own gate first, and the pitch another key holds would go too) */
    if (fl_src[key].live && fl_src[key].t != t) fl_src[key].live = 0;
    if (!fl_src[key].live) {
        fl_src[key].live = 1; fl_src[key].t = t; fl_src[key].id = ++fl_src_id;
        fl_off_push(t + (g ? g : 1u), key, 0, fl_src[key].id);
    }
    (void)fl_write_k(f, d, t, g ? g : 1u, p, v, (uint8_t)(FL_PAD_KEY | key));
}
/* a source of its own (an echo, an arpeggio's note) */
static uint32_t fl_last_t = UINT32_MAX;          /* the walk's last strike: its tick and source */
static uint32_t fl_tend;                         /* a drum lane's walk: past its last TAIL echo's start (0 none) */
static uint8_t fl_keep_wait;                     /* a written-in echo walked again that waited for its hit's end (0xFE): still waits */
static void fl_out(song_flat_t *f, clip_t *d, uint32_t t, uint32_t g, uint8_t p, uint8_t v) {
    if (p > 127) return;
    if (f->drum) {                                /* (an echo: a strike of no lane) */
        /* past the copy's end: its TAIL, stored past its length and handed
         * to the lane's echo queue when the song leaves the copy there
         * (song_tail_out) */
        const int tail = t >= f->len_out * f->tps_out;
        if (tail && t + 1u > fl_tend) fl_tend = t + 1u;
        fl_settle(f, d, t);
        /* its hit still the lane's last (no hit since, which would have
         * ended it): live, its off waits for that hit's end */
        const uint8_t w = fl_keep_wait || (fl_cur_src && fl_last_t == fl_cur_src - 1u) ? FL_PAD_WAIT : 0;
        const int ni = fl_write_k(f, d, t, g, p, v, (uint8_t)((tail ? FL_PAD_TAIL : FL_PAD_OWN) | w));
        /* (sounding until its end: a Retrig hit before then cuts it, fl_echo_drop) */
        fl_off_push(t + (g ? g : 1u), p, 1, ni < 0 ? 0xFFFFFFFFu : (uint32_t)ni);
        return;
    }
    fl_settle(f, d, t);
    const int ni = fl_write_k(f, d, t, g ? g : 1u, p, v, FL_PAD_OWN);
    fl_off_push(t + (g ? g : 1u), p, 1, ni < 0 ? 0xFFFFFFFFu : (uint32_t)ni);
}
static void fl_out_flush(song_flat_t *f, clip_t *d) {
    fl_settle(f, d, UINT32_MAX);
}

static void fl_pend_flush(song_flat_t *f, clip_t *d) {
    /* in time order: the output counts each pitch's sources as they start */
    const int first = fl_pend[0].used && fl_pend[1].used && fl_pend[1].t < fl_pend[0].t ? 1 : 0;
    for (int n = 0; n < 2; n++) {
        const int k = n ? 1 - first : first;
        if (fl_pend[k].used) { fl_out(f, d, fl_pend[k].t, fl_pend[k].g, fl_pend[k].p, fl_pend[k].v); fl_pend[k].used = 0; }
    }
}

/* A note-on under Retrig (its region's): the echoes queued go, and those
 * sounding end now (pfx_note_on's drain; one due on this very tick has just
 * gone out, for a tick). */
static uint8_t fl_last_k;
static void fl_echo_drop(song_flat_t *f, clip_t *d, uint32_t t) {
    fl_evn = 0;
    (void)f;                                      /* (a drum lane's too: its echoes play from its queue, as live, which its next hit does not end) */
    uint32_t k = 0;
    static fl_off_t keep[FL_OFFQ];
    for (uint32_t i = 0; i < fl_offn; i++) {
        if (fl_offq[i].kind && fl_offq[i].t > t) { if (fl_offq[i].id != 0xFFFFFFFFu) fl_cut(d, (int)fl_offq[i].id, t); }
        else keep[k++] = fl_offq[i];
    }
    fl_offn = 0;
    for (uint32_t i = 0; i < k; i++) fl_off_push(keep[i].t, keep[i].key, keep[i].kind, keep[i].id);
}

/* Note n's echoes (MIDI DLY: each repeat delay_time later, scaled by the
 * feedback clock, its level, feedback velocity and pitch; its gate the fixed
 * one or the note's): queued as playback queues them, ringing on past the
 * region (to the one clip's end). Written in their turn, or (arp) queued. */
static void fl_echoes(seq8_instance_t *inst, song_flat_t *f, clip_t *d, const clip_t *T, uint32_t q, int to_arp) {
    play_fx_t *fx = &fl_fx;
    const note_t *n = &T->notes[fl_ix[q]];
    if (fx->repeat_times <= 0 || fx->delay_level <= 0) return;
    const int dclk = CLOCK_VALUES[fx->delay_time_idx] / 5;   /* 480 -> 96 PPQN */
    if (dclk <= 0) return;
    /* queued as playback queues them: whether a later note-on drops them is
     * that note's region's Retrig (fl_echo_drop), decided when it strikes */
    const uint32_t limit = f->len_out * f->tps_out;
    const seq8_track_t *tr = &inst->tracks[f->t];
    const int sa = inst->scale_aware && (tr->pad_mode == PAD_MODE_MELODIC_SCALE || tr->pad_mode == PAD_MODE_CONDUCT);
    const int sampled = pad_mode_sampled(tr->pad_mode);
    int rep_vel = (int)n->vel * fx->delay_level / 127, cumul_pitch = 0, cumul_deg = 0, walk = 0;
    /* a drum lane's echo of the default Gate: its off waits for its hit's end (fl_out) */
    fl_ev_src = f->drum && fx->fb_gate_time <= 0 && !to_arp ? n->tick + 1u : 0;
    double cur = (double)dclk, cumul = 0.0;
    for (int rep = 0; rep < fx->repeat_times; rep++) {
        cumul += cur;
        const uint32_t et = n->tick + (uint32_t)(cumul + 0.5);
        /* past the one clip's end: gone — but a baked drum lane's in a
         * Combine ring on past it, as they did live (its TAIL: fl_out) */
        if (et >= limit && !(f->drum && f->comb)) break;
        if (fx->fb_note_random > 0) {
            const int rng = fx->fb_note_random;
            int lim = rng;
            if (sa) { const int sc = (int)SCALE_SIZES[eff_pad_scale(inst)]; if (lim > sc) lim = sc; }
            int g;
            switch (fx->fb_note_random_mode) {
            default:
            case 0: g = sa ? pfx_rand(fx, -lim, lim) : pfx_rand(fx, -rng, rng); break;
            case 1: { const int sm = pfx_rand(fx, -lim, lim) + pfx_rand(fx, -lim, lim) + pfx_rand(fx, -lim, lim);
                      g = (sm < 0 ? sm - 1 : sm + 1) / 3; break; }
            case 2: walk = clamp_i(walk + pfx_rand(fx, -2, 2), -lim, lim); g = walk; break;
            }
            if (sa) cumul_deg = g; else cumul_pitch = g;
        } else {
            if (sa) cumul_deg += fx->fb_note; else cumul_pitch += fx->fb_note;
        }
        if (sampled) { cumul_pitch = 0; cumul_deg = 0; }   /* an echo replays its slice */
        int pitch;
        if (sa) {
            const int prim = (int)n->pad[0];
            pitch = clamp_i((int)n->pitch + scale_transpose(inst, prim, cumul_deg) - prim, 0, 127);
        } else pitch = clamp_i((int)n->pitch + cumul_pitch, 0, 127);
        if (rep > 0) rep_vel += fx->fb_velocity;
        rep_vel = clamp_i(rep_vel, 1, 127);
        /* its gate: the fixed one, or its note's own (pfx_sched_delay_offs: the
         * note's gate times 1) */
        uint32_t eg = fx->fb_gate_time > 0 ? (uint32_t)GATE_FIXED_TICKS[fx->fb_gate_time - 1]
                    : f->drum ? (GATE_TICKS * (uint32_t)fx->gate_time + 50u) / 100u   /* a drum echo: the lane's gate */
                    : n->gate;
        if (eg < 1) eg = 1;
        /* into SEQ ARP a fixed-Gate echo waits for its note's end, as
         * playback's does (pfx_echo_waits: so the arp's steps reach it) */
        uint32_t ega = eg;
        if (fx->fb_gate_time > 0 && n->tick + (uint32_t)n->gate > et && n->tick + (uint32_t)n->gate - et > ega)
            ega = n->tick + (uint32_t)n->gate - et;
        if (to_arp) { fl_ev_push(et, 1, (uint8_t)pitch, (uint8_t)rep_vel); fl_ev_push(et + ega, 0, (uint8_t)pitch, 0); }
        else fl_ev_push_g(et, 1, (uint8_t)pitch, (uint8_t)rep_vel, eg);   /* goes out in its turn */
        cur *= (1.0 + fx->fb_clock / 100.0);      /* as playback: each repeat's delay scaled */
        if (cur < 1.0) cur = 1.0;
    }
    fl_ev_src = 0;
}

/* Region f->ri's walk begins: its effects, its notes from its start. 0 = it
 * plays nothing. */
static int fl_walk_begin(seq8_instance_t *inst, const clip_t *T) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    if (!fl_launches(inst, f->ri) || !fl_usrc(inst, f->ri) || !fl_region_setup(inst, f->ri, 0)) return 0;
    const uint32_t xo = s->ur.xo;
    f->rend = xo + s->ur.R;
    fl_upfx(inst, f->ri, &fl_up);
    pfx_init_defaults(&fl_fx);
    pfx_apply_params(&fl_fx, &fl_up);
    fl_fx.track_idx = (uint8_t)f->t;
    fl_fx.route = ROUTE_SCHWUNG;
    fl_fx.rng = 0xDE1A7EC5u ^ ((uint32_t)f->ri * 2654435761u);
    memset(&fl_arp, 0, sizeof fl_arp);
    if (!pad_mode_sampled(inst->tracks[f->t].pad_mode) && fl_fx.arp.style) {   /* no SEQ ARP on Audio */
        play_fx_t *fx = &fl_fx;
        fl_arp.style = fx->arp.style; fl_arp.rate_idx = fx->arp.rate_idx; fl_arp.octaves = fx->arp.octaves;
        fl_arp.gate_pct = fx->arp.gate_pct; fl_arp.steps_mode = fx->arp.steps_mode;
        fl_arp.retrigger = fx->arp.retrigger ? 1 : 0;
        memcpy(fl_arp.step_vel, fx->arp.step_vel, sizeof fl_arp.step_vel);
        memcpy(fl_arp.step_int, fx->arp.step_int, sizeof fl_arp.step_int);
        fl_arp.step_loop_len = fx->arp.step_loop_len ? fx->arp.step_loop_len : 8;
        if (fl_arp.step_loop_len > 8) fl_arp.step_loop_len = 8;
        fl_rate = ARP_RATE_TICKS[fl_arp.rate_idx];
        if (!fl_rate) fl_rate = 24;
    }
    memset(fl_pend, 0, sizeof fl_pend);           /* (echoes still queued ring on into this region) */
    /* its first note */
    uint32_t lo = 0, hi = f->hn;
    while (lo < hi) { const uint32_t m = (lo + hi) / 2; if (T->notes[fl_ix[m]].tick < xo) lo = m + 1; else hi = m; }
    f->p2 = lo;
    f->tk = xo;
    return 1;
}

/* WHAT A BAKE ONTO TICKS CANNOT HOLD. Playback times a DELAY echo, and a
 * note's end (pfx_note_off: its on time plus its gate, in samples), in
 * SAMPLES, while notes and arpeggio steps fire on TICKS. When an echo or a
 * note's end lands on the very tick of a note-on or an arpeggio step, which
 * goes first depends on where that tick falls inside the audio blocks at the
 * tempo of that play — so live, Retrig may or may not drop an echo due then,
 * an arpeggio may or may not take its next step on a note still held, and an
 * echo struck and cut by a Retrig on one tick is a note of no length (a
 * written note is a tick at least). This walk takes one order for every
 * such tie (echoes due on a tick before its notes, offs before ons) and is
 * exact everywhere else; Bake and whole-track Flatten take the same. A test
 * comparing a bake with live playback keeps its echoes off its notes' ticks. */
/* Every region, in order, from f->ri: its notes, echoes and arpeggio into d
 * (NULL: counted). 1 = done. */
static int fl_walk(seq8_instance_t *inst, const clip_t *T, clip_t *d) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    uint32_t b = 0;
    if (!f->ri && !f->rin && !f->made) {         /* (a pass begins) */
        memset(fl_src, 0, sizeof fl_src); fl_offn = 0;
        fl_evn = 0; fl_last_t = UINT32_MAX; fl_tend = 0;
    }
    while (f->ri < f->rn) {
        if (!f->rin) {
            if (!fl_walk_begin(inst, T)) { f->ri++; continue; }
            f->rin = 1;
            if (fl_arp.style)                     /* echoes still queued from before go out as they were (live: into the arp) */
                while (fl_evn) { const fl_ev_t e = fl_ev_pop(); fl_cur_src = e.src; fl_out(f, d, e.key / 2u, e.gate, e.pitch, e.vel); fl_cur_src = 0; }
        }
        const uint32_t xo = s->ur.xo;
        if (!fl_arp.style) {
            /* the region's notes and the echoes due by each, in time order
             * (echoes due later wait, into the next region) */
            for (;;) {
                if (!(f->p2 < f->hn && T->notes[fl_ix[f->p2]].tick < f->rend)) break;
                if (b++ >= 1024) return 0;
                const uint32_t nt = T->notes[fl_ix[f->p2]].tick;
                /* the queue fires before the tick's notes on a melodic track; a
                 * drum lane strikes first, its Retrig dropping an echo due then */
                if (fl_evn && (f->drum && fl_fx.delay_retrig ? fl_evq[0].key / 2u < nt : fl_evq[0].key / 2u <= nt)) {
                    const fl_ev_t e = fl_ev_pop();
                    fl_cur_src = e.src; fl_out(f, d, e.key / 2u, e.gate, e.pitch, e.vel); fl_cur_src = 0;
                    continue;
                }
                const note_t *n = &T->notes[fl_ix[f->p2]];
                /* this region's Retrig, as a source strikes (once: its copies on
                 * this tick are the same strike) */
                if (fl_fx.delay_retrig && (f->drum || !(nt == fl_last_t && n->pad[1] == fl_last_k))) fl_echo_drop(f, d, nt);
                fl_last_t = nt; fl_last_k = n->pad[1];
                fl_wsrc = fl_ix[f->p2];
                if (n->pad[1] >= 0xFE) { fl_keep_wait = n->pad[1] == 0xFE; fl_out(f, d, n->tick, n->gate, n->pitch, n->vel); fl_keep_wait = 0; }
                else fl_src_on(f, d, n->tick, n->pad[1], n->pitch, n->vel, n->gate);
                fl_wsrc = -1;
                fl_echoes(inst, f, d, T, f->p2, 0);
                f->p2++;
            }
        } else {
            arp_engine_t *a = &fl_arp;
            while (f->tk < f->rend) {
                if (b++ >= 8192) return 0;
                const uint32_t tk = f->tk;
                /* this tick's notes: on now, off at their gate's end; their echoes */
                while (f->p2 < f->hn && T->notes[fl_ix[f->p2]].tick == tk) {
                    const note_t *n = &T->notes[fl_ix[f->p2]];
                    fl_ev_push(tk, 1, n->pitch, n->vel);
                    fl_ev_push(tk + n->gate, 0, n->pitch, 0);
                    fl_echoes(inst, f, d, T, f->p2, 1);
                    f->p2++;
                }
                const uint32_t mt = tk - xo;          /* the arpeggio's clock: from the region's launch */
                while (fl_evn && fl_evq[0].key == tk * 2u) {
                    const fl_ev_t e = fl_ev_pop();
                    const int was_empty = a->held_count == 0;
                    arp_add_note(a, e.pitch, e.vel);
                    if (was_empty || a->retrigger) arp_retrigger(a, mt);
                }
                while (fl_evn && fl_evq[0].key == tk * 2u + 1u) { const fl_ev_t e = fl_ev_pop(); arp_release_note(a, e.pitch); }
                while (fl_evn && fl_evq[0].key < tk * 2u) (void)fl_ev_pop();   /* (none: kept in order) */
                f->tk++;
                if (a->held_count == 0) {
                    /* nothing held: the clock waits for the next event (the bake skips these ticks) */
                    uint32_t nx = f->rend;
                    if (f->p2 < f->hn && T->notes[fl_ix[f->p2]].tick < nx) nx = T->notes[fl_ix[f->p2]].tick;
                    if (fl_evn && fl_evq[0].key / 2u < nx) nx = fl_evq[0].key / 2u;
                    if (nx > f->tk) f->tk = nx;
                    continue;
                }
                if (a->pending_first_note) {
                    /* a phrase begins, as arp_tick starts one: Sync waits for the
                     * clock's boundary (the clock restarts at Play: the song's
                     * top), free starts on the note; the Arp Steps column
                     * re-anchors there */
                    if (fl_fx.seq_arp_sync && (f->a0 * (uint32_t)TICKS_PER_STEP + tk) % fl_rate) continue;
                    a->master_anchor = mt;
                    a->pending_first_note = 0;
                } else {
                    a->ticks_until_next--;
                    if (a->ticks_until_next > 0) continue;
                }
                const uint32_t mp = mt - a->master_anchor;
                a->step_pos = (uint8_t)((mp / fl_rate) % a->step_loop_len);
                uint8_t slevel = a->step_vel[a->step_pos];
                if (a->steps_mode == 0) slevel = 255;
                const int step_off = a->steps_mode != 0 && slevel == 0;
                if (step_off && a->steps_mode == 2) { a->ticks_until_next = (int32_t)fl_rate; continue; }
                uint8_t pitch, vel;
                if (!step_off && arp_compute_step(a, &fl_fx, &pitch, &vel)) {
                    int v = (int)vel;
                    if (a->steps_mode != 0 && slevel >= 1 && slevel <= 127) v = (int)slevel;
                    v = clamp_i(v, 1, 127);
                    if (a->step_int[a->step_pos]) pitch = (uint8_t)scale_transpose(inst, (int)pitch, (int)a->step_int[a->step_pos]);
                    uint32_t gate = ((uint32_t)fl_rate * a->gate_pct) / 100u;
                    if (gate < 1) gate = 1;
                    if (a->gate_pct <= 100 && gate >= fl_rate) gate = fl_rate - 1u;
                    for (int k = 0; k < 2; k++)          /* a note of this pitch still ringing ends here */
                        if (fl_pend[k].used && fl_pend[k].p == pitch && fl_pend[k].t + fl_pend[k].g > tk) fl_pend[k].g = tk - fl_pend[k].t;
                    if (fl_pend[0].used && fl_pend[1].used) {   /* the older goes out */
                        const int o = fl_pend[0].t <= fl_pend[1].t ? 0 : 1;
                        fl_out(f, d, fl_pend[o].t, fl_pend[o].g, fl_pend[o].p, fl_pend[o].v);
                        fl_pend[o].used = 0;
                    }
                    const int k = fl_pend[0].used ? 1 : 0;
                    fl_pend[k].t = tk; fl_pend[k].g = gate; fl_pend[k].p = pitch; fl_pend[k].v = (uint8_t)v; fl_pend[k].used = 1;
                } else if (step_off) {
                    uint8_t dp, dv;
                    arp_compute_step(a, &fl_fx, &dp, &dv);
                }
                a->cycle_step_count++;
                a->ticks_until_next = (int32_t)fl_rate;
            }
            fl_pend_flush(f, d);
            fl_evn = 0;                           /* its own held notes end with it (the arp restarts with a section) */
        }
        f->rin = 0;
        f->ri++;
    }
    while (fl_evn) {                              /* echoes still due after the last note */
        const fl_ev_t e = fl_ev_pop();
        fl_cur_src = e.src; fl_out(f, d, e.key / 2u, e.gate, e.pitch, e.vel); fl_cur_src = 0;
    }
    fl_out_flush(f, d);
    return 1;
}

static void fl_release_dst(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    /* a Combine's rows stay held (its swap lets every one go): emptied only */
    if (f->fx_set) {
        if (!f->comb) s->hold[f->t] &= ~(1ull << f->fx_row);
        song_row_release(inst, f->t, f->fx_row);
        f->fx_set = 0;
    }
    if (!f->dst_set) return;
    if (!f->comb) s->hold[f->t] &= ~(1ull << f->dst_row);
    song_row_release(inst, f->t, f->dst_row);
    f->dst_set = 0;
}

/* A Flatten's answer: over Flatten Song, a track refused is not hidden by
 * the next one's OK (song_t.fl_err keeps the worst since the verb). */
static void fl_answer(song_t *s, int err) {
    if (err == SONG_JOB_OK && s->fl_err != SONG_JOB_OK) err = s->fl_err;
    s->fl_err = (uint8_t)err;
    s->job_err = (uint8_t)err;
}

static void fl_abandon(seq8_instance_t *inst, int err) {
    song_t *s = &inst->song;
    fl_release_dst(inst);
    if (s->fl.comb) {                             /* a Combine fails whole: its swap answers, changing nothing */
        if (!s->uq.err) s->uq.err = (uint8_t)(err == SONG_JOB_OK ? SONG_JOB_MOVED : err);
    } else fl_answer(s, err);
    memset(&s->fl, 0, sizeof s->fl);
    memset(&s->ur, 0, sizeof s->ur);
}

/* Region i of the track walked with the Unroll engine: what it plays, from
 * its offset, for as long as it plays (its length; a play-once region to its
 * content's end), landing at its place in the one clip. 0 = it plays nothing. */
static int fl_region_setup(seq8_instance_t *inst, int i, int notes) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    song_unroll_t *u = &s->ur;
    const seq8_track_t *tr = &inst->tracks[f->t];
    const song_rg_t *r = fl_rg(s, i);
    const int sc = fl_src_slot(s, f->t, i);
    /* the unit's clip for its notes; the region's own clip (a drum clip's
     * container) for its automation */
    const clip_t *src = notes ? fl_usrc(inst, i) : &tr->clips[sc];
    if (!src) return 0;                           /* this region has no lane of the note */
    memset(u, 0, sizeof *u);
    u->t = f->t; u->src_row = (uint8_t)(sc - CLIP_HID0); u->sc = (uint8_t)sc;
    if (!notes && f->drum) {                      /* drum automation reads the drum window off the master clock */
        uint32_t wt;
        u->drum = 1;
        pa_drum_window(tr, sc, &u->dws, &u->dwl, &wt);
        if (!u->dwl) u->dwl = (uint32_t)SEQ_STEPS_DEFAULT * TICKS_PER_STEP;
    }
    u->tps = src->ticks_per_step ? src->ticks_per_step : TICKS_PER_STEP;
    u->L = src->length ? src->length : 1;
    u->ls = src->loop_start;
    u->dir = src->playback_dir; u->aud = src->playback_audio_reverse;
    u->cyc = (uint32_t)playback_cycle_steps(u->dir, u->aud, u->L) * u->tps;
    if (!u->cyc) return 0;
    u->el0 = u->pos0 = r->off * (uint32_t)TICKS_PER_STEP;
    u->rloop = r->loop;
    if (r->loop) {
        u->R = r->len * (uint32_t)TICKS_PER_STEP;
    } else {
        const uint32_t content = song_content_ticks(tr, sc);
        if (u->el0 >= content) return 0;
        u->R = content - u->el0;
        if (u->R > r->len * (uint32_t)TICKS_PER_STEP) u->R = r->len * (uint32_t)TICKS_PER_STEP;
    }
    u->k0 = u->kp = u->el0 / u->cyc;
    if (f->comb && SONG_RG_LINKED(r)) {
        /* a link its clip carries straight on into — from the link before
         * it, or from a combined copy's edge (song_chain_pos; only a Combine
         * walks links, and a chain may begin before its range) — is not
         * launched again: its passes, its arpeggio and its lanes go on from
         * where the chain was launched */
        uint32_t el, e0;
        song_chain_pos(inst, f->t, f->i0 + i, &el, &e0);
        if (el != u->el0) {
            u->el0 = u->pos0 = el;
            u->kp = e0 / u->cyc;
            u->k0 = u->pos0 / u->cyc;
        }
    }
    /* a ratchet's hits, cut where its region stops — unless the clip carries
     * straight on into the next link inside the span (no launch drops them;
     * a combined copy carried on into holds them already) */
    u->Rx = 0;
    if (f->comb && notes && f->i0 + i + 1 < s->rg_n[f->t] && i + 1 < f->rn && song_link_cont(inst, f->t, f->i0 + i + 1))
        u->Rx = f->span - (r->start - f->a0) * (uint32_t)TICKS_PER_STEP;
    u->kN = (u->pos0 + u->R - 1) / u->cyc + 1;
    u->k = u->k0;
    /* the first region, carried on into from before the span, or a link
     * carried on into from a combined copy (whose end cut them): the ratchet
     * hits the chain still had to play here, from its pass before too */
    u->rneg = f->comb && notes && f->wi
              && ((i == 0 && song_link_cont(inst, f->t, f->i0))
                  || (SONG_RG_LINKED(r) && song_edge_cont(inst, f->t, f->i0 + i, NULL, NULL)));
    if (u->rneg && u->k0 > u->kp) u->k = u->k0 - 1;
    u->tps_out = f->tps_out;
    if (notes) fl_upfx(inst, i, &fl_up);
    {
        play_fx_t fx;
        pfx_init_defaults(&fx);
        pfx_apply_params(&fx, notes ? &fl_up : &src->pfx_params);
        u->q = (uint8_t)clamp_i(fx.quantize, 0, 100);
    }
    u->qo = f->wi ? 0 : u->q;                     /* written in: quantize in the positions */
    if (f->comb && notes && !f->wi) {
        /* a Combine's region: quantize live where its steps are the copy's;
         * its ratchets and Len carried through a finer step (Len written
         * into each note: the copy's is off) */
        u->qo = (uint8_t)fl_comb_qo(inst, i, &fl_up);
        u->fin = 1;
        if (fl_up.note_length_mode && fl_up.note_length_mode <= 8)
            u->lenb = (uint16_t)(((uint32_t)LEN_TICK_NUM[fl_up.note_length_mode] * u->tps + LEN_TICK_DEN[fl_up.note_length_mode] / 2u)
                                 / LEN_TICK_DEN[fl_up.note_length_mode]);
    }
    u->xo = (r->start - f->a0) * (uint32_t)TICKS_PER_STEP;
    u->wi = f->wi && notes;
    u->flc = !f->wi && notes && !f->comb;          /* (a Combine's copy plays its ratchets on, as one clip) */
    if (u->wi) {
        /* its effects, as its track plays them; its rolls from the same seed
         * each time it is walked (counted, then written: the same notes) */
        fl_inst = inst;
        pfx_init_defaults(&fl_fx);
        pfx_apply_params(&fl_fx, &fl_up);
        fl_fx.track_idx = (uint8_t)f->t;
        fl_fx.route = ROUTE_SCHWUNG;
        fl_fx.rng = 0xF1A77E2Du ^ ((uint32_t)i * 2654435761u) ^ ((uint32_t)f->ui << 24);
        fl_fx.note_random_walk = 0;
    }
    u->W = u->R;
    if (notes) ur_map_cycle(u, src);
    /* a Combine over a Slicer clip with REMIX on: what it plays is the remix */
    u->rmx = f->comb && notes && tr->pad_mode == PAD_MODE_SLICER && src->pfx_params.rmx_on;
    if (u->rmx) { ur_inst = inst; fl_rmx_build(inst, f->t, sc); }   /* (its slices read through the instance, as Make unique reads them) */
    return 1;
}

/* ---- a Combine: the regions' effects kept live ----------------------------
 * The copy plays its regions' effects LIVE, as any unique region does (Josh,
 * 2026-12-01): it carries the first region's settings, and each setting the
 * regions play differently is written as automation, every region's value
 * from its start (its SETTING lane: song_flat_t.sset). The notes are copied
 * onto the finest step any region needs, as Make unique copies them (its
 * ratchets and Len carried through the finer step; quantize, where a region
 * is on another step, in the positions). */

/* Setting k of pa_seq_defs (1..25: the melodic play effects) as p holds it. */
static int fl_set_val(const clip_pfx_params_t *p, int k) {
    switch (k) {
    case 1:  return p->octave_shift;
    case 2:  return p->note_offset;
    case 3:  return p->velocity_offset;
    case 4:  return p->quantize;
    case 5:  return p->gate_time;
    case 6:  return p->note_random;
    case 7:  return p->octaver;
    case 8:  return p->harmonize_1;
    case 9:  return p->harmonize_2;
    case 10: return p->harmonize_3;
    case 11: return p->delay_time_idx;
    case 12: return p->delay_level;
    case 13: return p->repeat_times;
    case 14: return p->fb_velocity;
    case 15: return p->fb_note;
    case 16: return p->fb_gate_time;
    case 17: return p->delay_retrig;
    case 18: return p->fb_note_random;
    case 19: return p->fb_clock;
    case 20: return p->seq_arp_style;
    case 21: return p->seq_arp_rate;
    case 22: return p->seq_arp_octaves;
    case 23: return p->seq_arp_gate;
    case 24: return p->seq_arp_retrigger;
    case 25: return p->seq_arp_sync;
    }
    return 0;
}
#define FL_SET_FIRST 1
#define FL_SET_LAST  25

/* Region i of a Combine: the quantize the copy plays it at live — its own,
 * unless its steps are not the copy's (or Audio style moves it backwards):
 * then quantize is in the positions and it plays at 0. */
static int fl_comb_qo(const seq8_instance_t *inst, int i, const clip_pfx_params_t *p) {
    const clip_t *c = fl_usrc(inst, i);
    if (!c) return p->quantize;
    if (inst->song.fl.qz) return 0;
    const uint32_t tc = c->ticks_per_step ? c->ticks_per_step : TICKS_PER_STEP;
    if (tc != inst->song.fl.tps_out || (c->playback_audio_reverse && c->playback_dir)) return 0;
    return clamp_i(p->quantize, 0, 100);
}

/* Region i's value of setting k, as the copy plays it. */
static int fl_comb_val(const seq8_instance_t *inst, int i, int k) {
    clip_pfx_params_t p;
    fl_upfx(inst, i, &p);
    return k == 4 ? fl_comb_qo(inst, i, &p) : fl_set_val(&p, k);
}

/* Does setting k sound in region i? A delay setting with no echoes, a
 * SEQ ARP setting with the arp off, does not. */
static int fl_set_heard(const clip_pfx_params_t *p, int k) {
    /* (the switches themselves: always; and Retrig, which drops the echoes
     * still ringing from the region before though this one's are off) */
    if (k == 12 || k == 13 || k == 17 || k == 20) return 1;
    if (k >= 11 && k <= 19) return p->repeat_times > 0 && p->delay_level > 0;
    if (k >= 21 && k <= 25) return p->seq_arp_style != 0;
    return 1;
}

/* Is this track's Combine baked (its regions differ in a setting
 * automation cannot carry: their effects written into the notes)? */
static int fl_comb_baked(const seq8_instance_t *inst) {
    const song_flat_t *f = &inst->song.fl;
    return f->comb && ((inst->song.uq.cbk >> f->t) & 1u);
}

/* Can the regions be combined with their effects live? Every setting
 * automation cannot carry must agree where it sounds: SEQ ARP's step
 * pattern and Steps, the random modes (a Slicer's REMIX is written into the
 * notes, as Make unique writes it). 0 = they can. */
static int fl_comb_refuse(const seq8_instance_t *inst) {
    const song_flat_t *f = &inst->song.fl;
    clip_pfx_params_t p, a, r, d;
    int ha = 0, hr = 0, hd = 0;
    for (int i = 0; i < f->rn; i++) {
        if (!fl_usrc(inst, i)) continue;
        fl_upfx(inst, i, &p);
        if (p.seq_arp_style) {
            if (!ha) { a = p; ha = 1; }
            else if (p.seq_arp_steps_mode != a.seq_arp_steps_mode || p.seq_arp_step_loop_len != a.seq_arp_step_loop_len
                     || memcmp(p.seq_arp_step_vel, a.seq_arp_step_vel, sizeof a.seq_arp_step_vel)
                     || memcmp(p.seq_arp_step_int, a.seq_arp_step_int, sizeof a.seq_arp_step_int)) return 1;
        }
        if (p.note_random) {
            if (!hr) { r = p; hr = 1; } else if (p.note_random_mode != r.note_random_mode) return 1;
        }
        if (p.fb_note_random && p.repeat_times > 0 && p.delay_level > 0) {
            if (!hd) { d = p; hd = 1; } else if (p.fb_note_random_mode != d.fb_note_random_mode) return 1;
        }
    }
    return 0;
}

/* The copy's settings automation cannot carry, kept live: where every
 * region that hears one agrees (fl_comb_refuse), it is theirs — taken from
 * the first that hears it, not the first region (whose own may be unheard:
 * its SEQ ARP off, say). */
static void fl_comb_shared(const seq8_instance_t *inst, clip_pfx_params_t *d) {
    const song_flat_t *f = &inst->song.fl;
    int ha = 0, hr = 0, hd = 0;
    for (int i = 0; i < f->rn; i++) {
        if (!fl_usrc(inst, i)) continue;
        clip_pfx_params_t p;
        fl_upfx(inst, i, &p);
        if (p.seq_arp_style && !ha) {
            ha = 1;
            d->seq_arp_steps_mode = p.seq_arp_steps_mode; d->seq_arp_step_loop_len = p.seq_arp_step_loop_len;
            memcpy(d->seq_arp_step_vel, p.seq_arp_step_vel, sizeof d->seq_arp_step_vel);
            memcpy(d->seq_arp_step_int, p.seq_arp_step_int, sizeof d->seq_arp_step_int);
        }
        if (p.note_random && !hr) { hr = 1; d->note_random_mode = p.note_random_mode; }
        if (p.fb_note_random && p.repeat_times > 0 && p.delay_level > 0 && !hd) { hd = 1; d->fb_note_random_mode = p.fb_note_random_mode; }
    }
}

/* A drum lane: its regions' lane effects must be the same (a lane's effects
 * have no automation) but for its quantize and Len, which the copy writes
 * into the positions and lengths. 0 = they are. */
static int fl_comb_refuse_drum(const seq8_instance_t *inst) {
    const song_flat_t *f = &inst->song.fl;
    clip_pfx_params_t p, p0;
    int seen = 0;
    for (int i = 0; i < f->rn; i++) {
        if (!fl_usrc(inst, i)) continue;
        fl_upfx(inst, i, &p);
        p.quantize = 0; p.note_length_mode = 0;
        if (!seen) { p0 = p; seen = 1; } else if (!fl_pfx_same(&p, &p0)) return 1;
    }
    return 0;
}

/* Can the regions be copied with their settings kept live? Every clip the
 * same play effects and step size, its steps on the one clip's grid, and
 * nothing a forward clip cannot play live (Audio style moving backwards under
 * quantize, a REMIX, which plays the clip's own loop). */
static int fl_same(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    const song_flat_t *f = &s->fl;
    clip_pfx_params_t p0, p;
    uint32_t T = 0;
    for (int i = 0; i < f->rn; i++) {
        const song_rg_t *r = fl_rg(s, i);
        const clip_t *c = fl_usrc(inst, i);
        if (!c) continue;
        const uint32_t tc = c->ticks_per_step ? c->ticks_per_step : TICKS_PER_STEP;
        fl_upfx(inst, i, &p);
        if (!T) { T = tc; p0 = p; }
        if (tc != T || !fl_pfx_same(&p, &p0)) return 0;
        if (p.rmx_on) return 0;
        if (c->playback_audio_reverse && c->playback_dir && p.quantize) return 0;
        /* the region's content steps fall on the one clip's steps */
        const uint32_t xo = (r->start - f->a0) * (uint32_t)TICKS_PER_STEP;
        if ((xo + T * 64u - (r->off * (uint32_t)TICKS_PER_STEP) % (T * 64u)) % T) return 0;
    }
    return 1;
}

/* What can never be written into notes: a clip's Program / Bank (sent at its
 * launch), and on the Conductor track who responds. 0 = the regions agree;
 * 1 a Program / Bank differs; 2 the Conductor's responses do. */
static int fl_agree(const seq8_instance_t *inst, int t, int16_t pb[3]) {
    const song_t *s = &inst->song;
    const seq8_track_t *tr = &inst->tracks[t];
    pb[0] = pb[1] = pb[2] = -1;
    int unset[3] = { 0, 0, 0 };
    for (int i = 0; i < s->fl.rn; i++) {
        const clip_t *c = &tr->clips[fl_src_slot(s, t, i)];
        const int16_t v[3] = { c->program, c->bank_msb, c->bank_lsb };
        const int launches = fl_launches(inst, i);
        for (int k = 0; k < 3 && launches; k++) {   /* (a region that never launches sends nothing) */
            /* unset sends nothing (the one before stays): fine after a set
             * one; but a region that played with none before one that sets
             * it would take it, sent at the one region's start */
            if (v[k] < 0) { if (pb[k] < 0) unset[k] = 1; continue; }
            if (pb[k] >= 0 && pb[k] != v[k]) return 1;
            if (unset[k]) return 1;
            pb[k] = v[k];
        }
        if (t == inst->conductor_track && i) {
            const clip_t *c0 = &tr->clips[fl_src_slot(s, t, 0)];
            if (memcmp(c->cond_resp, c0->cond_resp, sizeof c->cond_resp) || memcmp(c->cond_oct, c0->cond_oct, sizeof c->cond_oct)
                || memcmp(c->cond_when, c0->cond_when, sizeof c->cond_when) || c->cond_lock != c0->cond_lock) return 2;
        }
    }
    return 0;
}

/* ---- lanes -------------------------------------------------------------- */

/* Does region i launch its clip at all? A play-once region whose offset is
 * past its content's end plays nothing (song_place_track): no launch, so
 * nothing is handed over at its start. */
static int fl_launches(const seq8_instance_t *inst, int i) {
    const song_t *s = &inst->song;
    const song_rg_t *r = fl_rg(s, i);
    return r->loop || r->off * (uint32_t)TICKS_PER_STEP < song_content_ticks(&inst->tracks[s->fl.t], fl_src_slot(s, s->fl.t, i));
}

/* The value lane e gives back when the clip it is on is left for one without
 * it (pa_release_scan): 1 = there is one. */
static int fl_give_back(const seq8_instance_t *inst, const pa_entry_t *e, uint16_t *v) {
    int mcc;
    if (e->target < PA_MAX_TARGETS && pa_target_is_midi(inst->pa_targets[e->target], &mcc)) {
        if (mcc == PA_CC_PB) { *v = 8192; return 1; }
        if (mcc == PA_CC_AT) { *v = 0; return 1; }
    }
    return pa_rest_value(inst, e, v);
}

/* Region i's lane for target `tgt`, driving: or NULL. */
static const pa_entry_t *fl_entry(const seq8_instance_t *inst, int i, uint16_t tgt) {
    const song_t *s = &inst->song;
    const int sc = fl_src_slot(s, s->fl.t, i);
    for (int k = 0; k < PA_MAX_ENTRIES; k++) {
        const pa_entry_t *e = &inst->pa_entries[k];
        if (e->used && e->track == s->fl.t && e->clip == sc && e->target == tgt && e->count && (e->flags & PA_FLAG_ACTIVE)) return e;
    }
    return NULL;
}

/* The joined lane's Scale, when it keeps the regions' one: values are stored
 * raw, so a value that PLAYS (a rest, a give-back) is stored unscaled. */
static pa_entry_t fl_sc_e;
static void fl_sc_set(const song_flat_t *f) {
    fl_sc_e.scale_off = f->ksc ? f->sco : 0;
    fl_sc_e.scale_ctr1 = f->ksc ? f->sctr : 0;
}

/* One point of the joined lane (written when `d` is given, else counted).
 * `v` is the value that plays: stored through the kept Scale's inverse. */
static void fl_pt(song_flat_t *f, pa_entry_t *d, uint32_t x, uint16_t v) {
    if (f->have && x <= f->lastx) return;         /* strictly after the last */
    const uint16_t sv = f->ksc ? pa_unscaled(&fl_sc_e, v) : v;
    if (d && f->need < d->pcap) { d->points[f->need].tick = x; d->points[f->need].val = sv; }
    f->need++;
    f->have = 1; f->lastx = x; f->lastv = v;
}

/* Does every region's lane for the target share one Scale, through which
 * every value that plays between them (rests, give-backs) can be stored? */
static void fl_scale_pick(seq8_instance_t *inst) {
    song_flat_t *f = &inst->song.fl;
    const uint16_t tgt = f->tgt[f->ti];
    int seen = 0;
    f->ksc = 1;
    for (int i = 0; i < f->rn && f->ksc; i++) {
        const pa_entry_t *e = fl_entry(inst, i, tgt);
        if (!e) continue;
        if (!seen) { f->sco = e->scale_off; f->sctr = e->scale_ctr1; seen = 1; }
        else if (e->scale_off != f->sco || e->scale_ctr1 != f->sctr) f->ksc = 0;
    }
    if (!f->sco && !f->sctr) f->ksc = 0;        /* 100 %: nothing to keep */
    fl_sc_set(f);
    for (int i = 0; i < f->rn && f->ksc; i++) {
        const pa_entry_t *e = fl_entry(inst, i, tgt);
        uint16_t v;
        if (e && fl_give_back(inst, e, &v) && pa_scaled(&fl_sc_e, pa_unscaled(&fl_sc_e, v)) != v) f->ksc = 0;
    }
    fl_sc_set(f);
}

/* A Combine's joined lane where its span starts, before the track's first
 * region in it: played up to there, the target holds what the track's last
 * region before the span left — its lane's last value (hq 0: that region
 * has the lane), or, when it launched without the lane, the give-back of the
 * lane before it (hq 1: the last earlier region with one). Walked as a
 * region, counting (bounded per block like any). 1 = known (or none). */
static int fl_lane_hist(seq8_instance_t *inst, pa_entry_t *d) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    song_unroll_t *u = &s->ur;
    const uint16_t tgt = f->tgt[f->ti];
    if (f->hph == 0) {
        f->hph = 2;
        int p = 0, q = 0;
        for (int i = -1; f->i0 + i >= 0 && !p; i--) if (fl_launches(inst, i)) p = i;
        if (!p) return 1;                          /* nothing played before: its rest (the walk's own rule) */
        f->hq = 0;
        if (!fl_entry(inst, p, tgt)) {
            for (int i = p - 1; f->i0 + i >= 0 && !q; i--) if (fl_launches(inst, i) && fl_entry(inst, i, tgt)) q = i;
            if (!q) return 1;
            f->hq = 1;
            p = q;
        }
        if (!fl_region_setup(inst, p, 0)) return 1;
        ur_lane_begin(u, &inst->tracks[f->t].clips[fl_src_slot(s, f->t, p)]);
        u->lsc = fl_entry(inst, p, tgt);           /* its values as they play */
        u->lstp = (uint8_t)pa_target_stepped(inst, tgt);
        u->lrok = 0;
        u->lbase = 0;
        f->hp = (int8_t)p;
        f->hph = 1;
    }
    if (f->hph != 1) return 1;
    {
        const pa_entry_t *e = fl_entry(inst, f->hp, tgt);
        if (!ur_lane_walk(inst, u, &inst->tracks[f->t].clips[fl_src_slot(s, f->t, f->hp)], e, NULL)) return 0;
        f->hph = 2;
        uint16_t gv = 0;
        const int gb = fl_give_back(inst, e, &gv);
        if (!u->lpts && !gb) return 1;
        uint16_t hv = u->lpts ? u->lval : gv;     /* (a lane of no point gives back at once) */
        if (f->hq && gb) hv = gv;                  /* a launch without the lane gave it back */
        const uint32_t xo0 = (fl_rg(s, 0)->start - f->a0) * (uint32_t)TICKS_PER_STEP;
        if (xo0) fl_pt(f, d, 0, hv);               /* held from the span's start */
        if (f->hq) f->pend = 0;                    /* (no lane on since: nothing more to give back) */
        else { f->pend = gb ? 1 : 2; f->pendv = gv; }
    }
    return 1;
}

/* The joined lane of target f->tgt[f->ti], region by region from f->ri: its
 * points counted (d NULL) or written. 1 = every region done. */
static int fl_lane_pass(seq8_instance_t *inst, pa_entry_t *d) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    song_unroll_t *u = &s->ur;
    const uint16_t tgt = f->tgt[f->ti];
    if (f->comb && !f->ri && !f->rin && !fl_lane_hist(inst, d)) return 0;
    while (f->ri < f->rn) {
        const pa_entry_t *e = fl_entry(inst, f->ri, tgt);
        const seq8_track_t *tr = &inst->tracks[f->t];
        if (!f->rin && !fl_launches(inst, f->ri)) { f->ri++; continue; }
        if (!f->rin && !f->ri && ((f->sset >> f->ti) & 1u) && !f->have) {
            /* a SETTING lane before the track's first region in the span: the
             * value the clip before the span left there (or the first
             * region's own, nothing before it) */
            const uint32_t xo = (fl_rg(s, 0)->start - f->a0) * (uint32_t)TICKS_PER_STEP;
            if (xo) {
                const int k = f->sidx[f->ti];
                const pa_seq_def_t *sd = &pa_seq_defs[k];
                const int v = fl_comb_val(inst, f->spv ? f->spv : 0, k);
                const uint16_t v14 = (uint16_t)(((int64_t)(v - sd->min) * PA_VAL_MAX * 2 + (sd->max - sd->min)) / (2 * (sd->max - sd->min)));
                fl_pt(f, d, 0, v14);
                fl_pt(f, d, xo - 1u, v14);
            }
        }
        if (!f->rin && ((f->sset >> f->ti) & 1u) && !e && fl_usrc(inst, f->ri)) {
            /* a SETTING lane, the region without a lane of its own: its own
             * setting, from its start (held up to there) */
            const uint32_t xo = (fl_rg(s, f->ri)->start - f->a0) * (uint32_t)TICKS_PER_STEP;
            const int k = f->sidx[f->ti];
            const int v = fl_comb_val(inst, f->ri, k);
            const pa_seq_def_t *sd = &pa_seq_defs[k];
            const uint16_t v14 = (uint16_t)(((int64_t)(v - sd->min) * PA_VAL_MAX * 2 + (sd->max - sd->min)) / (2 * (sd->max - sd->min)));
            if (f->have && xo) fl_pt(f, d, xo - 1u, f->lastv);
            else if (xo) fl_pt(f, d, 0, v14);     /* (before the track's first region: its value) */
            fl_pt(f, d, xo, v14);
            f->pend = 0;
            f->ri++;
            continue;
        }
        if (!f->rin) {
            const uint32_t xo = (fl_rg(s, f->ri)->start - f->a0) * (uint32_t)TICKS_PER_STEP;
            /* this region's launch hands over: the last value held up to it */
            if (f->have && xo && (f->pend || e || ((f->sset >> f->ti) & 1u))) fl_pt(f, d, xo - 1u, f->lastv);
            if (f->pend == 1 && !e) fl_pt(f, d, xo, f->pendv);   /* launched without the lane: its give-back */
            f->pend = 0;
            if (!e) { f->ri++; continue; }
            if (!f->have) {                       /* before the first region with it: its rest */
                uint16_t rv;
                if (fl_give_back(inst, e, &rv)) {
                    if (xo) fl_pt(f, d, 0, rv);
                    if (xo > 1) fl_pt(f, d, xo - 1u, rv);
                }
            }
            if (!fl_region_setup(inst, f->ri, 0)) { f->ri++; continue; }
            ur_lane_begin(u, &tr->clips[fl_src_slot(s, f->t, f->ri)]);
            u->lsc = f->ksc ? NULL : e;           /* its Scale written in, unless the joined lane keeps it */
            u->lstp = (uint8_t)pa_target_stepped(inst, tgt);
            u->lrok = 0;
            u->lbase = f->need;
            f->rin = 1;
        }
        const clip_t *src = &tr->clips[fl_src_slot(s, f->t, f->ri)];
        if (!ur_lane_walk(inst, u, src, e, d)) return 0;
        if (u->lpts) {
            f->need += u->lpts;
            f->have = 1; f->lastx = u->xo + u->lxw;
            f->lastv = f->ksc ? pa_scaled(&fl_sc_e, u->lval) : u->lval;   /* (lastv: the value that plays) */
        }
        {
            uint16_t gv;
            f->pend = fl_give_back(inst, e, &gv) ? 1 : 2;
            f->pendv = gv;
        }
        f->rin = 0;
        f->ri++;
    }
    return 1;
}

/* Region i's pressure lane for `pitch`, or -1. */
static int fl_at_lane(const seq8_instance_t *inst, int i, uint8_t pitch) {
    const song_t *s = &inst->song;
    const at_auto_t *a = at_r((seq8_track_t *)&inst->tracks[s->fl.t], fl_src_slot(s, s->fl.t, i));
    for (int l = 0; l < AT_MAX_LANES; l++) if (a->pitch[l] == pitch && a->count[l]) return l;
    return -1;
}

/* One pressure point of the joined lane. */
static void fl_at_pt(song_flat_t *f, at_auto_t *da, uint32_t x, uint8_t v) {
    if (f->have && x <= f->lastx) return;
    if (da && f->need < AT_MAX_POINTS) { da->ticks[f->al][f->need] = x; da->vals[f->al][f->need] = v; }
    f->need++;
    f->have = 1; f->lastx = x; f->lastv = v;
}

/* The track's last region before a Combine's span that launches (its walk
 * index, below 0), or 0: none. */
static int fl_prev_launch(const seq8_instance_t *inst) {
    const song_flat_t *f = &inst->song.fl;
    for (int i = -1; f->i0 + i >= 0; i--) if (fl_launches(inst, i)) return i;
    return 0;
}

/* A Combine's joined pressure lane where its span starts, before the
 * track's first region in it: played up to there, the pressure the last
 * region before the span left (a launch since would have sent it back to 0,
 * at_auto_release: then nothing). Walked counting, as fl_lane_hist. */
static int fl_at_hist(seq8_instance_t *inst, at_auto_t *da) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    song_unroll_t *u = &s->ur;
    seq8_track_t *tr = &inst->tracks[f->t];
    if (f->hph == 0) {
        f->hph = 2;
        const int p = fl_prev_launch(inst);
        if (p) f->alc = (uint8_t)fl_src_slot(s, f->t, p);   /* (the clip on before the span) */
        if (!p || fl_at_lane(inst, p, f->apitch[f->al]) < 0 || !fl_region_setup(inst, p, 0)) return 1;
        ur_lane_begin(u, &tr->clips[fl_src_slot(s, f->t, p)]);
        u->lbase = 0;
        f->hp = (int8_t)p;
        f->hph = 1;
    }
    if (f->hph != 1) return 1;
    {
        const int l = fl_at_lane(inst, f->hp, f->apitch[f->al]);
        const at_auto_t *sa = at_r(tr, fl_src_slot(s, f->t, f->hp));
        if (!(f->drum ? ur_at_walk_drum(u, sa, l, NULL) : ur_at_walk(u, NULL, sa, l, NULL))) return 0;
        f->hph = 2;
        const uint32_t xo0 = (fl_rg(s, 0)->start - f->a0) * (uint32_t)TICKS_PER_STEP;
        /* held from the span's start: over a stretch before the track's
         * first region in it, or into that region when it is the same clip
         * launched again (no release: at_auto_release) */
        if (u->lpts && u->lval && (xo0 || (uint8_t)fl_src_slot(s, f->t, 0) == f->alc)) fl_at_pt(f, da, 0, (uint8_t)u->lval);
    }
    return 1;
}

/* The joined pressure lane f->al (its pitch f->apitch[f->al]), region by
 * region: counted (da NULL) or written. 1 = done. */
static int fl_at_pass(seq8_instance_t *inst, at_auto_t *da) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    song_unroll_t *u = &s->ur;
    const uint8_t pitch = f->apitch[f->al];
    seq8_track_t *tr = &inst->tracks[f->t];
    if (f->comb && !f->ri && !f->rin && !fl_at_hist(inst, da)) return 0;
    while (f->ri < f->rn) {
        const int l = fl_at_lane(inst, f->ri, pitch);
        const at_auto_t *sa = at_r(tr, fl_src_slot(s, f->t, f->ri));
        if (!f->rin && !fl_launches(inst, f->ri)) { f->ri++; continue; }
        if (!f->rin) {
            const uint32_t xo = (fl_rg(s, f->ri)->start - f->a0) * (uint32_t)TICKS_PER_STEP;
            /* each launch sends what was sent back to 0 (at_auto_release):
             * the last value held up to it */
            /* pressure is sent back to 0 only when the launch changes the
             * clip (at_auto_release): the same clip launched again — a link
             * to it, or one it carries straight on into — holds what it had */
            const uint8_t sc = (uint8_t)fl_src_slot(s, f->t, f->ri);
            const int cont = sc == f->alc || song_edge_cont(inst, f->t, f->i0 + f->ri, NULL, NULL);   /* (or across a combined copy's kept edge) */
            f->alc = sc;
            if (f->have && xo) fl_at_pt(f, da, xo - 1u, (uint8_t)f->lastv);
            if (f->have && f->lastv && l < 0 && !cont) fl_at_pt(f, da, xo, 0);
            if (l < 0) { f->ri++; continue; }
            if (!fl_region_setup(inst, f->ri, 0)) { f->ri++; continue; }
            ur_lane_begin(u, &tr->clips[fl_src_slot(s, f->t, f->ri)]);
            u->lbase = f->need;
            if (f->have) { u->at_def = 1; u->at_v = cont ? (uint8_t)f->lastv : 0; }   /* released at the launch: 0 until its first point
                                                                                  * (carried straight on: what it held) */
            f->rin = 1;
        }
        if (!(f->drum ? ur_at_walk_drum(u, sa, l, da) : ur_at_walk(u, NULL, sa, l, da))) return 0;
        if (u->lpts) {
            f->need += u->lpts;
            f->have = 1; f->lastx = u->xo + u->lxw; f->lastv = u->lval;
        }
        f->rin = 0;
        f->ri++;
    }
    return 1;
}

/* The notes are in: the lanes next, every target any region automates. */
static void fl_lanes_begin(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    /* the targets any region automates */
    f->tn = 0;
    for (int i = 0; i < f->rn; i++) {
        const int sc = fl_src_slot(s, f->t, i);
        for (int k = 0; k < PA_MAX_ENTRIES; k++) {
            const pa_entry_t *e = &inst->pa_entries[k];
            if (!(e->used && e->track == f->t && e->clip == sc && e->count && (e->flags & PA_FLAG_ACTIVE))) continue;
            int dup = 0;
            for (int q = 0; q < f->tn; q++) dup |= f->tgt[q] == e->target;
            if (!dup && f->tn < FL_TARGETS) f->tgt[f->tn++] = e->target;
        }
    }
    /* a Combine whose span starts before the track's first region in it: a
     * lane of the track's last region before the span held its value over
     * that stretch, so the joined lane holds it too (fl_lane_hist), and gives
     * it back where the first region launches without it */
    if (f->comb && fl_rg(s, 0)->start > f->a0) {
        int p = 0;
        for (int i = -1; f->i0 + i >= 0 && !p; i--) if (fl_launches(inst, i)) p = i;
        const int sc = p ? fl_src_slot(s, f->t, p) : -1;
        for (int k = 0; p && k < PA_MAX_ENTRIES; k++) {
            const pa_entry_t *e = &inst->pa_entries[k];
            if (!(e->used && e->track == f->t && e->clip == sc && e->count && (e->flags & PA_FLAG_ACTIVE))) continue;
            int dup = 0;
            for (int q = 0; q < f->tn; q++) dup |= f->tgt[q] == e->target;
            if (!dup && f->tn < FL_TARGETS) f->tgt[f->tn++] = e->target;
        }
    }
    /* a Combine's SETTING lanes: each play-effects setting its regions
     * play differently (where it sounds) */
    f->sset = 0;
    if (f->comb && !f->drum && !fl_comb_baked(inst)) {
        /* the track's first region starting after the span does: up to it,
         * live, the clip that played before the span still set the effects
         * (what it left ringing went through them) — that region's too */
        const int pv = fl_rg(s, 0)->start > f->a0 ? fl_prev_launch(inst) : 0;
        f->spv = (int8_t)pv;
        for (int k = FL_SET_FIRST; k <= FL_SET_LAST; k++) {
            int seen = 0, v0 = 0, differs = 0;
            for (int i = pv ? pv : 0; i < f->rn && !differs; i = (i < 0 ? 0 : i + 1)) {
                if (!fl_usrc(inst, i) || !fl_launches(inst, i)) continue;
                clip_pfx_params_t p;
                fl_upfx(inst, i, &p);
                if (!fl_set_heard(&p, k)) continue;
                const int v = fl_comb_val(inst, i, k);
                if (!seen) { v0 = v; seen = 1; } else differs = v != v0;
            }
            /* (heard in one region only, it differs from the others' all the same: the copy carries the first's) */
            if (!differs && seen) {
                clip_pfx_params_t p0;
                int i0 = 0;
                while (i0 < f->rn - 1 && !fl_usrc(inst, i0)) i0++;
                fl_upfx(inst, i0, &p0);
                differs = (k == 4 ? fl_comb_qo(inst, i0, &p0) : fl_set_val(&p0, k)) != v0;
            }
            if (!differs) continue;
            char key[PA_TARGET_LEN];
            snprintf(key, sizeof key, "seq:%d:%s", f->t, pa_seq_defs[k].key);
            pa_lock(inst); pa_write_begin(inst);
            const int id = pa_target_id(inst, key);
            pa_write_end(inst); pa_unlock(inst);
            if (id < 0) { fl_abandon(inst, SONG_JOB_FULL); return; }
            int q = 0;
            while (q < f->tn && f->tgt[q] != id) q++;
            if (q == f->tn) { if (f->tn >= FL_TARGETS) { fl_abandon(inst, SONG_JOB_FULL); return; } f->tgt[f->tn++] = (uint16_t)id; }
            f->sset |= 1ull << q;
            f->sidx[q] = (uint8_t)k;
        }
    }
    f->ti = 0; f->lph = FLL_COUNT;
    f->ri = 0; f->rin = 0; f->have = 0; f->pend = 0; f->need = 0; f->hph = 0;
    f->phase = FL_LANES;
}

/* Every region's effects written in: which need the ordered walk, and the
 * one clip's step. 0 = refused (abandoned). */
static int fl_wi_setup(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    const seq8_track_t *tr = &inst->tracks[f->t];
    f->wi = 1;
    (void)tr; (void)fl_needs_order;
    for (int i = 0; i < f->rn; i++) {
        const clip_t *c = fl_usrc(inst, i);
        /* REMIX on a Slicer: a Combine writes the remix in (fl_rmx_build); Flatten does not yet */
        if (c && !f->drum && !f->comb && c->pfx_params.rmx_on) { fl_abandon(inst, SONG_JOB_DIFFERS); return 0; }
    }
    f->ord = 1;                                   /* written in: always walked in time order (what sounds, as playback sends it) */
    fl_pick_tps(inst);
    return 1;
}

/* The one clip's step: the largest that divides every region's and puts each
 * one's steps on the clip's (where a Slicer step's sound sits); coarser if
 * the span needs it (the notes are where they play). */
static void fl_pick_tps(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    f->tps_out = TPS_VALUES[0];
    for (int k = 5; k >= 0; k--) {
        const uint32_t T = TPS_VALUES[k];
        int ok = !f->comb || f->span % T == 0;   /* a Combine's copy loops its span: whole steps of it */
        for (int i = 0; i < f->rn && ok; i++) {
            const song_rg_t *r = fl_rg(s, i);
            const clip_t *c = fl_usrc(inst, i);
            if (!c) continue;
            const uint32_t tc = c->ticks_per_step ? c->ticks_per_step : TICKS_PER_STEP;
            const uint32_t xo = (r->start - f->a0) * (uint32_t)TICKS_PER_STEP, el = r->off * (uint32_t)TICKS_PER_STEP;
            ok = tc % T == 0 && (xo + T * 64u - el % (T * 64u)) % T == 0;
        }
        if (ok) { f->tps_out = (uint16_t)T; break; }
    }
    for (int k = 0; k < 6 && (f->span + f->tps_out - 1u) / f->tps_out > CLIP_CAP_MAX; k++)
        if (TPS_VALUES[k] > f->tps_out && (!f->comb || f->span % TPS_VALUES[k] == 0)) f->tps_out = TPS_VALUES[k];
    f->len_out = (f->span + f->tps_out - 1u) / f->tps_out;
}

/* Row k (0: the first, dst_row; 1: the second, fx_row) of the track taken
 * and held, and on a drum track its drum clip in place with the regions'
 * clip settings. 1 = ready, 0 = not yet, -1 = abandoned. */
static int fl_take_row(seq8_instance_t *inst, int k) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    seq8_track_t *tr = &inst->tracks[f->t];
    uint8_t *row = k ? &f->fx_row : &f->dst_row, *set = k ? &f->fx_set : &f->dst_set;
    if (!*set) {
        int h;
        if (f->comb) {
            /* a Combine's: held for it already, one index across its tracks
             * (the copy's row is the second: the walk ends there) */
            h = k ? f->crow : f->cscr;
            if (!((__atomic_load_n(&inst->hid_locked, __ATOMIC_ACQUIRE) >> h) & 1u)) return 0;
        } else {
        /* every row of the track in use (regions + rows jobs hold): none will come */
        if (s->rg_n[f->t] + __builtin_popcountll(s->hold[f->t]) >= SONG_ROWS) { fl_abandon(inst, SONG_JOB_ROWS); return -1; }
        h = song_free_row(inst, f->t, 0);
        if (h < 0) return 0;                      /* the feeder has not locked one yet */
        }
        hid_row_ensure(inst, h);
        song_row_release(inst, f->t, h);
        *row = (uint8_t)h; *set = 1;
        s->hold[f->t] |= 1ull << h;
        f->dcset &= (uint8_t)~(1u << k);
    }
    if (f->drum && !((f->dcset >> k) & 1u)) {
        const int c = CLIP_HID0 + *row;
        drum_clip_t *ddc = tr->drum_clips[c];
        if (!ddc) {                               /* the row's drum clip, from the ring (never allocated here) */
            if (!(ddc = dc_ring_take(inst))) return 0;
            __atomic_store_n(&tr->drum_clips[c], ddc, __ATOMIC_RELEASE);
        }
        clip_copy(&tr->clips[c], &tr->clips[fl_src_slot(s, f->t, 0)]);   /* the clip's own settings */
        f->dcset |= (uint8_t)(1u << k);
    }
    return 1;
}

/* The unit's clip in row k able to hold `cap` steps: a melodic clip grown; a
 * drum lane owned (only when a spare lane is ready: never taken on this
 * thread) and grown. 1 = ready, 0 = not yet, -1 = abandoned. */
static int fl_unit_grow(seq8_instance_t *inst, int k, uint32_t cap) {
    song_flat_t *f = &inst->song.fl;
    seq8_track_t *tr = &inst->tracks[f->t];
    const int c = CLIP_HID0 + (k ? f->fx_row : f->dst_row);
    if (!f->drum) {
        clip_t *dst = &tr->clips[c];
        if (cap > SEQ_STEPS && (!dst->ext || dst->cap < cap)) {
            if (inst->cb_refused[f->t][c]) { fl_abandon(inst, SONG_JOB_FULL); return -1; }
            if (!inst->cb_pending[f->t][c]) clip_grow_request(inst, f->t, c, cap);
            return 0;
        }
        return 1;
    }
    drum_clip_t *ddc = tr->drum_clips[c];
    const int l = f->ulane[f->ui];
    if (!dl_owned(ddc, l)) {
        uint32_t have = inst->lane_ring_head - inst->lane_ring_tail;
        for (lane_blk_t *b = inst->lane_free; b && have < 1; b = b->free_next) have++;
        if (have < 1 || !dl_w(inst, ddc, l)) return 0;
    }
    drum_lane_t *dl = ddc->lane_p[l];
    if (cap > SEQ_STEPS && (!dl->clip.ext || dl->clip.cap < cap)) {
        if (dl->cb_refused) { fl_abandon(inst, SONG_JOB_FULL); return -1; }
        if (!dl->cb_pending) (void)lane_grow_request(inst, f->t, c, l, cap);
        return 0;
    }
    return 1;
}

/* The unit's clip in row k: forward from its top, the span long, on the
 * unit's step; its effects the regions' (kept live) or none (written in, or
 * the second row: what the walk wrote). */
static void fl_unit_settings(seq8_instance_t *inst, int k, int walked) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    seq8_track_t *tr = &inst->tracks[f->t];
    const int c = CLIP_HID0 + (k ? f->fx_row : f->dst_row);
    int i0 = 0;
    while (i0 < f->rn - 1 && !fl_usrc(inst, i0)) i0++;   /* the first region with the unit */
    clip_t *dst;
    if (f->drum) {
        drum_lane_t *dl = tr->drum_clips[c]->lane_p[f->ulane[f->ui]];
        const drum_lane_t *sl = fl_dlane(inst, i0);
        dl->midi_note = f->unote[f->ui];
        if (f->wi || walked || !sl) {
            drum_pfx_params_init(&dl->pfx_params);
            if (walked && f->ugt) dl->pfx_params.gate_time = f->ugt;
        } else dl->pfx_params = sl->pfx_params;
        if (f->comb && !f->wi && sl) {            /* a Combine's: quantize and Len are in the notes where they differ */
            clip_pfx_params_t p0;
            fl_upfx(inst, i0, &p0);
            dl->pfx_params.quantize = fl_comb_qo(inst, i0, &p0);
            dl->pfx_params.note_length_mode = 0;
        }
        dst = &dl->clip;
    } else {
        const clip_t *c0 = fl_usrc(inst, i0);
        int16_t pb[3];
        (void)fl_agree(inst, f->t, pb);
        dst = &tr->clips[c];
        if (f->wi || walked) {
            clip_pfx_params_init(&dst->pfx_params);   /* every region's effects are in the notes */
            /* ...but DELAY's Retrig: a note of it drops the echoes still
             * queued from before it, as its first region's did; and a
             * Combine's its SEQ ARP, which takes what still comes from the
             * region before as that region's did (arp_absorbs) */
            dst->pfx_params.delay_retrig = c0->pfx_params.delay_retrig;
            if (f->comb && walked && !f->drum) {
                clip_pfx_params_t p0;
                fl_upfx(inst, i0, &p0);
                dst->pfx_params.seq_arp_style = p0.seq_arp_style;
            }
        }
        else dst->pfx_params = c0->pfx_params;    /* the same on every region: live, as it was */
        if (f->comb && !f->wi) {
            /* a Combine's: its first region's, live; Len written into the
             * notes; the rest of the regions' by its SETTING lanes */
            fl_upfx(inst, i0, &dst->pfx_params);
            fl_comb_shared(inst, &dst->pfx_params);
            dst->pfx_params.quantize = fl_comb_qo(inst, i0, &dst->pfx_params);
            dst->pfx_params.note_length_mode = 0;
            dst->pfx_params.rmx_on = 0;           /* (the remix is in the notes) */
        }
        dst->program = pb[0]; dst->bank_msb = pb[1]; dst->bank_lsb = pb[2];
        clip_copy_cond_fields(dst, c0);
        if (walked && f->dst_set) {               /* a Slicer step's sound, where the notes were first written */
            const clip_t *T = &tr->clips[CLIP_HID0 + f->dst_row];
            const uint32_t n = T->cap < dst->cap ? T->cap : dst->cap;
            memcpy(dst->step_xrev, T->step_xrev, n); memcpy(dst->step_xsemi, T->step_xsemi, n);
            memcpy(dst->step_xstart, T->step_xstart, n); memcpy(dst->step_xlen, T->step_xlen, n);
        }
    }
    dst->ticks_per_step = f->tps_out;
    dst->length = (uint16_t)f->len_out;
    dst->loop_start = 0;
    dst->playback_dir = 0;
    dst->playback_audio_reverse = 0;
    dst->pp_dir_state = +1;
}

/* A drum unit written in plays at the lowest Gate of its regions' lanes
 * (f->ugt; a lane's Gate is also the shortest a hit of it sounds, so the one
 * lane keeps the regions' at that Gate exactly). */
static void fl_drum_ugt(seq8_instance_t *inst) {
    song_flat_t *f = &inst->song.fl;
    clip_pfx_params_t p;
    f->ugt = 0;
    for (int i = 0; i < f->rn; i++)
        if (fl_usrc(inst, i)) { fl_upfx(inst, i, &p); if (p.gate_time >= 1 && (!f->ugt || p.gate_time < f->ugt)) f->ugt = (uint16_t)p.gate_time; }
    if (!f->ugt) f->ugt = 100;
}

/* The next unit begins (f->ui): kept live, or written in, and its step.
 * Past the last: the rows are settled (FL_UDONE). 0 = abandoned. */
static int fl_unit_begin(seq8_instance_t *inst) {
    song_flat_t *f = &inst->song.fl;
    f->wi = 0; f->ord = 0; f->notes = 0; f->cap = 0; f->fcap = 0; f->ugt = 0; f->rec = 0;
    f->ri = 0; f->rin = 0;
    if (f->ui >= f->un) { f->phase = FL_UDONE; return 1; }
    const clip_t *c0 = NULL;
    for (int i = 0; i < f->rn && !c0; i++) c0 = fl_usrc(inst, i);
    f->tps_out = c0 && c0->ticks_per_step ? c0->ticks_per_step : TICKS_PER_STEP;
    f->len_out = (f->span + f->tps_out - 1u) / f->tps_out;
    if (f->comb && !(f->drum ? fl_comb_refuse_drum(inst) : fl_comb_refuse(inst))) {
        /* a Combine keeps the regions' effects LIVE, as any unique region
         * does: its copy ends like any region, the engine carrying on as it
         * was. (Regions that differ in a setting automation cannot carry —
         * a drum lane's effects, SEQ ARP's step pattern, a random mode —
         * are baked instead: below.) */
        {
            fl_pick_tps(inst);
            /* quantize differing along the copy would move a note near its
             * end onto its first step (playback quantizes at the wrap with
             * the value there): then every region's goes in the positions */
            f->qz = 0;
            int seen = 0, q0 = 0;
            for (int i = 0; i < f->rn && !f->qz; i++) {
                if (!fl_usrc(inst, i)) continue;
                clip_pfx_params_t p;
                fl_upfx(inst, i, &p);
                const int q = fl_comb_qo(inst, i, &p);
                if (!seen) { q0 = q; seen = 1; } else if (q != q0) f->qz = 1;
            }
        }
        if (f->len_out > CLIP_CAP_MAX) { fl_abandon(inst, SONG_JOB_FULL); return 0; }
        f->phase = FL_COUNT;
        return 1;
    }
    if (f->comb) inst->song.uq.cbk |= (uint8_t)(1u << f->t);   /* baked: its effects written into the notes */
    f->wi = f->comb || !fl_same(inst) || f->len_out > CLIP_CAP_MAX;
    if (f->wi && !fl_wi_setup(inst)) return 0;
    if (f->drum && f->wi) fl_drum_ugt(inst);     /* the lowest Gate of the regions' lanes of the unit */
    f->phase = FL_COUNT;
    /* echoes or arpeggios: the span as the song plays it, recorded (seq8_record.c) */
    if (f->wi && !f->drum && inst->tracks[f->t].pad_mode != PAD_MODE_SLICER && rec_needed(inst)) {
        f->rec = 1; f->made = 0;
        rec_begin(inst);
        f->phase = FL_FXC;
    }
    return 1;
}

/* ---- the job ------------------------------------------------------------ */

/* Flatten at the head of the queue. 1 = finished (done or abandoned), 0 =
 * more next block. */
static int song_flatten_run(seq8_instance_t *inst, const song_job_t *j) {
    song_t *s = &inst->song;
    song_flat_t *f = &s->fl;
    song_unroll_t *u = &s->ur;
    if (!f->busy) {
        /* a Combine another track's copy already failed: nothing to build */
        if (j->fcomb && s->uq.err) return 1;
        memset(f, 0, sizeof *f);
        f->busy = 1;
        f->t = j->t;
        f->phase = FL_SETUP;
        if (j->fcomb) {
            s->uq.cbk &= (uint8_t)~(1u << j->t);   /* (set again if its unit is baked) */
            f->comb = 1; f->crow = j->row; f->cscr = j->fscr;
            f->ca = j->start; f->cb = j->start + j->len;
        }
    }
    seq8_track_t *tr = &inst->tracks[f->t];
    if (f->phase != FL_SETUP && fl_sig(inst, f->t) != f->sig) {
        /* the regions or their clips changed: from the top, as they are now */
        const song_flat_t keep = *f;
        fl_release_dst(inst);
        memset(f, 0, sizeof *f);
        memset(u, 0, sizeof *u);
        f->busy = 1; f->t = keep.t; f->phase = FL_SETUP;
        f->comb = keep.comb; f->crow = keep.crow; f->cscr = keep.cscr; f->ca = keep.ca; f->cb = keep.cb;
        if (f->comb) s->uq.cbk &= (uint8_t)~(1u << f->t);   /* (baked again only if it still must be) */
    }

    switch (f->phase) {
    case FL_SETUP: {
        if (tr->pad_mode == PAD_MODE_AUDIO) { fl_abandon(inst, SONG_JOB_EMPTY); return 1; }
        if (f->comb) {
            /* the regions inside [ca, cb); one across either edge: the range
             * is not what the Combine was asked for */
            int i0 = -1, n = 0;
            for (int i = 0; i < s->rg_n[f->t]; i++) {
                const song_rg_t *r = &s->rg[f->t][i];
                const uint32_t e = r->start + r->len;
                if (e <= f->ca || r->start >= f->cb) continue;
                if (r->start < f->ca || e > f->cb) { fl_abandon(inst, SONG_JOB_MOVED); return 1; }
                if (i0 < 0) i0 = i;
                n++;
            }
            if (!n) { fl_abandon(inst, SONG_JOB_MOVED); return 1; }
            f->i0 = (uint8_t)i0;
            f->rn = (uint8_t)n;
            f->a0 = f->ca;
            f->span = (f->cb - f->ca) * (uint32_t)TICKS_PER_STEP;   /* gaps in it: silence */
        } else {
        if (!s->rg_n[f->t]) { fl_abandon(inst, SONG_JOB_OK); return 1; }   /* nothing on it */
        for (int i = 0; i < s->rg_n[f->t]; i++)     /* a link came in after it was asked: it has no copy to walk */
            if (SONG_RG_LINKED(&s->rg[f->t][i])) { fl_abandon(inst, SONG_JOB_LINKED); return 1; }
        f->i0 = 0;
        f->rn = s->rg_n[f->t];
        f->a0 = s->rg[f->t][0].start;
        {
            const song_rg_t *last = &s->rg[f->t][f->rn - 1];
            f->span = (last->start + last->len - f->a0) * (uint32_t)TICKS_PER_STEP;
        }
        }
        {
            int16_t pb[3];
            const int g = fl_agree(inst, f->t, pb);
            if (g) { fl_abandon(inst, !f->comb ? SONG_JOB_DIFFERS : g == 1 ? SONG_JOB_PROGRAM : SONG_JOB_COND); return 1; }
        }
        f->drum = tr->pad_mode == PAD_MODE_DRUM;
        f->un = 1;
        if (f->drum) {
            /* a unit per note and lane any region plays it on (the lane a
             * region's note sits on is what playback keys it on: a hit there
             * ends that lane's note; the same note on another lane rings on),
             * written to that lane in the one clip (else the next free one) */
            uint32_t used = 0;
            f->un = 0;
            for (int i = 0; i < f->rn; i++) {
                const drum_clip_t *dc = tr->drum_clips[fl_src_slot(s, f->t, i)];
                for (int l = 0; dc && l < DRUM_LANES; l++) {
                    if (!dl_owned(dc, l)) continue;
                    const uint8_t note = dl_r(dc, l)->midi_note & 0x7F, oc = (uint8_t)l;
                    int seen = 0;
                    for (int k = 0; k < f->un; k++) seen |= f->unote[k] == note && f->uocc[k] == oc;
                    if (seen) continue;
                    if (f->un >= DRUM_LANES) { fl_abandon(inst, f->comb ? SONG_JOB_LANES : SONG_JOB_NOTES); return 1; }   /* more notes than a drum clip has lanes */
                    int ln = l;
                    if ((used >> ln) & 1u) for (ln = 0; ln < DRUM_LANES && ((used >> ln) & 1u); ln++) {}
                    used |= 1u << ln;
                    f->unote[f->un] = note; f->uocc[f->un] = oc; f->ulane[f->un] = (uint8_t)ln; f->un++;
                }
            }
        }
        /* no lane plays anything: Flatten has nothing to make; a Combine's
         * copy is that silence, an empty drum clip (its lanes still join) */
        if (f->drum && !f->un && !f->comb) { fl_abandon(inst, SONG_JOB_EMPTY); return 1; }
        f->sig = fl_sig(inst, f->t);
        f->ui = 0;
        if (!fl_unit_begin(inst)) return 1;
        return 0;
    }
    case FL_COUNT: {
        /* one region per block (each maps its playback cycle) */
        if (f->ri < f->rn) {
            if (!f->rin) {
                if (!fl_region_setup(inst, f->ri, 1)) { f->ri++; return 0; }
                f->rin = 1;
            }
            if (!ur_notes(u, fl_usrc(inst, f->ri), NULL)) return 0;
            f->notes += u->notes;
            if (u->rcross) {                      /* a ratchet live would play past where its region stopped: written in */
                if (!fl_wi_setup(inst)) return 1;
                if (f->drum) fl_drum_ugt(inst);
                f->ri = 0; f->rin = 0; f->notes = 0;
                return 0;
            }
            f->rin = 0;
            f->ri++;
            return 0;
        }
        {   /* a step of storage past the length: a note early for the step after the last */
            const uint32_t need = f->len_out < CLIP_CAP_MAX ? f->len_out + 1u : f->len_out;
            const uint32_t by_len = (need + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
            const uint32_t by_notes = (f->notes + MAX_NOTES_PER_CLIP - 1) / MAX_NOTES_PER_CLIP * SEQ_STEPS;
            f->cap = by_len > by_notes ? by_len : by_notes;
            if (f->cap < SEQ_STEPS) f->cap = SEQ_STEPS;
            if (f->cap > CLIP_CAP_MAX) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }
        }
        f->phase = FL_GROW;
    }
    /* fall through */
    case FL_GROW: {
        /* where the notes go first: the one clip's row, or (written in, or a
         * drum lane written in) the first row, walked into the second */
        const int k = (f->drum || f->comb) && !f->wi ? 1 : 0;   /* (a Combine's: its copy's row) */
        int r = fl_take_row(inst, k);
        if (r <= 0) return r < 0;
        r = fl_unit_grow(inst, k, f->cap);
        if (r <= 0) return r < 0;
        fl_unit_settings(inst, k, 0);
        memset(ur_own, 0, sizeof ur_own);
        f->ri = 0; f->rin = 0;
        f->phase = FL_WRITE;
        return 0;
    }
    case FL_WRITE: {
        clip_t *dst = fl_udst(inst, (f->drum || f->comb) && !f->wi ? f->fx_row : f->dst_row);
        if (f->ri < f->rn) {
            if (!f->rin) {
                if (!fl_region_setup(inst, f->ri, 1)) { f->ri++; return 0; }
                f->rin = 1;
            }
            if (!ur_notes(u, fl_usrc(inst, f->ri), dst)) return 0;
            f->rin = 0;
            f->ri++;
            return 0;
        }
        if (f->ord) {                             /* written in: walked in time order, into the second row */
            f->sorted = 0;
            f->phase = FL_SORT;
            return 0;
        }
        if (tr->pad_mode == PAD_MODE_SLICER && !clip_snd_settle(dst, ur_nsnd)) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }
        clip_build_steps_from_notes(dst);
        inst->note_epoch_t[f->t]++;
        f->ui++;
        if (!fl_unit_begin(inst)) return 1;
        return 0;
    }
    case FL_SORT: {
        if (!fl_sort_step(f, fl_udst(inst, f->dst_row))) return 0;
        f->ri = 0; f->rin = 0; f->made = 0; fl_evlost = 0;
        f->rec = 0;                               /* (no echo, no arpeggio: the walk's copy is exact) */
        f->phase = FL_FXC;
        return 0;
    }
    case FL_FXC: {
        if (f->rec) {                             /* played once, by the recorder; the notes it made */
            if (!rec_run(inst, REC_BUDGET)) return 0;
            if (rec_failed()) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }
            f->made = rec_count();
        } else
        if (!fl_walk(inst, fl_udst(inst, f->dst_row), NULL)) return 0;
        if (fl_evlost) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }   /* more echoes in flight than the walk holds */
        {
            uint32_t need = f->len_out < CLIP_CAP_MAX ? f->len_out + 1u : f->len_out;
            if (f->rec || (f->drum && fl_tend)) { /* (and its tail past the end: song_tail_out) */
                const uint32_t tn = ((f->rec ? rec_tend() : fl_tend) + f->tps_out - 1u) / f->tps_out + 1u;
                if (tn > need) need = tn;
            }
            const uint32_t by_len = (need + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
            const uint32_t by_notes = (f->made + MAX_NOTES_PER_CLIP - 1) / MAX_NOTES_PER_CLIP * SEQ_STEPS;
            f->fcap = by_len > by_notes ? by_len : by_notes;
            if (f->fcap < SEQ_STEPS) f->fcap = SEQ_STEPS;
            if (f->fcap > CLIP_CAP_MAX) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }
        }
        f->phase = FL_FXROW;
    }
    /* fall through */
    case FL_FXROW: {
        int r = fl_take_row(inst, 1);
        if (r <= 0) return r < 0;
        r = fl_unit_grow(inst, 1, f->fcap);
        if (r <= 0) return r < 0;
        fl_unit_settings(inst, 1, 1);
        f->ri = 0; f->rin = 0; f->made = 0;
        f->phase = FL_FXW;
        return 0;
    }
    case FL_FXW: {
        clip_t *D = fl_udst(inst, f->fx_row);
        if (f->rec) {
            if (!rec_write(D)) return 0;
        } else
        if (!fl_walk(inst, fl_udst(inst, f->dst_row), D)) return 0;
        /* a Slicer note sounding otherwise than its written step: its own sound */
        if (tr->pad_mode == PAD_MODE_SLICER && !f->rec && !clip_snd_settle(D, fl_nsnd)) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }
        clip_build_steps_from_notes(D);
        inst->note_epoch_t[f->t]++;
        if (!f->drum) {                           /* the row written first goes; this one is the region's */
            if (f->dst_set) { s->hold[f->t] &= ~(1ull << f->dst_row); song_row_release(inst, f->t, f->dst_row); }
            f->dst_row = f->fx_row; f->dst_set = 1; f->fx_set = 0;
            f->dcset = 0;
        }
        f->ui++;
        if (!fl_unit_begin(inst)) return 1;
        return 0;
    }
    case FL_UDONE: {
        if (f->drum || (f->comb && !fl_comb_baked(inst))) {   /* (a baked Combine's copy is in its row already: FL_FXW) */
            /* every lane is in the second row; the first (lanes written in
             * went through it) goes */
            const int r = fl_take_row(inst, 1);
            if (r <= 0) return r < 0;
            if (f->dst_set) { s->hold[f->t] &= ~(1ull << f->dst_row); song_row_release(inst, f->t, f->dst_row); }
            f->dst_row = f->fx_row; f->dst_set = 1; f->fx_set = 0;
        }
        fl_lanes_begin(inst);
        return !f->busy;                          /* (abandoned: no room for a setting lane) */
    }
    case FL_LANES: {
        const int dc = CLIP_HID0 + f->dst_row;
        while (f->ti < f->tn) {
            if (f->lph == FLL_COUNT) {
                if (!f->ri && !f->rin && !f->need) fl_scale_pick(inst);
                if (!fl_lane_pass(inst, NULL)) return 0;
                if (f->need > PA_POINTS_MAX) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }
                f->lph = FLL_GROW;
            }
            pa_lock(inst); pa_write_begin(inst);
            pa_entry_t *d = pa_get(inst, f->t, dc, f->tgt[f->ti]);
            pa_write_end(inst); pa_unlock(inst);
            if (!d) { fl_abandon(inst, SONG_JOB_FULL); return 1; }
            const int di = (int)(d - inst->pa_entries);
            if (f->lph == FLL_GROW) {
                if (d->pcap < f->need) {
                    if (inst->pg_refused[di]) { fl_abandon(inst, SONG_JOB_FULL); return 1; }
                    if (inst->pg_want[di] < f->need) inst->pg_want[di] = f->need;
                    return 0;
                }
                inst->pg_want[di] = f->need;      /* empty while it is written: not a zombie */
                pa_lock(inst); pa_write_begin(inst);
                d->count = 0;
                pa_write_end(inst); pa_unlock(inst);
                f->ri = 0; f->rin = 0; f->have = 0; f->pend = 0; f->need = 0; f->hph = 0;
                f->lph = FLL_WRITE;
            }
            pa_lock(inst); pa_write_begin(inst);
            const int done = fl_lane_pass(inst, d);
            if (done) {
                d->count = (uint16_t)(f->need < d->pcap ? f->need : d->pcap);
                d->loop_off = 0;
                d->loop_len = f->len_out * f->tps_out;   /* its own window, the clip: it never comes round */
                d->resolution = 0;
                d->step_ticks = 0;
                /* Reset: after its last point the last value holds (the region never
                 * comes round, and a Carry lane would glide toward its first point) */
                d->flags = (uint8_t)(d->flags | PA_FLAG_ACTIVE | PA_FLAG_WRAP_RESET);
                d->scale_off = f->ksc ? f->sco : 0;    /* the regions' one Scale, kept; else each in the values */
                d->scale_ctr1 = f->ksc ? f->sctr : 0;
                d->rest1 = 0;
                if (f->comb && ((f->sset >> f->ti) & 1u)) {
                    /* a SETTING lane: given back as the copy's own setting */
                    const int k = f->sidx[f->ti];
                    const pa_seq_def_t *sd = &pa_seq_defs[k];
                    const clip_t *cc = &tr->clips[dc];
                    const int v = fl_set_val(&cc->pfx_params, k);
                    d->rest1 = (uint16_t)(((int64_t)(v - sd->min) * PA_VAL_MAX * 2 + (sd->max - sd->min)) / (2 * (sd->max - sd->min)) + 1);
                } else if (f->comb) {
                    /* a Combine's: given back past its span (no resting value
                     * recorded) as the region that ended it gave back — or,
                     * that region without the lane, its last value: nothing */
                    int i = f->rn - 1;
                    while (i > 0 && !fl_launches(inst, i)) i--;
                    const pa_entry_t *le = fl_entry(inst, i, f->tgt[f->ti]);
                    uint16_t gv;
                    if (le && fl_give_back(inst, le, &gv)) d->rest1 = (uint16_t)(gv + 1);
                    else if (!le && f->have) d->rest1 = (uint16_t)(f->lastv + 1);
                }
                d->last_sent_valid = 0;
                inst->pg_want[di] = 0;
            }
            pa_write_end(inst); pa_unlock(inst);
            if (!done) return 0;
            pa_mark_dirty(inst);
            f->ti++;
            f->lph = FLL_COUNT;
            f->ri = 0; f->rin = 0; f->have = 0; f->pend = 0; f->need = 0; f->hph = 0;
        }
        /* the pressure lanes any region has, by pitch */
        f->an = 0;
        for (int i = 0; i < f->rn; i++) {
            const at_auto_t *a = at_r(tr, fl_src_slot(s, f->t, i));
            for (int l = 0; l < AT_MAX_LANES; l++) {
                if (a->pitch[l] == AT_LANE_FREE || !a->count[l]) continue;
                int dup = 0;
                for (int q = 0; q < f->an; q++) dup |= f->apitch[q] == a->pitch[l];
                if (!dup && f->an < AT_MAX_LANES) f->apitch[f->an++] = a->pitch[l];
            }
        }
        if (f->comb && fl_rg(s, 0)->start > f->a0) {   /* (as the cc lanes: the region before's, held) */
            const int p = fl_prev_launch(inst);
            const at_auto_t *a = p ? at_r(tr, fl_src_slot(s, f->t, p)) : NULL;
            for (int l = 0; a && l < AT_MAX_LANES; l++) {
                if (a->pitch[l] == AT_LANE_FREE || !a->count[l]) continue;
                int dup = 0;
                for (int q = 0; q < f->an; q++) dup |= f->apitch[q] == a->pitch[l];
                if (!dup && f->an < AT_MAX_LANES) f->apitch[f->an++] = a->pitch[l];
            }
        }
        f->al = 0; f->lph = FLL_COUNT;
        f->ri = 0; f->rin = 0; f->have = 0; f->need = 0; f->hph = 0; f->alc = 0xFF;
        f->phase = FL_AT;
        return 0;
    }
    case FL_AT: {
        const int dc = CLIP_HID0 + f->dst_row;
        if (f->an) {
            at_auto_t *da = (at_auto_t *)at_r(tr, dc);
            if (da == g_at_empty) {               /* a pressure block from the pool (the SPI thread never allocates) */
                if (!(da = at_w_pool(inst, tr, dc))) return 0;
                for (int l = 0; l < AT_MAX_LANES; l++) { da->pitch[l] = AT_LANE_FREE; da->count[l] = 0; }
                da->loop_len = 0;
            }
            while (f->al < f->an) {
                if (f->lph == FLL_COUNT) {
                    if (!fl_at_pass(inst, NULL)) return 0;
                    if (f->need > AT_MAX_POINTS) { fl_abandon(inst, SONG_JOB_NOTES); return 1; }
                    __atomic_store_n(&da->count[f->al], 0, __ATOMIC_RELEASE);
                    da->pitch[f->al] = f->apitch[f->al];
                    f->ri = 0; f->rin = 0; f->have = 0; f->need = 0; f->hph = 0; f->alc = 0xFF;
                    f->lph = FLL_WRITE;
                }
                if (!fl_at_pass(inst, da)) return 0;
                __atomic_store_n(&da->count[f->al], (uint16_t)f->need, __ATOMIC_RELEASE);
                f->al++;
                f->lph = FLL_COUNT;
                f->ri = 0; f->rin = 0; f->have = 0; f->need = 0; f->hph = 0; f->alc = 0xFF;
            }
        }
        f->phase = FL_SWAP;
    }
    /* fall through */
    case FL_SWAP: {
        const uint8_t t = f->t;
        if (f->comb) {
            /* the copy is built and stays held: the Combine's swap puts it in */
            song_uq_got(s, t, SONG_UQR_MAIN, 0, 1);
            inst->note_epoch_t[t]++;
            memset(f, 0, sizeof *f);
            memset(u, 0, sizeof *u);
            return 1;
        }
        /* the transport started while the clip was built (a clock or a start
         * from outside): nothing changes under it — the Flatten is refused
         * (only with the transport stopped, Josh, 2026-11-30, as Combine) */
        if (inst->playing || s->run == SONG_RUNNING) { fl_abandon(inst, SONG_JOB_PLAYING); return 1; }
        uint64_t old = 0;
        int focused = 0;                          /* (the track has one of the old rows on: the one region takes its place) */
        for (int i = 0; i < s->rg_n[t]; i++) {
            if (SONG_RG_LINKED(&s->rg[t][i])) continue;   /* (never here: FL_SETUP refused it, a change restarts) */
            old |= 1ull << s->rg[t][i].row;
            if (tr->active_clip == CLIP_HID0 + s->rg[t][i].row) focused = 1;
        }
        song_rg_t r;
        memset(&r, 0, sizeof r);
        r.start = f->a0;
        r.len = f->span / (uint32_t)TICKS_PER_STEP;
        r.off = 0; r.row = f->dst_row; r.loop = 0;
        s->rg[t][0] = r;
        s->rg_n[t] = 1;
        s->hold[t] &= ~(1ull << f->dst_row);
        if (focused) song_focus(inst, t, 0);
        for (int h = 0; h < SONG_ROWS; h++) if ((old >> h) & 1u) song_row_release(inst, t, h);
        fl_answer(s, SONG_JOB_OK);
        memset(f, 0, sizeof *f);
        memset(u, 0, sizeof *u);
        song_changed(inst);
        return 1;
    }
    }
    return 1;
}
