/* seq8_song.h — the Song mode store's types. A header for the same reason as
 * seq8_param_auto.h: the instance struct embeds the store, while the functions
 * (seq8_song.c) need the instance type. */
#ifndef SEQ8_SONG_H
#define SEQ8_SONG_H

#include <stdint.h>

#define SONG_MAX_SECTIONS   64
#define SONG_PAGE_SECTIONS  16
#define SONG_SCENES         16
#define SONG_TRACKS         8
#define SONG_MAX_BARS       999
#define SONG_CELL_FOLLOW    0xFF   /* a cell that plays its section's scene row */
#define SONG_CELL_SILENT    0xFE   /* a track that plays nothing in this section */
#define SONG_MS_MAX         512    /* recorded mute / solo events */
#define SONG_PA_LANES       16     /* song lanes: automation of targets no track owns */
#define SONG_PA_POINTS      512    /* points per song lane */
#define SONG_PA_TICK        12     /* a song lane point's unit, in master ticks (half a step) */

typedef struct {
    uint8_t  scene;                /* 0..15 */
    uint8_t  uniq;                 /* 0 linked, else hidden row + 1 */
    uint16_t bars;                 /* 0 = the scene's length */
    uint8_t  cell[SONG_TRACKS];    /* SONG_CELL_FOLLOW, SONG_CELL_SILENT, else a clip row 0..15 */
    uint8_t  reps;                 /* reserved, always 1 */
} song_section_t;

/* One recorded mute or solo change, at a step of its section, so it moves with
 * the section. bits = track << 2 | kind << 1 | value; kind 0 mute, 1 solo. */
typedef struct {
    uint16_t step;
    uint8_t  sec;
    uint8_t  bits;
} song_ms_ev_t;

/* One point of a song lane: at a place in its section, so it moves with it. */
typedef struct {
    uint8_t  sec;
    uint8_t  pad;
    uint16_t tick;                 /* in SONG_PA_TICK units from the section start */
    uint16_t val;                  /* 0..PA_VAL_MAX */
} song_pa_pt_t;

typedef struct {
    uint8_t      used;
    uint8_t      last_valid;       /* runtime: last_sent is what the target holds */
    uint16_t     target;           /* a pa_targets index */
    uint16_t     count;            /* points, sorted by section then tick */
    uint16_t     last_sent;
    song_pa_pt_t pts[SONG_PA_POINTS];
} song_pa_lane_t;

typedef struct {
    /* saved */
    uint8_t        count;
    song_section_t sec[SONG_MAX_SECTIONS];
    uint16_t       scene_bars[SONG_SCENES];   /* 0 = auto */
    uint8_t        loop_set, loop_on, loop_a, loop_b;
    uint16_t       ms_n;                      /* events, sorted by section then step */
    uint8_t        ms_base_mute, ms_base_solo;/* the state before the first event */
    song_ms_ev_t   ms[SONG_MS_MAX];
    song_pa_lane_t pa[SONG_PA_LANES];         /* song lanes */
    /* runtime */
    uint8_t        sel;
    uint32_t       rev;                       /* bumped by every change the UI mirrors */
    /* runtime playback: never saved, all zero with no song running */
    uint8_t        run;                       /* SONG_OFF / SONG_RUNNING */
    uint8_t        enter;                     /* enter `cur` on the next master step */
    uint8_t        edge;                      /* the last step before a section change */
    uint8_t        cur;                       /* the playing section */
    uint8_t        jump;                      /* 0 none, else target section + 1 */
    uint8_t        resume;                    /* SONG_ENDED: rejoin at the next bar */
    uint8_t        past;                      /* SONG_ENDED: the position ran off the end */
    uint32_t       sec_start;                 /* global_tick the playing section began on */
    uint8_t        rec;                       /* Record on for mute / solo */
    uint8_t        ms_full;                   /* an event did not fit */
    uint16_t       ms_cur;                    /* the next event to play */
    uint32_t       ms_rev;                    /* bumped when playback changes a mute or solo */
    /* making a section unique: one track per audio block */
    uint8_t        job_on, job_sec, job_row, job_t;
    uint16_t       job_bars;
    uint8_t        swap;                      /* the playing section changed its clips: take them next step */
    uint8_t        uq_err;                    /* why the last make-unique was refused (SONG_UQ_*) */
    uint32_t       uq_seq;                    /* bumped when a make-unique ends, either way */
    uint64_t       drop;                      /* rows given up, freed once nothing plays them */
    uint8_t        job_done;                  /* tracks a take already copied (bit t) */
    uint8_t        rec_err;                   /* why a take was refused or cut (SONG_UQ_*) */
    uint32_t       rec_seq;                   /* bumped when one was */
} song_t;

enum { SONG_UQ_OK = 0, SONG_UQ_LENGTH, SONG_UQ_NOTES, SONG_UQ_POINTS, SONG_UQ_AUTO, SONG_UQ_PREPARING, SONG_UQ_BUSY };

/* The hidden rows the song owns, one bit per row. */
static inline uint64_t song_hid_mask(const song_t *s) {
    uint64_t m = 0;
    for (int i = 0; i < s->count; i++)
        if (s->sec[i].uniq) m |= 1ull << (s->sec[i].uniq - 1);
    return m;
}

/* SONG_ENDED: a hand launch or stop took over. No track follows the song, but
 * its position (cur, sec_start) keeps counting, so it can be rejoined in time. */
enum { SONG_OFF = 0, SONG_RUNNING = 1, SONG_ENDED = 2 };

/* Where the song put this track's clip, in master ticks; 0 with no song, or
 * once a hand launched the track's clip. Anything that reads its place in a
 * clip off the master clock counts from here. Per track because after a hand
 * launch the song's other clips play on, still in the phase it gave them. */
#define SONG_ORIGIN_TICKS(inst, tr) \
    ((inst)->song.run != SONG_OFF ? (tr)->song_origin : 0u)

/* track_launch_at: place the clip as a hand launch does (the master clock),
 * instead of a given number of ticks into it. */
#define TRACK_LAUNCH_HAND UINT32_MAX

#endif
