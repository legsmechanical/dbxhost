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

typedef struct {
    uint8_t  scene;                /* 0..15 */
    uint8_t  uniq;                 /* 0 linked, else hidden row + 1 */
    uint16_t bars;                 /* 0 = the scene's length */
    uint8_t  cell[SONG_TRACKS];    /* SONG_CELL_FOLLOW, else a clip row 0..15 */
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
} song_t;

#endif
