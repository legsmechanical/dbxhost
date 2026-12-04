/* seq8_song.h — the Song mode store's types. A header for the same reason as
 * seq8_param_auto.h: the instance struct embeds the store, while the functions
 * (seq8_song.c) need the instance type.
 *
 * THE MODEL (v2): a song is one timeline per track, made of REGIONS — Live's
 * Arrangement. A region is a clip the song owns (a hidden row of its track),
 * placed at a start step for a length, starting `off` steps into its content,
 * looping or playing once. Session clips are only sources: placing one copies
 * it, and after that the two never meet again. Every position here is in
 * master steps (16 to a bar) from the song's start. */
#ifndef SEQ8_SONG_H
#define SEQ8_SONG_H

#include <stdint.h>

#define SONG_TRACKS         8
#define SONG_SCENES         16
#define SONG_ROWS           64     /* hidden rows: regions per track */
#define SONG_MAX_BARS       999
#define SONG_MAX_STEPS      (SONG_MAX_BARS * 16u)
#define SONG_MS_MAX         512    /* recorded mute / solo events */
#define SONG_PA_LANES       16     /* song lanes: automation of targets no track owns */
#define SONG_PA_POINTS      512    /* points per song lane */
#define SONG_PA_TICK        12     /* a song lane point's unit, in master ticks (half a step) */
#define SONG_JOBS           128    /* region copies waiting for the audio thread (power of 2 under 256: u8 indices) */
#define SONG_RG_NONE        0xFF
#define AU_PARTS            16     /* (= seq8_audio.h's: song_t holds a Combine's parts before the audio header) */
#define SONG_RG_GAP         0xFE   /* song_t.cur_row: between a composite's parts (silence) */

/* A track's region. Two kinds, told apart by `lnk`:
 *   a COPY (lnk 0): plays its own hidden row, CLIP_HID0 + row, which the job
 *     queue fills; the v2 region.
 *   a LINK (lnk = Session slot + 1): plays that Session clip itself, looping
 *     to fill the region, its phase counted from start - off. No row (row is
 *     SONG_RG_NONE), no copy, no job; never play-once.
 * Both encodings keep 0 meaning "none", so a zeroed region is a copy that
 * belongs to no song-wide region. */
typedef struct {
    uint32_t start;                /* step the region starts on */
    uint32_t len;                  /* steps it lasts, >= 1 */
    uint32_t off;                  /* steps into its content it starts at */
    uint8_t  row;                  /* a copy's hidden row, 0..SONG_ROWS-1; SONG_RG_NONE for a link */
    uint8_t  loop;                 /* 1: content repeats to the end; 0: plays once */
    uint8_t  lnk;                  /* a link: Session slot + 1; 0: a copy (hidden row) */
    uint8_t  id;                   /* the song-wide region it belongs to (song_sr_t.id); 0: none */
    /* A COMBINED copy's edges (song_comb_apply), where a linked region's
     * Session clip carried straight on across the span's edge before it was
     * combined (song_edge_cont): the copy goes on from that clip, and that
     * clip from the copy, with no launch between them, as they did. */
    uint8_t  cin;                  /* the Session slot + 1 played into its start; 0 none */
    uint8_t  cout;                 /* the Session slot + 1 played on from its end; 0 none */
    uint32_t cq;                   /* cin: where in that clip the span began (steps) */
    uint32_t ca, cb;               /* where in the copy the span began and ended (steps; `off` counts the same way) */
    uint32_t ce, c0;               /* cout: the chain's steps into that clip at the span's end, and at its launch */
    uint8_t  cat;                  /* the Session slot + 1 the span's last launch put on: its pad pressure
                                    * is held into that clip launched again after (at_auto_release); 0 none */
    uint8_t  bk;                   /* a combined copy BAKED: its regions differed in a setting automation cannot
                                    * carry, so their play effects are written into its notes (song_edge_go_on
                                    * hands its edges over, as at any written-in copy's) */
} song_rg_t;

#define SONG_RG_LINKED(r)   ((r)->lnk != 0)
#define SONG_RG_SLOT(r)     ((int)(r)->lnk - 1)

/* A SONG-WIDE region (the simplified song model): a span of the timeline that
 * covers every track, holding at most one region per track. The song-wide
 * table sits above the per-track store: each track's part of a song-wide
 * region is an entry of rg[t] carrying its id, and that entry is what plays.
 * song_sr_reconcile keeps the two true: an entry that no longer matches its
 * song-wide region (a per-track edit moved, trimmed or split it) leaves it
 * (id 0) and plays on as a free per-track region; a song-wide region left
 * with no entry goes. Song-wide regions never overlap; gaps are silent. */
#define SONG_SR_MAX         128    /* song-wide regions (ids 1..255 never run out) */
#define SONG_SR_UNIQUE      1u     /* its entries are copies (hidden rows), not links */
#define SONG_SR_BAKED       2u     /* a unique region with its play effects written in */
#define SONG_SR_KEEP        4u     /* made empty (song_new): stays with no track in it, until deleted */
typedef struct {
    uint32_t start;                /* in master steps (16 to a bar): edges may land on any step */
    uint32_t len;                  /* fixed once made: clip-length edits never move it */
    uint8_t  id;                   /* stable, 1..255, unique in the table */
    uint8_t  flags;                /* SONG_SR_* */
    uint8_t  tracks;               /* derived: tracks with an entry in it (bit t) */
    uint8_t  color;                /* its step color, a pad palette index; 0: the default for
                                    * its kind (the screen's choice). Carried by every copy of
                                    * the struct: split halves, pastes, insert halves */
    uint8_t  lnk[SONG_TRACKS];     /* derived: each track's linked slot + 1, 0 none */
} song_sr_t;

/* One recorded mute or solo change. bits = track << 2 | kind << 1 | value;
 * kind 0 mute, 1 solo. */
typedef struct {
    uint32_t step;
    uint8_t  bits;
    uint8_t  pad[3];
} song_ms_ev_t;

/* One point of a song lane. */
typedef struct {
    uint32_t tick;                 /* in SONG_PA_TICK units from the song's start */
    uint16_t val;                  /* 0..PA_VAL_MAX */
    uint16_t pad;
} song_pa_pt_t;

typedef struct {
    uint8_t      used;
    uint8_t      last_valid;       /* runtime: last_sent is what the target holds */
    uint16_t     target;           /* a pa_targets index */
    uint16_t     count;            /* points, sorted by tick */
    uint16_t     last_sent;
    song_pa_pt_t pts[SONG_PA_POINTS];
} song_pa_lane_t;

/* Work the audio thread does one per block, so no single parameter call copies
 * more than one clip:
 *   SONG_JOB_PLACE  a clip of track t (slot src) into a new region at start
 *                   for len steps, from off, looping or not
 *   SONG_JOB_FILL   the content of slot src into row `start` of track t: the
 *                   right half of a split, already in the store, gets its copy
 *   SONG_JOB_DONE   nothing left to do (a fill whose rows were let go) */
enum { SONG_JOB_PLACE = 0, SONG_JOB_FILL = 1, SONG_JOB_DONE = 2,
       SONG_JOB_UNROLL = 3,               /* a looping region written out (seq8_unroll.c; its state is song_t.ur) */
       SONG_JOB_PRINT = 4,                /* a placed region's Iter and direction printed (seq8_unroll.c) */
       SONG_JOB_FLATTEN = 5,              /* a track's regions made one (seq8_flatten.c; its state is song_t.fl) */
       SONG_JOB_UQB = 6,                  /* a unique copy built into a held row: no region changes (song_t.uq) */
       SONG_JOB_UQS = 7 };                /* the unique edit those copies were for, applied at once (song_t.uq) */
typedef struct {
    uint8_t  t, src, loop, kind;   /* src: the clip slot copied */
    uint32_t start, len, off;
    uint8_t  row, row_set;         /* PLACE: the row it took, kept while a copy waits for memory */
    uint32_t cost;                 /* bytes of the song's budget promised to its copy (song_t.promised) */
    uint8_t  orig;                 /* src was a row still waiting for its own copy (a split's right half):
                                    * src reads what that copy reads until it is made, then this again */
    uint8_t  quiet;                /* part of a unique edit: its end is not an answer (the edit answers once) */
    uint8_t  eloop;                /* UQB copying (loop 1): the loop the copy's entry plays with */
    uint8_t  role;                 /* UQB: the copy's part in the edit (SONG_UQR_*) */
    uint8_t  copied;               /* UQB copying: made, its sample (an Audio clip) still loading */
    uint32_t foff;                 /* UQB from a Session slot: the steps into it its region was entered
                                    * at (an Audio copy's Free time counts from there: song_au_origin) */
    uint8_t  fcomb;                /* FLATTEN for a Combine: the span start..start+len written, with every
                                    * effect, into row `row` (built through row `fscr`), and held for the
                                    * Combine's swap: no region changes */
    uint8_t  fscr;
    uint8_t  fit;                  /* UQB copying an empty clip for the region clip editor: the copy
                                    * takes the region's length (song_fit_empty) */
    uint8_t  blank;                /* UQB: no copy, a fresh empty clip in the row (song_blank) */
} song_job_t;

/* The Unroll or print at the head of the queue (seq8_unroll.c): the region it
 * was asked for, the row it builds into, and where each phase has got to.
 * Set up from its job when that job reaches the head. Runtime only. */
typedef struct {
    uint8_t  busy, phase, t, src_row, dst_row, dst_set, dir, aud, lphase, lprev, q, al, at_def, at_v;
    uint8_t  mode, rloop, cut;           /* 0 Unroll, 1 print; the region's loop as set up; print: pattern cut short */
    uint8_t  qo;                         /* the written clip's quantize: the clip's, or 0 when it is written into the positions */
    uint8_t  lpend;                      /* a fast lane's value due on the next slice's first tick (it read there) */
    /* a drum region: every owned lane in turn, each on its own length,
     * direction, step size and Iter, all from the one offset */
    uint8_t  drum, lane, dinit;
    uint32_t tpsx, Rr;                   /* the largest lane step (the offset's grid); the region's R (Unroll, play once) */
    uint32_t dws, dwl;                   /* the drum window the clip's master-clock automation and pressure read */
    uint32_t lP[32];                     /* a looping print: each lane's pattern, in ticks */
    uint32_t pos0, offn, kp;
    uint32_t Rx;                         /* Combine, written in: where a ratchet's hits stop (0: the region's end) */
    uint8_t  rneg;                       /* ...and a note before the region plays its hits inside it (carried on into) */
    uint8_t  rmx;                        /* ...a Slicer clip with REMIX on: its remixed notes (ur_rmx_n) */
    uint8_t  fin;                        /* a Combine's region on a finer step than its own: its ratchets carried as Make unique carries them (ur_rx) */
    uint32_t dsig;                       /* a drum clip's lanes as measured (owned, counts, windows): a change mid-job is noticed */                 /* content time the written clip starts at; the region's offset after (steps) */
    uint32_t passes, approx;             /* print: playback cycles in the pattern; notes placed nearest, not exact */
    int8_t   lpp;
    uint16_t tps, L, ls, tps_out, li, lstep, ltis;
    uint16_t src_len, src_ls, src_tps, src_nc;      /* the source as measured: a change abandons */
    uint32_t llast_x, llast_lt;          /* the last tick written, the lane tick read on the walk's last tick */
    uint32_t pre;                        /* ticks written before the region's start: the written grid on the source's */
    uint32_t start, len, off;             /* the region as asked: a change abandons the Unroll */
    uint32_t cyc, el0, R, k0, kN, k;      /* ticks of a playback cycle, offset, region; passes */
    uint32_t len_out, cap, notes, cyc_decr;
    uint32_t W, lneed, lx, lcyc, llast_ct, lprev_end, lpts;   /* the lane being written */
    /* Flatten walks each region with this engine into one clip: where the
     * region's tick 0 lands in it, the points already written before this
     * region's (a lane joined over the regions), the source lane whose Scale
     * is written into the values, and the value last written (0 elsewhere) */
    uint32_t xo, lbase, lxw;              /* (lxw: the region tick of the last point written) */
    const void *lsc;
    uint16_t lval, lraw;                  /* (lraw at lrx: the last raw value, for a Scale's corners) */
    uint32_t lrx;
    uint8_t  lstp, lrok;
    uint8_t  wi;                          /* Flatten writing the region's effects in: each note through fl_wi_note */
    uint8_t  flc, rcross;                 /* Flatten counting with effects live: a ratchet's hits past the region's end */
    /* the source clip (a hidden row, or a linked region's Session slot), and
     * a unique edit's copy: built into row urow, held, and left there for the
     * edit's own swap (no region is read or changed) */
    uint8_t  sc, uq, urow, urole;
    uint32_t foff;                  /* (a unique edit's Audio copy: song_job_t's) */
    /* written at a finer step: Len (a multiple of the step) given as the
     * mode that is as long there, or (none is) each note's length written in */
    uint8_t  lenm;
    uint16_t lenb;
} song_unroll_t;

/* Flatten (seq8_flatten.c): one track's regions written into one fresh row,
 * then swapped in as one region. Set up from its job at the head of the
 * queue; each region is walked with song_t.ur. Runtime only. */
#define FL_TARGETS 64                       /* = PA_MAX_TARGETS (checked in seq8_flatten.c) */
typedef struct {
    uint8_t  busy, phase, t, dst_row, dst_set, wi;   /* wi: effects written in (the regions differ) */
    uint8_t  ri, rn, rin;                   /* the region being walked; regions; its walk under way */
    uint8_t  ti, tn, lph, have, pend;       /* lanes: the target, targets, phase; points written; a rest due */
    uint8_t  al, an;                        /* pressure: the merged lane, lanes */
    uint8_t  restarts;
    uint8_t  ksc;                           /* the joined lane keeps the regions' one Scale (raw values) */
    int8_t   sco;
    uint16_t sctr;
    uint16_t tps_out, pendv, lastv;
    uint16_t tgt[FL_TARGETS];
    uint8_t  apitch[12];                    /* pressure lanes by pitch (AT_MAX_LANES) */
    uint32_t a0, span, len_out, cap, notes, sig, need, lastx;
    /* effects written in, in time order (echoes, arpeggios): the notes are
     * written first into the row above, sorted, then each region's walked in
     * order into a second row (fx_row), which becomes the region's */
    uint8_t  ord, fx_row, fx_set, sorted;
    /* what is walked: a melodic track's clips, one unit; a drum track's lanes,
     * one unit per note and lane any region plays it on, written to lane
     * ulane of the one clip */
    uint8_t  drum, un, ui, dcset;
    uint16_t ugt;                           /* a drum lane written in: the lowest Gate of its regions' lanes (its own) */
    /* (dcset: bit 0 the first row's drum clip ready, bit 1 the second's) */
    uint8_t  unote[32], ulane[32], uocc[32];   /* (uocc: the lane its regions play the note on: playback keys a drum note on its lane) */
    uint32_t hn, hi, he;                    /* the sort: notes, build index, end */
    uint32_t p2, tk, rend, made, fcap;      /* the walk: the next note, the tick, the region's end; notes made; their row's size */
    /* the RANGE form (a Combine's copy): only the track's regions inside
     * steps [ca, cb) — regions i0 .. i0 + rn - 1 — written over that whole
     * span (a0 = ca, gaps silent), every effect written in, into the rows
     * the Combine holds (crow the copy's, cscr the one walked through);
     * left there for the Combine's swap. Whole-track Flatten: comb 0, i0 0 */
    uint8_t  comb, i0, crow, cscr;
    uint32_t ca, cb;
    /* a Combine's joined lane, as its span starts: what the target holds,
     * played up to there (the track's last region before the span, walked
     * for its lane's last value: hph 1 walking region hp, 2 done) */
    uint8_t  hph, hq;
    int8_t   hp;
    uint8_t  alc;                          /* pressure: the clip the last launch put on (0xFF none) */
    uint8_t  rec;                          /* the unit's effects played by the recorder (seq8_record.c) */
    /* a Combine's SETTING lanes: a play-effects setting its regions play
     * differently, written as automation (each region's value from its
     * start): bit k of sset for f->tgt[k]; sidx[k] its pa_seq_defs index */
    uint64_t sset;
    uint8_t  qz;                           /* ...its regions' live quantize differ: every one's in the positions, the copy's 0 */
    int8_t   spv;                          /* ...the region before the span whose clip set the effects up to the track's first region in it (walk index < 0), or 0 */
    uint8_t  sidx[FL_TARGETS];
} song_flat_t;

/* A unique edit (seq8_song.c, "unique regions"): Make unique, Split, a
 * paste that copies a unique region, a clip assigned into a unique region.
 * Its copies are built first, one job per track, into rows held for it, while
 * the song plays on as it was; then one job applies the whole edit at once
 * (song_uq_swap) — or, when any copy failed or the region changed meanwhile,
 * lets every row go and changes nothing. One at a time. Runtime only. */
enum { SONG_UQ_NONE = 0, SONG_UQ_MAKE, SONG_UQ_SPLIT, SONG_UQ_ASSIGN, SONG_UQ_PASTE,
       SONG_UQ_EDIT,               /* an insert, a remove, a clear or a paste cutting into a unique region */
       SONG_UQ_COMBINE };          /* every region in [start, start + len) made one unique region, baked */
/* the edit a SONG_UQ_EDIT (or PASTE) runs once the region it cuts is in parts */
enum { SONG_UQE_NONE = 0, SONG_UQE_CLR, SONG_UQE_INS, SONG_UQE_RM, SONG_UQE_PASTE };
/* What a copy is for: the edit's copy (a split's second half), a split's
 * first half rewritten to its own span, or a stage the next copy reads (a
 * linked region written out whole, before its second half is taken from it). */
enum { SONG_UQR_MAIN = 0, SONG_UQR_FIRST = 1, SONG_UQR_STAGE = 2,
       SONG_UQR_SECOND = 3 };      /* the part after the cut of a region an edit cuts into */
#define SONG_UQ_MAX         62     /* unique regions, and hidden row indices in use: each unique region takes
                                    * one; two of the 64 stay free so a Combine (its copy and the row it is
                                    * walked through) can always run when the song is full (song_uq_full) */
typedef struct {
    uint8_t  op, err, id;
    uint8_t  want;                     /* tracks the edit builds for */
    uint8_t  mode, cut;                /* paste: 0 overwrite, 1 extend; the source goes */
    uint8_t  need[SONG_TRACKS], done[SONG_TRACKS];   /* copies per track: asked, built */
    uint8_t  row[SONG_TRACKS];         /* each track's copy's row (one index, but for an assign over a copy) */
    uint8_t  row1[SONG_TRACKS];        /* a split's first half rewritten: its row (SONG_RG_NONE: kept as it is) */
    uint8_t  stage[SONG_TRACKS];       /* a stage's row, let go at the swap (SONG_RG_NONE: none) */
    uint8_t  lnk[SONG_TRACKS];         /* the entry each copy came from, as it was: link slot + 1, or 0 */
    uint8_t  srow[SONG_TRACKS];        /*   ...its row (a copy) */
    uint8_t  loop[SONG_TRACKS], loop1[SONG_TRACKS];  /* each built copy's entry: its loop */
    uint32_t off[SONG_TRACKS], off1[SONG_TRACKS];    /*   ...and offset */
    uint32_t start, len, at;           /* the region as asked; split: the cut; paste: the destination */
    /* an edit cutting into a unique region X over [xa, xb) (xa == xb: an
     * insert): X's parts are written to their own spans first (the part
     * before xa as FIRST, the part from xb as SECOND), then the edit runs */
    uint8_t  xid, ekind;
    uint32_t xstart, xlen, xa, xb;
    uint8_t  xsrow[SONG_TRACKS];       /* X's rows as they were */
    uint8_t  row2[SONG_TRACKS], loop2[SONG_TRACKS];
    uint32_t off2[SONG_TRACKS];
    /* a Combine: the regions in [start, start + len) as they were (song_comb_sig),
     * and the color the one region takes (the held anchor's) */
    uint32_t csig;
    uint8_t  ccolor;
    uint8_t  cbk;                      /* ...the tracks whose copy was baked (song_rg_t.bk) */
} song_uq_t;

/* UNDO: one step, as everywhere in dAVEBOx. A song screen edit keeps the
 * region table as it was before it; Undo puts that table back and keeps the
 * one it replaced for Redo. Rows a kept table names are not freed while it is
 * kept (song_t.ukeep), so a deleted unique region comes back with its notes. */
enum { SONG_UD_UNDO = 0, SONG_UD_REDO, SONG_UD_STAGE };
typedef struct {
    song_rg_t rg[SONG_TRACKS][SONG_ROWS];
    uint8_t   rg_n[SONG_TRACKS];
    song_sr_t sr[SONG_SR_MAX];
    uint8_t   sr_n;
    uint8_t   ok;                          /* holds a step */
    uint8_t   build;                       /* made by Combine or Make unique: its Undo and Redo
                                            * rebuild regions' content, so neither runs while the
                                            * transport does (Josh, 2026-12-04) */
    uint32_t  check;                       /* the song's table must hash to this for the step to apply */
} song_ud_t;

typedef struct {
    /* saved */
    song_rg_t      rg[SONG_TRACKS][SONG_ROWS];   /* per track, sorted by start, never overlapping */
    uint8_t        rg_n[SONG_TRACKS];
    uint16_t       scene_bars[SONG_SCENES];       /* a scene's length when placed; 0 = its longest clip */
    song_sr_t      sr[SONG_SR_MAX];               /* song-wide regions, sorted by start, never overlapping */
    uint8_t        sr_n;
    uint8_t        sr_fresh;                      /* runtime: id of the region song_link just made; it grows
                                                   * to its longest clip until any other song edit */
    uint8_t        loop_set, loop_on;
    uint32_t       loop_a, loop_b;                /* steps, b exclusive */
    uint16_t       ms_n;                          /* events, sorted by step */
    uint8_t        ms_base_mute, ms_base_solo;    /* the state before the first event */
    song_ms_ev_t   ms[SONG_MS_MAX];
    song_pa_lane_t pa[SONG_PA_LANES];             /* song lanes */
    /* runtime */
    uint32_t       rev;                           /* bumped by every change the UI mirrors */
    /* runtime playback: never saved, all zero with no song running */
    uint8_t        run;                           /* SONG_OFF / SONG_RUNNING */
    uint8_t        enter;                         /* place every track on the next master step */
    uint8_t        off;                           /* tracks a hand took off the song (bit t) */
    uint8_t        back;                          /* back to the song on the next master step */
    uint8_t        jump_on;                       /* a jump waits for the launch grid (song_jump) */
    /* A Session cut on its own track moved links (song_lnk_move): which, so
     * the clip Undo of that cut moves them back and its Redo again. 1: the
     * cut is the undo step; 2: undone (Redo's). Every new undo step clears it,
     * and lmv_mask with it: only the tracks THIS step's cuts moved are moved
     * back (a record left from an older cut on another track is not). */
    uint8_t        lmv_on;
    uint8_t        lmv_mask;                      /* tracks whose record is this step's (bit t) */
    uint8_t        lmv_from[SONG_TRACKS], lmv_to[SONG_TRACKS];
    uint8_t        lmv_ids[SONG_TRACKS][32];      /* region ids moved, a bit each */
    uint32_t       jump_to;                       /* ...to this step */
    uint32_t       from;                          /* where song_play starts */
    uint32_t       origin;                        /* global_tick of step 0, modulo 2^32 (step 0 may
                                                   * lie before the clock's own 0: song_play from a
                                                   * later step) */
    uint32_t       last_gt;                       /* global_tick at the last song_tick: the clock
                                                   * going back re-places every track */
    uint8_t        cur[SONG_TRACKS];              /* region index playing, SONG_RG_NONE */
    uint8_t        cur_row[SONG_TRACKS];          /* ...its row (a copy) or slot + 1 (cur_lnk, a link) */
    uint8_t        cur_lnk[SONG_TRACKS];          /*    and start: an edit elsewhere keeps it */
    uint32_t       cur_start[SONG_TRACKS];        /*    playing without a relaunch (song_recur) */
    uint8_t        lnk_on;                        /* tracks the song put on a linked Session clip (bit t):
                                                   * song_release_tracks takes them back to prev_clip */
    uint32_t       prev_pos;                      /* the step the last song_tick played (loop crossing) */
    uint32_t       stop_at[SONG_TRACKS];          /* a play-once region's content ends on this master
                                                   * tick (stop_mask bit t): stopped on the tick, not
                                                   * at the next step, so it never wraps */
    uint8_t        stop_mask;
    uint8_t        replace;                       /* tracks an edit took off the region they were playing
                                                   * (bit t): placed again on the next step, even into a
                                                   * gap, where cur alone (NONE = NONE) would see nothing
                                                   * to do and leave the clip sounding */
    uint8_t        prev_clip[SONG_TRACKS];        /* each track's Session clip before the song took it */
    uint8_t        done;                          /* a play-once region ran out (bit t) */
    /* the region clip editor (Edit region clips): while it is open, the song
     * loops its region in place of the song loop (aud, never saved), and the
     * track it edits sits on that region's clip whenever the song lets go */
    uint8_t        aud;                           /* 1: loop [aud_a, aud_b) instead of the song loop */
    uint32_t       aud_a, aud_b;
    uint8_t        ed_t, ed_id;                   /* the track and region (sr id) open; ed_id 0 = none */
    uint8_t        ed_mask;                       /* tracks the editor moved (bit t): handed back to
                                                   * prev_clip, the Session clip each was on, when it closes */
    /* the song's own take (song_take): a combined Audio region played into
     * one file. The song loops its span in place of aud, which comes back at
     * the stop (tk_aud..); runtime only */
    uint8_t        tk, tk_aud;
    uint8_t        bake_ok, bake_seq;             /* song_au_bake's answer (song_comps): 0 refused, 1 loading,
                                                   * 2 in, 3 the file did not load (the parts kept) */
    uint8_t        bk_on, bk_t, bk_c;             /* a bake waiting for its file (song_bake_land) */
    uint16_t       bk_tps, bk_len;
    uint32_t       bk_gen;
    uint32_t       tk_a, tk_b;
    uint8_t        rec;                           /* Record on for mute / solo */
    uint8_t        ms_full;                       /* an event did not fit */
    uint16_t       ms_cur;                        /* the next event to play */
    uint32_t       ms_rev;                        /* bumped when playback changes a mute or solo */
    /* rows a placement or a move is about to give a region that is not in the
     * store yet: a split made meanwhile must not take them (bit row, per track) */
    uint64_t       hold[SONG_TRACKS];
    /* rows let go of while a copy OUT of them still waits for memory: kept
     * (and held) until that copy is made, then released (song_rel_after) */
    uint64_t       rel_after[SONG_TRACKS];
    /* bytes queued jobs will take when their copies are made: an edit checks
     * the budget against them too, so two edits cannot both pass and the
     * second half-apply */
    size_t         promised;
    song_unroll_t  ur;
    song_flat_t    fl;
    uint8_t        fl_err;                        /* Flatten Song: the worst of its tracks' answers so far */
    song_uq_t      uq;                            /* the unique edit under way (op 0: none) */
    uint8_t        wide;                          /* a song-wide edit is under way: the copies its splits queue
                                                   * are not answers (it answers itself, once) */
    uint8_t        split_row;                     /* a song-wide split of a unique region: the row index + 1
                                                   * every track's second half takes (0: each its own) */
    /* region copies */
    song_job_t     job[SONG_JOBS];
    uint8_t        job_head, job_tail;
    uint8_t        job_err;                       /* why the last one was refused (SONG_JOB_*) */
    uint32_t       job_seq;                       /* bumped when one ends, either way */
    uint8_t        rec_err;                       /* kept for the UI's song_ms readback */
    uint32_t       rec_seq;
    /* A take stays inside the region it was taken in (song_rec_hold): the
     * region each recording track was on when its take was seen first (bit t
     * of rec_have; rec_none: on no region), runtime only */
    uint8_t        rec_have, rec_none;
    song_rg_t      rec_rg[SONG_TRACKS];
    /* saved ("sgp"): each track's hidden rows a COMPOSITE names as a part (an
     * Audio track's combined region, au_clip_t npart) — in use as any
     * region's row is, kept while any composite of the track names them
     * (song_parts_sync lets the rest go) */
    uint64_t       prows[SONG_TRACKS];
    /* a Combine's Audio tracks: each one's parts, as the composite will hold
     * them (a part from a linked region: a copy built into row prow) */
    uint8_t        cnp[SONG_TRACKS];
    uint8_t        cprow[SONG_TRACKS][AU_PARTS];
    uint8_t        cbuilt[SONG_TRACKS][AU_PARTS];  /* that row is a copy this Combine built (let go if it fails) */
    uint32_t       cpst[SONG_TRACKS][AU_PARTS], cpln[SONG_TRACKS][AU_PARTS], cpoff[SONG_TRACKS][AU_PARTS];
    /* undo (song_ud_*), runtime: never saved */
    song_ud_t      ud[3];                         /* SONG_UD_UNDO, SONG_UD_REDO, SONG_UD_STAGE */
    uint8_t        ud_pend;                       /* an edit staged, its answer not seen yet */
    uint32_t       ud_jseq;                       /* job_seq when it was staged */
    uint32_t       ud_seq;                        /* bumped when an edit becomes the undo step: the UI's
                                                   * cue to put the song on the Undo button */
    uint64_t       ukeep[SONG_TRACKS];            /* rows the kept tables name (bit row): in use, not freed */
} song_t;

enum { SONG_JOB_OK = 0, SONG_JOB_FULL, SONG_JOB_ROWS, SONG_JOB_QUEUE, SONG_JOB_EMPTY,
       SONG_JOB_NOTES,                     /* Unroll: more notes or points than a region holds */
       SONG_JOB_LONG,                      /* printed, but its pattern was longer than a print holds: cut */
       SONG_JOB_DIFFERS,                   /* Flatten: the regions differ in what cannot be written in (Program, Conductor);
                                            * (a Combine bakes a track whose regions differ in a setting automation cannot carry) */
       SONG_JOB_LINKED,                    /* an edit that would copy or write a linked region (not yet supported) */
       SONG_JOB_MOVED,                     /* a unique edit's region changed while its copies were built */
       SONG_JOB_UFULL,                     /* SONG_UQ_MAX unique regions already */
       SONG_JOB_NOROW,                     /* no hidden row free on the tracks for a copy */
       /* a Combine's refusals, each its own reason on the screen (Flatten
        * answers the first two as SONG_JOB_DIFFERS, LANES as NOTES) */
       SONG_JOB_PROGRAM,                   /* the regions' clips send different Programs / Banks */
       SONG_JOB_COND,                      /* the Conductor's regions respond differently */
       SONG_JOB_REMIX,                     /* (retired: a Slicer clip's REMIX is written in; kept so the codes after keep their numbers) */
       SONG_JOB_LANES,                     /* more drum notes than a drum clip has lanes */
       SONG_JOB_AUDIO,                     /* (retired: an Audio track combines into a composite) */
       SONG_JOB_PARTS,                     /* an Audio track's combined region: more than AU_PARTS parts */
       SONG_JOB_PLAYING,                   /* a Combine, Make unique or Flatten asked for, or due to swap, while the transport runs */
       SONG_JOB_BUSY,                      /* Undo / Redo while an edit is still being built */
       SONG_JOB_NOUNDO,                    /* Undo / Redo with no step kept */
       SONG_JOB_UCHANGED,                  /* Undo / Redo after something else changed the regions (the step goes) */
       /* the song's limits, each its own (Josh, 2026-12-03: SONG FULL said
        * which): SONG_JOB_FULL is its memory, SONG_JOB_ROWS a track's
        * SONG_ROWS regions (or hidden rows) */
       SONG_JOB_BARS,                      /* SONG_MAX_BARS */
       SONG_JOB_REGIONS,                   /* SONG_SR_MAX song-wide regions */
       /* rec_err only (the song_ms readback), never an edit's answer: */
       SONG_JOB_TAKE_END,                  /* a take reached the edge of its region and ended there */
       SONG_JOB_COPY_IDLE };               /* a Capture named a region's copy the song is not playing now */

/* The hidden rows any track's regions use, one bit per row. */
static inline uint64_t song_hid_mask(const song_t *s) {
    uint64_t m = 0;
    /* read once and bounded: the save worker calls this against a live song */
    for (int t = 0; t < SONG_TRACKS; t++) {
        m |= __atomic_load_n(&s->prows[t], __ATOMIC_RELAXED);   /* (a composite's parts) */
        m |= __atomic_load_n(&s->ukeep[t], __ATOMIC_RELAXED);   /* (rows an undo step keeps) */
        const int n = __atomic_load_n(&s->rg_n[t], __ATOMIC_RELAXED);
        for (int i = 0; i < n && i < SONG_ROWS; i++)
            if (!SONG_RG_LINKED(&s->rg[t][i])) m |= 1ull << (s->rg[t][i].row & (SONG_ROWS - 1));
    }
    return m;
}

/* The hidden rows a save writes: the regions' and the composites' parts —
 * not rows only an undo step keeps (runtime: an undo step is never saved, so
 * a project whose song is gone saves no hidden clip at all). */
static inline uint64_t song_save_mask(const song_t *s) {
    uint64_t m = 0;
    for (int t = 0; t < SONG_TRACKS; t++) {
        m |= __atomic_load_n(&s->prows[t], __ATOMIC_RELAXED);
        const int n = __atomic_load_n(&s->rg_n[t], __ATOMIC_RELAXED);
        for (int i = 0; i < n && i < SONG_ROWS; i++)
            if (!SONG_RG_LINKED(&s->rg[t][i])) m |= 1ull << (s->rg[t][i].row & (SONG_ROWS - 1));
    }
    return m;
}

/* The rows track t's regions use (a link uses none). */
static inline uint64_t song_track_rows(const song_t *s, int t) {
    uint64_t m = s->prows[t] | s->ukeep[t];        /* (a composite's parts; rows an undo step keeps) */
    for (int i = 0; i < s->rg_n[t] && i < SONG_ROWS; i++)
        if (!SONG_RG_LINKED(&s->rg[t][i])) m |= 1ull << (s->rg[t][i].row & (SONG_ROWS - 1));
    return m;
}

static inline int song_has_regions(const song_t *s) {
    for (int t = 0; t < SONG_TRACKS; t++) if (s->rg_n[t]) return 1;
    return 0;
}

enum { SONG_OFF = 0, SONG_RUNNING = 1 };

/* Where the song put this track's clip, in master ticks; 0 with no song, or
 * once a hand launched the track's clip. Anything that reads its place in a
 * clip off the master clock counts from here. */
#define SONG_ORIGIN_TICKS(inst, tr) \
    ((inst)->song.run != SONG_OFF ? (tr)->song_origin : 0u)

/* track_launch_at: place the clip as a hand launch does (the master clock),
 * instead of a given number of ticks into it. */
#define TRACK_LAUNCH_HAND UINT32_MAX

#endif
