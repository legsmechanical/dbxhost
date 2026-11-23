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

typedef struct {
    uint8_t  scene;                /* 0..15 */
    uint8_t  uniq;                 /* 0 linked, else hidden row + 1 */
    uint16_t bars;                 /* 0 = the scene's length */
    uint8_t  cell[SONG_TRACKS];    /* SONG_CELL_FOLLOW, SONG_CELL_SILENT, else a clip row 0..15 */
    uint8_t  reps;                 /* reserved, always 1 */
} song_section_t;

typedef struct {
    /* saved */
    uint8_t        count;
    song_section_t sec[SONG_MAX_SECTIONS];
    uint16_t       scene_bars[SONG_SCENES];   /* 0 = auto */
    uint8_t        loop_set, loop_on, loop_a, loop_b;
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
} song_t;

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
