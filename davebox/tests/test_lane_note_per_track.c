/* tests/test_lane_note_per_track.c — a drum lane's note belongs to the TRACK.
 *
 * One note per lane for the whole track: every clip of it (its Session clips,
 * a song row's copy, a copy from another track) plays lane L on that note.
 * Checked, through the keys the UI sends and what the engine plays:
 *   - set on the active clip, a lane's note reads back on every clip, the
 *     song row's too, and both Session clips play the lane on it
 *   - a song row made before the change plays the new note
 *   - save -> load: the track key round-trips (and the per-clip key the
 *     previous release reads is still written, with the track's note)
 *   - an older file (per-clip notes only) takes each lane's note from the
 *     track's ACTIVE clip: a lane with notes (`_mn`), an empty one (`_g`)
 *   - Melodic -> Drum of a track whose clips use different pitches: one lane
 *     map over all of them, every clip playing its notes on their pitches
 *   - a drum clip copied to another track plays on that track's notes */
#include "song_test_util.h"

/* the note-on pitches channel `ch` played: a bit each */
typedef struct { uint64_t b[2]; } pset_t;
static int ps_has(pset_t s, int p) { return (int)((s.b[p >> 6] >> (p & 63)) & 1u); }
static int ps_count(pset_t s) { return __builtin_popcountll(s.b[0]) + __builtin_popcountll(s.b[1]); }

static pset_t play_clip(hx_t *h, int t, int c, int blocks) {
    char k[32], v[8];
    pset_t s = { { 0, 0 } };
    snprintf(k, sizeof k, "t%d_launch_clip", t);
    snprintf(v, sizeof v, "%d", c);
    hx_set_param(h, k, v);
    hx_clear_capture(h);
    hx_set_param(h, "transport", "play");
    hx_render(h, blocks);
    hx_set_param(h, "transport", "stop");
    hx_render(h, 8);
    for (int i = 0; i < hx_stub_event_count(); i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind == HX_PARAM_SET) continue;
        if ((e->bytes[1] & 0xF0) == 0x90 && (e->bytes[1] & 0x0F) == t && e->bytes[3] > 0)
            s.b[(e->bytes[2] & 0x7F) >> 6] |= 1ull << (e->bytes[2] & 63);
    }
    return s;
}

/* lane l's note as clip c of track t reads it back (tN_cC_lane_notes) */
static int clip_lane_note(hx_t *h, int t, int c, int l) {
    char k[32], v[256];
    snprintf(k, sizeof k, "t%d_c%d_lane_notes", t, c);
    v[0] = 0;
    hx_get_param(h, k, v, sizeof v);
    const char *p = v;
    for (int i = 0; i < l && *p; i++) { while (*p && *p != ' ') p++; while (*p == ' ') p++; }
    return *p ? atoi(p) : -1;
}
static int active_lane_note(hx_t *h, int t, int l) {
    char k[32], v[16] = "";
    snprintf(k, sizeof k, "t%d_l%d_lane_note", t, l);
    hx_get_param(h, k, v, sizeof v);
    return atoi(v);
}
static void setp(hx_t *h, const char *k, const char *v) { hx_set_param(h, k, v); }

/* remove `,"key":value` from a blob (value: a number or a quoted string) */
static int blob_drop(char *blob, const char *key) {
    char pat[64];
    snprintf(pat, sizeof pat, ",\"%s\":", key);
    char *a = strstr(blob, pat);
    if (!a) return 0;
    char *e = a + strlen(pat);
    if (*e == '"') { e++; while (*e && *e != '"') e++; if (*e) e++; }
    else while (*e && *e != ',' && *e != '}') e++;
    memmove(a, e, strlen(e) + 1);
    return 1;
}
/* add `,"key":value` right after the opening brace's first pair */
static void blob_add(char *blob, const char *pair) {
    char *a = strchr(blob, ',');
    HX_ASSERT(a, "blob has pairs");
    const size_t n = strlen(pair);
    memmove(a + n, a, strlen(a) + 1);
    memcpy(a, pair, n);
}

int main(void) {
    static char blob[SONG_BLOB_MAX];
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_bpm(h, 120.0f);

    /* track 2 a drum track: a hit on lane 3 at step 0 in clip 0 and clip 1 */
    setp(h, "t2_l3_note_add", "0 100 12");
    setp(h, "t2_launch_clip", "1");
    HX_ASSERT(inst->tracks[2].active_clip == 1, "setup: clip 1 active (stopped launch)");
    setp(h, "t2_l3_note_add", "0 100 12");
    setp(h, "t2_launch_clip", "0");
    HX_ASSERT(inst->tracks[2].active_clip == 0, "setup: clip 0 active");

    /* a song row copied from clip 0 BEFORE the note changes */
    HX_ASSERT(sv_link_len(h, 0, 2, 0, 16) == 0 && sv_unique(h, 0) == 0, "setup: a unique region on track 2");
    song_rb_entry_t e[SONG_RB_MAX];
    HX_ASSERT(song_entries(h, 2, e) == 1 && e[0].slot < 0, "setup: the region has its own copy (a song row)");
    const int row = CLIP_HID0 + e[0].row;
    HX_ASSERT(inst->tracks[2].drum_clips[row], "setup: the row's drum clip");

    /* the note set on the active clip (0) */
    setp(h, "t2_l3_lane_note", "50");
    HX_ASSERT(active_lane_note(h, 2, 3) == 50, "the active clip reads the lane's new note");
    HX_ASSERT(clip_lane_note(h, 2, 0, 3) == 50, "clip 0 reads it");
    HX_ASSERT(clip_lane_note(h, 2, 1, 3) == 50, "clip 1 (another Session clip) reads it");
    HX_ASSERT(clip_lane_note(h, 2, 5, 3) == 50, "an empty Session clip reads it");
    HX_ASSERT(clip_lane_note(h, 2, 3, 4) == DRUM_BASE_NOTE + 4, "another lane keeps its default");

    /* both Session clips play lane 3 on the note */
    {
        pset_t a = play_clip(h, 2, 0, 200), b = play_clip(h, 2, 1, 200);
        HX_ASSERT(ps_has(a, 50) && ps_count(a) == 1, "clip 0 plays lane 3 on 50 (only)");
        HX_ASSERT(ps_has(b, 50) && ps_count(b) == 1, "clip 1 plays lane 3 on 50 (only)");
    }
    /* the song row, copied before the change, plays it too */
    {
        song_cap_reset(h);
        song_play_from(h, 0);
        song_run_to(h, 8 * TICKS_PER_STEP);
        hx_set_param(h, "transport", "stop");
        song_flush(h);
        int n50 = 0, other = 0;
        for (int i = 0; i < song_on_n; i++) { if (song_ons[i].note == 50) n50++; else other++; }
        HX_ASSERT(n50 == 1 && other == 0, "the song row plays lane 3 on the track's note");
    }

    /* save -> load: the track key, and the previous release's per-clip key */
    song_save_blob(inst, blob);
    HX_ASSERT(strstr(blob, "\"t2l3mn\":50"), "the track's lane note is saved under t2l3mn");
    HX_ASSERT(!strstr(blob, "\"t2l4mn\""), "a lane on its default note writes no track key");
    HX_ASSERT(strstr(blob, "\"t2c0l3_mn\":50") && strstr(blob, "\"t2c1l3_mn\":50"),
              "each clip with notes on the lane still writes its _mn (the previous release reads it)");
    hx_destroy(h);
    {
        hx_t *h2 = hx_create(NULL);
        song_load_blob((seq8_instance_t *)h2->inst, blob);
        HX_ASSERT(clip_lane_note(h2, 2, 0, 3) == 50 && clip_lane_note(h2, 2, 1, 3) == 50
                  && clip_lane_note(h2, 2, 7, 3) == 50, "loaded: every clip reads lane 3 on 50");
        pset_t b = play_clip(h2, 2, 1, 200);
        HX_ASSERT(ps_has(b, 50) && ps_count(b) == 1, "loaded: clip 1 plays it");
        hx_destroy(h2);
    }
    /* the track key wins over the per-clip keys beside it (they are only
     * for the previous release): the active clip's _mn says 41 here */
    {
        static char b2[SONG_BLOB_MAX];
        memcpy(b2, blob, sizeof b2);
        HX_ASSERT(blob_drop(b2, "t2c1l3_mn"), "setup: clip 1's _mn taken out");
        blob_add(b2, ",\"t2c1l3_mn\":41");
        hx_t *h2 = hx_create(NULL);
        seq8_instance_t *i2 = (seq8_instance_t *)h2->inst;
        song_load_blob(i2, b2);
        HX_ASSERT(i2->tracks[2].active_clip == 1, "setup: clip 1 is the active clip");
        HX_ASSERT(clip_lane_note(h2, 2, 0, 3) == 50 && clip_lane_note(h2, 2, 1, 3) == 50,
                  "the track key (50) wins over the active clip's _mn (41)");
        hx_destroy(h2);
    }

    /* an older file: no track key; clip 0 says 41, clip 1 (ACTIVE) says 50
     * for lane 3; lane 7 is empty in clip 1 with its note in `_g` (60), and
     * clip 0's lane 7 says 62 */
    {
        HX_ASSERT(blob_drop(blob, "t2l3mn"), "setup: the track key taken out");
        HX_ASSERT(blob_drop(blob, "t2c0l3_mn"), "setup: clip 0's _mn taken out");
        HX_ASSERT(blob_drop(blob, "t2_ac"), "setup: the active clip key taken out");
        blob_add(blob, ",\"t2_ac\":1,\"t2c0l3_mn\":41,\"t2c1l7_g\":\"16:0:24:60:0:0\",\"t2c0l7_g\":\"16:0:24:62:0:0\"");
        hx_t *h3 = hx_create(NULL);
        seq8_instance_t *i3 = (seq8_instance_t *)h3->inst;
        song_load_blob(i3, blob);
        HX_ASSERT(i3->tracks[2].active_clip == 1, "setup: the old file's active clip is 1");
        HX_ASSERT(clip_lane_note(h3, 2, 0, 3) == 50 && clip_lane_note(h3, 2, 1, 3) == 50,
                  "old file: lane 3 takes the ACTIVE clip's note (50), for every clip");
        HX_ASSERT(clip_lane_note(h3, 2, 0, 7) == 60 && clip_lane_note(h3, 2, 1, 7) == 60,
                  "old file: an empty lane takes the active clip's _g note (60)");
        HX_ASSERT(clip_lane_note(h3, 2, 1, 9) == DRUM_BASE_NOTE + 9, "old file: a lane with nothing saved: the default");
        pset_t a = play_clip(h3, 2, 0, 200);
        HX_ASSERT(ps_has(a, 50) && ps_count(a) == 1, "old file: clip 0 plays lane 3 on the track's 50");
        hx_destroy(h3);
    }

    /* Melodic -> Drum: clip 0 uses 60 + 64, clip 1 uses 62 + 64 */
    {
        hx_t *h4 = hx_create(NULL);
        seq8_instance_t *i4 = (seq8_instance_t *)h4->inst;
        HX_NO_LEAD(h4);
        hx_set_bpm(h4, 120.0f);
        setp(h4, "t1_c0_step_0_toggle", "60 100");
        setp(h4, "t1_c0_step_4_toggle", "64 100");
        setp(h4, "t1_c1_step_0_toggle", "62 100");
        setp(h4, "t1_c1_step_8_toggle", "64 100");
        setp(h4, "t1_convert_to_drum", "1");
        conv_wait(h4, 1);
        HX_ASSERT(i4->tracks[1].pad_mode == PAD_MODE_DRUM, "converted");
        HX_ASSERT(clip_lane_note(h4, 1, 0, 0) == 60 && clip_lane_note(h4, 1, 0, 1) == 62
                  && clip_lane_note(h4, 1, 0, 2) == 64, "one lane map over the union, ascending: 60 62 64");
        HX_ASSERT(clip_lane_note(h4, 1, 1, 0) == 60 && clip_lane_note(h4, 1, 1, 1) == 62
                  && clip_lane_note(h4, 1, 1, 2) == 64, "clip 1 reads the same map");
        HX_ASSERT(dl_r(i4->tracks[1].drum_clips[0], 0)->clip.note_count == 1
                  && dl_r(i4->tracks[1].drum_clips[0], 1)->clip.note_count == 0
                  && dl_r(i4->tracks[1].drum_clips[0], 2)->clip.note_count == 1, "clip 0: 60 on lane 0, 64 on lane 2");
        HX_ASSERT(dl_r(i4->tracks[1].drum_clips[1], 0)->clip.note_count == 0
                  && dl_r(i4->tracks[1].drum_clips[1], 1)->clip.note_count == 1
                  && dl_r(i4->tracks[1].drum_clips[1], 2)->clip.note_count == 1, "clip 1: 62 on lane 1, 64 on lane 2");
        pset_t a = play_clip(h4, 1, 0, 450), b = play_clip(h4, 1, 1, 450);
        HX_ASSERT(ps_has(a, 60) && ps_has(a, 64) && ps_count(a) == 2, "clip 0 plays 60 and 64");
        HX_ASSERT(ps_has(b, 62) && ps_has(b, 64) && ps_count(b) == 2, "clip 1 plays 62 and 64");
        hx_destroy(h4);
    }

    /* a drum clip copied to another track plays on THAT track's notes */
    {
        hx_t *h5 = hx_create(NULL);
        seq8_instance_t *i5 = (seq8_instance_t *)h5->inst;
        HX_NO_LEAD(h5);
        hx_set_bpm(h5, 120.0f);
        setp(h5, "t2_l3_note_add", "0 100 12");
        setp(h5, "t2_l3_lane_note", "50");
        setp(h5, "t3_l0_note_add", "0 100 12");     /* track 3 a drum track */
        setp(h5, "t3_l3_lane_note", "45");          /* (set on its clip 0) */
        setp(h5, "drum_clip_copy", "2 0 3 1");
        HX_ASSERT(i5->tracks[3].drum_clips[1] && dl_r(i5->tracks[3].drum_clips[1], 3)->clip.note_count == 1,
                  "setup: the copy has the hit on lane 3");
        HX_ASSERT(clip_lane_note(h5, 3, 1, 3) == 45, "the copy reads the destination track's note");
        pset_t a = play_clip(h5, 3, 1, 200);
        HX_ASSERT(ps_has(a, 45) && ps_count(a) == 1, "the copy plays lane 3 on track 3's 45");
        hx_destroy(h5);
    }

    printf("PASS: lane note per track (every clip and a song row read and play it; save/load; "
           "an older file takes the active clip's; Melodic->Drum one map; a copy plays the destination's)\n");
    return 0;
}
