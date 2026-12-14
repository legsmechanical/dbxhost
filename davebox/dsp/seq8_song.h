/* seq8_song.h — the Song mode store's types. A header for the same reason as
 * seq8_param_auto.h: the instance struct embeds the store, while the functions
 * (seq8_song.c and its parts, seq8_song_<job>.c) need the instance type.
 *
 * THE MODEL (v2): a song is one timeline per track, made of REGIONS — Live's
 * Arrangement. A region is a clip the song owns (a hidden row of its track),
 * placed at a start step for a length, starting `off` steps into its content,
 * looping to fill it. Session clips are only sources: placing one copies
 * it, and after that the two never meet again. Every position here is in
 * master steps (16 to a bar) from the song's start. */
#ifndef SEQ8_SONG_H
#define SEQ8_SONG_H

#include <stdint.h>

#define SONG_TRACKS         8
/* The song's saved format ("sgv"). 4 is the first that shipped; 1-3 were
 * development formats and are refused, as is anything newer. */
#define SONG_SGV            4
#define SONG_SGV_STR        "4"
#define SONG_ROWS           64     /* hidden rows: regions per track */
#define SONG_MAX_BARS       999
#define SONG_MAX_STEPS      (SONG_MAX_BARS * 16u)
/* An entry's offset into its content is not a song position: a recorded
 * Session clip's runs on with the transport (steps since it started), so it
 * is bounded only by what playback's tick arithmetic holds (x 24 in 32 bits:
 * about 97 days at 120 BPM). A loader's sanity bound, not a song limit. */
#define SONG_OFF_MAX        (1u << 26)
#define SONG_MS_MAX         512    /* recorded mute / solo events */
#define SONG_PA_LANES       16     /* song lanes: automation of targets no track owns */
#define SONG_PA_POINTS      512    /* points per song lane */
#define SONG_PA_TICK        12     /* a song lane point's unit, in master ticks (half a step) */
#define SONG_JOBS           128    /* region copies waiting for the audio thread (power of 2 under 256: u8 indices) */
#define SONG_RG_NONE        0xFF
#define AU_PARTS            16     /* (= seq8_audio.h's: song_t holds a Combine's parts before the audio header) */
#define SONG_RG_GAP         0xFE   /* song_t.cur_row: between a composite's parts (silence) */

/* A COMBINED copy's edges (song_comb_apply), where a linked region's
 * Session clip carried straight on across the span's edge before it was
 * combined (song_edge_cont): the copy goes on from that clip, and that clip
 * from the copy, with no launch between them, as they did. All zero on any
 * other entry. Their logic is one file, seq8_song_edges.c ("combined
 * copies' edges"). */
typedef struct {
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
} song_edge_t;

/* A track's region: its part of a song-wide region (song_sr_t), always. Two
 * kinds, told apart by `lnk`:
 *   a COPY (lnk 0): plays its own hidden row, CLIP_HID0 + row (a unique
 *     region's; Make unique, Combine and the unique edits write it).
 *   a LINK (lnk = Session slot + 1): plays that Session clip itself, looping
 *     to fill the region, its phase counted from start - off. No row (row is
 *     SONG_RG_NONE), no copy, no job.
 * Both encodings keep 0 meaning "none", so a zeroed one is a copy of no
 * song-wide region (never one in the store). */
typedef struct {
    /* (its start and length are its song-wide region's: song_sp reads them
     * through `id`, and an entry never holds a copy of its own) */
    uint32_t off;                  /* steps into its content it starts at */
    uint8_t  row;                  /* a copy's hidden row, 0..SONG_ROWS-1; SONG_RG_NONE for a link */
    uint8_t  lnk;                  /* a link: Session slot + 1; 0: a copy (hidden row) */
    uint8_t  id;                   /* the song-wide region it belongs to (song_sr_t.id), never 0 */
    song_edge_t e;                 /* a combined copy's edges (song_edge_t) */
} song_rg_t;

#define SONG_RG_LINKED(r)   ((r)->lnk != 0)
#define SONG_RG_SLOT(r)     ((int)(r)->lnk - 1)

/* A span of steps: where an entry plays (its region's, song_sp). */
typedef struct {
    uint32_t start;                /* step it starts on */
    uint32_t len;                  /* steps it lasts, >= 1 */
} song_span_t;

/* An entry PLACED: its span and the entry. What an edit builds an entry as,
 * and what a view of one is (song_view, song_pl); the store keeps the two
 * apart (song_rg_put). */
typedef struct {
    uint32_t  start, len;
    song_rg_t r;
} song_pl_t;

/* A SONG-WIDE region (the simplified song model): a span of the timeline that
 * covers every track, holding at most one region per track. The song-wide
 * table sits above the per-track store: each track's part of a song-wide
 * region is an entry of rg[t] carrying its id, and that entry is what plays.
 * Every edit keeps the two true (song_sr_reconcile asserts it, and lets a
 * song-wide region left with no entry go). Song-wide regions never overlap;
 * gaps are silent. */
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
 * more than one clip (the numbers are the ones they always had): */
enum { SONG_JOB_FLATTEN = 5,              /* a Combine's track written into one copy (seq8_flatten.c; its state is song_t.fl) */
       SONG_JOB_UQB = 6,                  /* a unique copy built into a held row: no region changes (song_t.uq) */
       SONG_JOB_UQS = 7 };                /* the unique edit those copies were for, applied at once (song_t.uq) */
typedef struct {
    uint8_t  t, src, kind;         /* src: the clip slot copied */
    uint8_t  asis;                 /* UQB: 1 copied as it is, 0 written out along its span (song_unroll_run) */
    uint32_t start, len, off;
    uint8_t  row, row_set;         /* UQB / FLATTEN: the row the edit holds for it; UQB: taken */
    uint32_t cost;                 /* bytes of the song's budget promised to its copy (song_t.promised) */
    uint8_t  quiet;                /* part of a unique edit: its end is not an answer (the edit answers once) */
    uint8_t  role;                 /* UQB: the copy's part in the edit (SONG_UQR_*) */
    uint8_t  copied;               /* UQB copying: made, its sample (an Audio clip) still loading */
    uint32_t foff;                 /* UQB from a Session slot: the steps into it its region was entered
                                    * at (an Audio copy's Free time counts from there: song_au_origin) */
    uint8_t  fscr;                 /* FLATTEN: the span start..start+len written, with every effect, into
                                    * row `row` (built through row `fscr`), and held for the Combine's
                                    * swap: no region changes */
    uint8_t  fit;                  /* UQB copying an empty clip for the region clip editor: the copy
                                    * takes the region's length (song_fit_empty) */
    uint8_t  blank;                /* UQB: no copy, a fresh empty clip in the row (song_blank) */
    uint8_t  chain;                /* UQB written out from a linked region: its passes (Iter) count from
                                    * where its chain launched the clip, as the link plays them
                                    * (song_chain_pos): cel where the clip is at the region's start,
                                    * ce0 where it was launched (ticks) */
    uint32_t cel, ce0;
    uint8_t  lch;                  /* UQB: its region was launched at its start (nothing fired before
                                    * it played): see song_unroll_t.lch */
} song_job_t;

/* A unique edit's copy being written out (seq8_unroll.c; Combine walks its
 * regions with the same engine): the span asked for, the row it builds into,
 * and where each phase has got to. Set up from its job when that job reaches
 * the head. Runtime only. */
typedef struct {
    uint8_t  busy, phase, t, src_row, dst_row, dst_set, dir, aud, lphase, lprev, q, al, at_def, at_v;
    uint8_t  qo;                         /* the written clip's quantize: the clip's, or 0 when it is written into the positions */
    uint8_t  lpend;                      /* a fast lane's value due on the next slice's first tick (it read there) */
    /* a drum region: every owned lane in turn, each on its own length,
     * direction, step size and Iter, all from the one offset */
    uint8_t  drum, lane, dinit;
    uint32_t Rr;                         /* the region's R */
    uint32_t dws, dwl;                   /* the drum window the clip's master-clock automation and pressure read */
    uint32_t pos0, offn, kp;
    uint32_t Rx;                         /* Combine, written in: where a ratchet's hits stop (0: the region's end) */
    uint32_t Rc;                         /* Combine, kept live: the region stops inside the copy here (0: it does not) —
                                          * a ratchet whose hits run past it is written as its hits, cut there */
    uint8_t  rneg;                       /* ...and a note before the region plays its hits inside it (carried on into) */
    uint8_t  rmx;                        /* ...a Slicer clip with REMIX on: its remixed notes (ur_rmx_n) */
    uint8_t  fin;                        /* a Combine's region on a finer step than its own: its ratchets carried as Make unique carries them (ur_rx) */
    uint8_t  lch;                        /* its region was LAUNCHED at its start (no chain carrying on into it): a note
                                          * fired before the start never played, so neither do its ratchet's later hits */
    uint32_t dsig;                       /* a drum clip's lanes as measured (owned, counts, windows): a change mid-job is noticed */                 /* content time the written clip starts at; the region's offset after (steps) */
    uint32_t approx;                     /* notes placed nearest, not exact */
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
    /* the source clip (a hidden row, or a linked region's Session slot), and
     * a unique edit's copy: built into row urow, held, and left there for the
     * edit's own swap (no region is read or changed) */
    uint8_t  sc, uq, urow, urole;
    uint32_t foff;                  /* (a unique edit's Audio copy: song_job_t's) */
    uint8_t  chain;                 /* (song_job_t's: the passes counted from the chain's launch) */
    uint32_t cel, ce0;
    /* written at a finer step: Len (a multiple of the step) given as the
     * mode that is as long there, or (none is) each note's length written in */
    uint8_t  lenm;
    uint16_t lenb;
    uint32_t tend;                  /* past the last of the source's TAIL written (ur_tail), in the written clip; 0 none */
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
     * one unit per lane any region plays (its notes are the track's, so a
     * lane is a note), written to that same lane ulane of the one clip */
    uint8_t  drum, un, ui, dcset;
    uint16_t ugt;                           /* a drum lane written in: the lowest Gate of its regions' lanes (its own) */
    /* (dcset: bit 0 the first row's drum clip ready, bit 1 the second's) */
    uint8_t  ulane[32];
    uint32_t hn, hi, he;                    /* the sort: notes, build index, end */
    uint32_t p2, tk, rend, made, fcap;      /* the walk: the next note, the tick, the region's end; notes made; their row's size */
    /* the RANGE form (a Combine's copy): only the track's regions inside
     * steps [ca, cb) — regions i0 .. i0 + rn - 1 — written over that whole
     * span (a0 = ca, gaps silent), every effect written in, into the rows
     * the Combine holds (crow the copy's, cscr the one walked through);
     * left there for the Combine's swap */
    uint8_t  i0, crow, cscr;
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
    uint32_t tend;                         /* a Combine kept live: past its copy's last TAIL note (song_unroll_t.tend); 0 none */
} song_flat_t;

/* A unique edit (seq8_song_unique.c, "unique regions"): Make unique, Split, a
 * paste that copies a unique region, a clip assigned into a unique region.
 * Its copies are built first, one job per track, into rows held for it, while
 * the song plays on as it was; then one job applies the whole edit at once
 * (song_uq_swap) — or, when any copy failed or the region changed meanwhile,
 * lets every row go and changes nothing. One at a time. Runtime only. */
enum { SONG_UQ_NONE = 0, SONG_UQ_MAKE, SONG_UQ_SPLIT, SONG_UQ_ASSIGN, SONG_UQ_PASTE,
       SONG_UQ_EDIT,               /* an insert, a remove, a clear or a paste cutting into a unique region */
       SONG_UQ_COMBINE,            /* every region in [start, start + len) made one unique region, baked */
       SONG_UQ_REC };              /* a recording from Session written in (song_t.sq: its segments' copies) */
/* the edit a SONG_UQ_EDIT (or PASTE) runs once the region it cuts is in parts */
enum { SONG_UQE_NONE = 0, SONG_UQE_CLR, SONG_UQE_INS, SONG_UQE_RM, SONG_UQE_PASTE };
/* What a copy is for: the edit's copy (a split's second half), a split's
 * first half rewritten to its own span, or a stage the next copy reads (a
 * linked region written out whole, before its second half is taken from it). */
enum { SONG_UQR_MAIN = 0, SONG_UQR_FIRST = 1, SONG_UQR_STAGE = 2,
       SONG_UQR_SECOND = 3,        /* the part after the cut of a region an edit cuts into */
       SONG_UQR_REC = 4 };         /* a recording's copy (song_t.sq.cp*, in queue order) */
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
    uint32_t off[SONG_TRACKS], off1[SONG_TRACKS];    /* each built copy's entry: its offset */
    uint32_t start, len, at;           /* the region as asked; split: the cut; paste: the destination */
    /* an edit cutting into a unique region X over [xa, xb) (xa == xb: an
     * insert): X's parts are written to their own spans first (the part
     * before xa as FIRST, the part from xb as SECOND), then the edit runs */
    uint8_t  xid, ekind;
    uint32_t xstart, xlen, xa, xb;
    uint8_t  xsrow[SONG_TRACKS];       /* X's rows as they were */
    uint8_t  row2[SONG_TRACKS];
    uint32_t off2[SONG_TRACKS];
    /* a Combine: the regions in [start, start + len) as they were (song_comb_sig),
     * and the color the one region takes (the held anchor's) */
    uint32_t csig;
    uint8_t  ccolor;
    uint8_t  cbk;                      /* ...the tracks whose copy was baked (song_edge_t.bk) */
} song_uq_t;

/* RECORDING SESSION INTO THE SONG (seq8_song_sq.c; Josh, 2026-12-04, the
 * design "Recording Session into the song"). Armed from Session View, it
 * logs what every track plays, step by step, while the song's table stays as
 * it is; when it ends, one edit writes the log into the song (song_sq_apply):
 * a launch starts a song-wide region, between launches a region holds every
 * track as it plays. Runtime only. */
#define SONG_SQ_EV          512    /* logged changes */
#define SONG_SQ_BND         (SONG_SQ_EV + 2 * SONG_SR_MAX + 4)   /* interval edges an apply cuts at */
enum { SONG_SQ_IDLE = 0,
       SONG_SQ_COUNT,              /* the transport stopped: a bar's count-in, then it and the song start */
       SONG_SQ_WAIT,               /* the clips playing, the song off: it starts in place on the next bar */
       SONG_SQ_ARM,                /* the song running: recording from its next step */
       SONG_SQ_REC,                /* recording */
       SONG_SQ_DUE };              /* ended: the log waits to be written into the song (song_sq_apply) */
enum { SONG_SQ_LAYER = 0, SONG_SQ_OVERWRITE = 1 };
/* What a track plays, as logged: SONG the song places it (Layer), CLIP a clip
 * (a Session slot, or a song copy's hidden row) `clip` from its origin
 * (seq8_track_t.rec_origin: master tick − origin = ticks from its top), NONE
 * nothing. */
enum { SONG_SQ_NONE = 0, SONG_SQ_CLIP, SONG_SQ_SONG };
typedef struct {
    uint32_t pos;                  /* the song step it starts on */
    uint32_t o;                    /* CLIP: its origin, in master ticks */
    uint8_t  t, kind, clip, pad;
} song_sq_ev_t;
/* One track's entry in a segment the apply writes: none, a link (src = its
 * Session slot), or a copy built from clip src (a Session slot or a hidden
 * row) into row `row`. off / foff: steps into its content (song_rg_t.off,
 * song_job_t.foff); skip: steps more to a copy of it (an Audio clip carried
 * straight on into its region, on a later pass than off tells: song_au_entry). */
enum { SONG_SQE_NONE = 0, SONG_SQE_LINK, SONG_SQE_COPY };
typedef struct {
    uint8_t  kind, src, row, asis, bk;
    uint32_t off, foff, skip;
} song_sq_ent_t;
typedef struct {
    uint32_t      start, len;
    uint8_t       unique, color, any;      /* any: put (a track has an entry, or keep; else a gap: nothing put) */
    uint8_t       keep;                    /* the song's own part of a kept region (SONG_SR_KEEP, made with
                                            * New) the recording touched: put with the flag, even empty */
    song_sq_ent_t e[SONG_TRACKS];
} song_sq_seg_t;
typedef struct {
    uint8_t      st, mode;
    uint8_t      err;              /* the last recording's outcome (SONG_JOB_*), with seq */
    uint8_t      lch;              /* tracks launched since the last step was logged (bit t) */
    uint8_t      full;             /* the log filled: the recording ended there */
    uint8_t      refused;          /* refused for room (SONG_JOB_*): still DUE, so the dispatcher's
                                    * retry (an undo step dropped) can write it in; final at the
                                    * next job step (song_sq_due) */
    uint32_t     seq;              /* bumped when a recording's outcome is in */
    uint32_t     a, e;             /* the span recorded, steps, e exclusive */
    uint32_t     last;             /* the last step logged */
    uint32_t     origin;           /* the song's origin while it recorded (song_t.origin) */
    uint16_t     n;
    song_sq_ev_t cur[SONG_TRACKS]; /* what each track plays now (its last event) */
    song_sq_ev_t ev[SONG_SQ_EV];
    /* the apply: its segments, and its copies in the order they are queued */
    uint16_t      nseg, ncp, got;
    uint32_t      gen;             /* song_t.gen when it was planned: unmoved at its swap */
    uint8_t       cpseg[SONG_JOBS], cpt[SONG_JOBS];
    uint32_t      bnd[SONG_SQ_BND];
    song_sq_seg_t seg[SONG_SR_MAX];
} song_sq_t;

/* UNDO: one step, as everywhere in dAVEBOx. A song screen edit keeps the
 * region table as it was before it; Undo puts that table back and keeps the
 * one it replaced for Redo. Rows a kept table names are not freed while it is
 * kept (song_t.ukeep), so a deleted unique region comes back with its notes. */
enum { SONG_UD_UNDO = 0, SONG_UD_REDO, SONG_UD_STAGE };
enum { SONG_UD_OWNER_NONE = 0, SONG_UD_OWNER_CLIP, SONG_UD_OWNER_SONG };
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
    uint32_t  gen;                         /* song_t.gen when the song last hashed to check: while gen
                                            * stands there, the step applies unhashed (song_ud_same) */
} song_ud_t;

typedef struct {
    /* saved */
    song_rg_t      rg[SONG_TRACKS][SONG_ROWS];   /* per track, sorted by start, never overlapping */
    uint8_t        rg_n[SONG_TRACKS];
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
    uint32_t       gen;                           /* moved by every write of rg / rg_n / sr / sr_n (the store,
                                                   * seq8_song_store.c): unmoved, the tables are unchanged */
    /* derived, kept by the store (never written anywhere else): each region
     * id's index in sr + 1 (0: no region), what an entry reads its span
     * through; and each track's first entry with each id, its index + 1
     * (0: none), what the region playing is found by */
    uint8_t        sri[256];
    uint8_t        rgx[SONG_TRACKS][256];
    /* the store's, inside one edit only: entries whose span is held apart
     * from their region's (bit i of dt_m[t], the span in dt[t][i]) while an
     * edit has moved one and not yet the other. Every reconcile (song_changed)
     * ends it: an entry its region does not match goes, as ever. Empty at
     * rest, so playback reads every span from the regions. */
    uint64_t       dt_m[SONG_TRACKS];
    song_span_t    dt[SONG_TRACKS][SONG_ROWS];
#ifdef SEQ8_TESTING
    uint32_t       tv_gen, tv_hash;               /* song_gen_verify's last look: gen, and every field hashed */
    uint8_t        tv_ok;
    uint32_t       t_launched[SONG_TRACKS];       /* song_track_launched: calls per track, */
    uint32_t       t_launch_how[SONG_TRACKS];     /* ...the last one's kind (track_launch_at's elapsed) */
    uint8_t        t_launch_clip[SONG_TRACKS];    /* ...and its clip */
#endif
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
    uint8_t        cur_id[SONG_TRACKS];           /* the region playing, by its id (0 none): its entry's
                                                   * index looked up when needed (song_cur) */
    uint8_t        cur_row[SONG_TRACKS];          /* ...its row (a copy) or slot + 1 (cur_lnk, a link) */
    uint8_t        cur_lnk[SONG_TRACKS];          /*    and start: an edit elsewhere keeps it */
    uint32_t       cur_start[SONG_TRACKS];        /*    playing without a relaunch (song_recur) */
    uint8_t        lnk_on;                        /* tracks the song put on a linked Session clip (bit t):
                                                   * song_release_tracks takes them back to prev_clip */
    uint32_t       prev_pos;                      /* the step the last song_tick played (loop crossing) */
    uint8_t        replace;                       /* tracks an edit took off the region they were playing
                                                   * (bit t): placed again on the next step, even into a
                                                   * gap, where cur alone (NONE = NONE) would see nothing
                                                   * to do and leave the clip sounding */
    uint8_t        prev_clip[SONG_TRACKS];        /* each track's Session clip before the song took it */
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
    uint8_t        bk_on, bk_t, bk_c, bk_comp;    /* a bake waiting for its file (song_bake_land); bk_comp: for a composite */
    uint16_t       bk_tps, bk_len;
    uint32_t       bk_gen;
    uint32_t       tk_a, tk_b;
    uint8_t        rec;                           /* Record on for mute / solo */
    uint8_t        ms_full;                       /* an event did not fit */
    uint16_t       ms_cur;                        /* the next event to play */
    uint32_t       ms_rev;                        /* bumped when playback changes a mute or solo */
    /* rows an edit under way has taken for copies not in the store yet (a
     * unique edit's, a cut paste's): nothing else may take them (bit row, per track) */
    uint64_t       hold[SONG_TRACKS];
    /* rows let go of while their track converted: kept (and held) until a
     * job ends after it, then released (song_rel_after) */
    uint64_t       rel_after[SONG_TRACKS];
    /* bytes queued jobs will take when their copies are made: an edit checks
     * the budget against them too, so two edits cannot both pass and the
     * second half-apply */
    size_t         promised;
    song_unroll_t  ur;
    song_flat_t    fl;
    song_uq_t      uq;                            /* the unique edit under way (op 0: none) */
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
    song_pl_t      rec_rg[SONG_TRACKS];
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
    uint8_t        ud_pend;                       /* an edit begun (song_ud_begin), its answer not seen yet */
    uint32_t       ud_jseq;                       /* job_seq when it was begun */
    uint32_t       ud_seq;                        /* bumped when an edit becomes the undo step: the UI's
                                                   * cue to put the song on the Undo button */
    uint8_t        ud_owner;                      /* whose step the Undo button's engine step is: the song's
                                                   * (its step taken) or a clip's (a clip step opened
                                                   * since) — SONG_UD_OWNER_*, the digest's last field */
    uint64_t       ukeep[SONG_TRACKS];            /* rows the kept tables name (bit row): in use, not freed */
    uint32_t       hgen, hval;                    /* the table's undo hash (hval) as it was at gen hgen */
    uint8_t        hok;                           /*   (song_ud_hash_now: hashed again only once gen moves) */
    /* song_track_baked's answer per track, asked per note: good while gen,
     * the track's clip and its kind stand (all it reads from the tables
     * moves gen). Written by the thread that asks (audio or SPI: serialized). */
    struct { uint32_t gen; uint8_t clip, pm, v, ok; } bkc[SONG_TRACKS];
    song_sq_t      sq;                            /* recording Session into the song (seq8_song_sq.c) */
} song_t;

enum { SONG_JOB_OK = 0, SONG_JOB_FULL, SONG_JOB_ROWS, SONG_JOB_QUEUE, SONG_JOB_EMPTY,
       SONG_JOB_NOTES,                     /* a copy written out: more notes or points than a clip holds */
       SONG_JOB_LONG,                      /* (retired: a print's pattern cut short; kept so the codes after keep their numbers) */
       SONG_JOB_DIFFERS,                   /* (retired: whole-track Flatten's regions differed) */
       SONG_JOB_LINKED,                    /* an edit that would copy or write a linked region (not yet supported) */
       SONG_JOB_MOVED,                     /* a unique edit's region changed while its copies were built */
       SONG_JOB_UFULL,                     /* SONG_UQ_MAX unique regions already */
       SONG_JOB_NOROW,                     /* no hidden row free on the tracks for a copy */
       /* a Combine's refusals, each its own reason on the screen */
       SONG_JOB_PROGRAM,                   /* the regions' clips send different Programs / Banks */
       SONG_JOB_COND,                      /* the Conductor's regions respond differently */
       SONG_JOB_REMIX,                     /* (retired: a Slicer clip's REMIX is written in; kept so the codes after keep their numbers) */
       SONG_JOB_LANES,                     /* more drum notes than a drum clip has lanes */
       SONG_JOB_AUDIO,                     /* (retired: an Audio track combines into a composite) */
       SONG_JOB_PARTS,                     /* an Audio track's combined region: more than AU_PARTS parts */
       SONG_JOB_PLAYING,                   /* a Combine or Make unique asked for, or due to swap, while the transport runs */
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

/* THE row mask: the hidden rows track t's regions play (a copy's row; a
 * link uses none), one bit per row. Read once and bounded: the save worker
 * calls this against a live song. */
static inline uint64_t song_rg_rows(const song_t *s, int t) {
    uint64_t m = 0;
    const int n = __atomic_load_n(&s->rg_n[t], __ATOMIC_RELAXED);
    for (int i = 0; i < n && i < SONG_ROWS; i++)
        if (!SONG_RG_LINKED(&s->rg[t][i])) m |= 1ull << (s->rg[t][i].row & (SONG_ROWS - 1));
    return m;
}

/* THE word-wise hash of the song's signatures (a Combine's, a Flatten's, a
 * drum clip's lanes): FNV-1a taking a whole 32-bit word at a time, from
 * SONG_FNV_SEED. (Not the undo table's hash: that one goes byte by byte.) */
#define SONG_FNV_SEED 2166136261u
static inline uint32_t song_fnv1a(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }

/* The hidden rows any track's regions use, one bit per row. */
static inline int song_holds_undo(const song_t *s) {
    return s->ud_owner == SONG_UD_OWNER_SONG;
}
static inline uint64_t song_hid_mask(const song_t *s) {
    uint64_t m = 0;
    /* read once and bounded: the save worker calls this against a live song */
    for (int t = 0; t < SONG_TRACKS; t++) {
        m |= __atomic_load_n(&s->prows[t], __ATOMIC_RELAXED);   /* (a composite's parts) */
        m |= __atomic_load_n(&s->ukeep[t], __ATOMIC_RELAXED);   /* (rows an undo step keeps) */
        m |= song_rg_rows(s, t);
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
        m |= song_rg_rows(s, t);
    }
    return m;
}

/* The rows track t's regions use (a link uses none). */
static inline uint64_t song_track_rows(const song_t *s, int t) {
    return s->prows[t] | s->ukeep[t] | song_rg_rows(s, t);   /* (a composite's parts; rows an undo step keeps) */
}

/* ...and the rows no one else may take on track t: those, and the rows an
 * edit under way holds (song_t.hold). */
static inline uint64_t song_track_busy(const song_t *s, int t) {
    return song_track_rows(s, t) | s->hold[t];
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
/* ...the same at a page stop, and launch_quant Now at the moment it is asked
 * (the SPI thread). */
#define TRACK_LAUNCH_PAGE (UINT32_MAX - 1u)
#define TRACK_LAUNCH_NOW  (UINT32_MAX - 2u)

#endif
