/* tests/test_state_v38_downgrade.c — a project saves as v38 whenever it holds
 * something the last release (2.0.1, state v37) would read wrong or drop.
 *
 * 2.0.1 opens v36 / v37 and refuses anything newer without deleting it
 * (v2.0.1 dsp/seq8_state.c:1106-1110). Saved as v37, it would clamp a grown
 * clip to 256 steps, read a written-in note's extra fields as a note at tick
 * 0, keep 512 points of a long lane and drop a copy's own sounds, pressure
 * windows and give-backs — and its next save would write the loss back.
 * Checked, each on a fresh project:
 *   - an ordinary project (notes, a drum hit, a short lane) stays v37
 *   - a grown clip, a grown drum lane, a written-in note field (melodic and
 *     drum), a copy's own sounds (_xs), a pressure window (atw), a lane's
 *     give-back (rv) and a song each make it v38
 *   - a retuned drum lane stays v37: every hit keeps its note in 2.0.1
 *   - the scan that picks the version (it leads the file) foresaw every
 *     writer that marked its key (ser_v38_missed stays 0)
 * (A lane past 512 points: test_long_lanes.c.) */
#include "harness.h"
#include "song_test_util.h"

static int version_of(const char *blob) {
    HX_ASSERT(!strncmp(blob, "{\"v\":", 5), "the file starts with its version");
    return atoi(blob + 5);
}

/* the save, on a project made by `make` (case k) */
static int saved_v(int k, const char *what) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    /* ordinary content every case shares */
    hx_set_param(h, "t2_c0_step_5_toggle", "60 100");
    hx_set_param(h, "t0_l0_step_2_toggle", "100");
    clip_t *cl = &I->tracks[2].clips[0];
    switch (k) {
    case 0: break;                                                      /* ordinary */
    case 1: HX_ASSERT(clip_grow(cl, 512), "grew"); break;               /* a grown clip */
    case 2: {                                                           /* a grown drum lane */
        drum_clip_t *dc = I->tracks[0].drum_clips[0];
        HX_ASSERT(dc, "setup: track 0 is a drum track");
        drum_lane_t *dl = dl_w(I, dc, 3);
        HX_ASSERT(dl && clip_grow(&dl->clip, 512), "the lane grew");
        break;
    }
    case 3:                                                             /* a written-in note's strike */
        HX_ASSERT(cl->note_count > 0, "setup: a note");
        cl->notes[0].pad[1] = FL_PAD_OWN;   /* internal: fixture — a note a written-in copy holds */
        break;
    case 4: {                                                           /* ...on a drum lane */
        drum_lane_t *dl = dl_w(I, I->tracks[0].drum_clips[0], 0);
        HX_ASSERT(dl && dl->clip.note_count > 0, "setup: a hit");
        dl->clip.notes[0].pad[1] = FL_PAD_OWN;   /* internal: fixture — a written-in drum hit */
        break;
    }
    case 5:                                                             /* a copy's own sounds */
        cl->xs_n = 1;   /* internal: fixture — a written copy's sound table */
        cl->xs[0][4] = 80;
        break;
    case 6: {                                                           /* a pressure window */
        at_auto_t *a = at_w(I, &I->tracks[2], 0);
        HX_ASSERT(a, "setup: pressure storage");
        a->pitch[0] = AT_LANE_CHAN; a->count[0] = 1; a->ticks[0][0] = 0; a->vals[0][0] = 64;   /* internal: fixture */
        a->loop_len = 4u * TICKS_PER_STEP;   /* internal: fixture — Unroll's window */
        break;
    }
    case 7: case 8: {                                                   /* an automation lane: short, then with its give-back */
        char doc[256];
        snprintf(doc, sizeof doc, "{\"v\":37,\"pav\":%d,\"pa\":[{\"t\":2,\"c\":0,\"k\":\"cc:9\",\"f\":0%s,\"p\":\"0:10;96:20;\"}]}",
                 PA_SECTION_VERSION, k == 8 ? ",\"rv\":3" : "");
        pa_parse(I, doc, strlen(doc));
        int have = 0;
        for (int i = 0; i < PA_MAX_ENTRIES; i++) have |= pa_entry_live(&I->pa_entries[i]);
        HX_ASSERT(have, "setup: the lane loaded");
        break;
    }
    case 10: case 11: case 12:                                          /* a lane retuned (notes are the track's) */
        /* All v37. 10: clip 1 active, clip 0's lane 3 empty: 2.0.1 plays
         * every hit on its note (a lane with hits writes its `_mn` in each
         * clip); only a live press of that pad on clip 0 would be 36+3.
         * 11: clip 0's lane 3 has a hit. 12: one clip only. */
        if (k == 11) hx_set_param(h, "t0_l3_step_4_toggle", "100");
        if (k != 12) {
            hx_set_param(h, "t0_launch_clip", "1");
            hx_set_param(h, "t0_l0_step_2_toggle", "100");
            HX_ASSERT(I->tracks[0].active_clip == 1 && I->tracks[0].drum_clips[1], "setup: clip 1 made and active");
        }
        hx_set_param(h, "t0_l3_lane_note", "50");
        HX_ASSERT(I->tracks[0].drum_lane_note[3] == 50, "setup: lane 3 retuned");
        break;
    case 9:                                                             /* a song */
        hx_set_param(h, "song_link", "0 2 0");
        hx_set_param(h, "song_link_done", "");
        break;
    }
    song_save_blob(I, song_blob);
    const int v = version_of(song_blob);
    HX_ASSERT(ser_v38_missed == 0, "a writer wrote a key 2.0.1 cannot read that the version scan missed");
    char m[96];
    snprintf(m, sizeof m, "%s: saved as v%d", what, v);
    printf("  %s\n", m);
    hx_destroy(h);
    return v;
}

int main(void) {
    HX_ASSERT(saved_v(0, "an ordinary project") == 37, "an ordinary project is not v37: 2.0.1 could no longer open it");
    HX_ASSERT(saved_v(7, "a short automation lane") == 37, "a short lane made the project v38");
    HX_ASSERT(saved_v(10, "a retuned lane empty on a clip not active") == 37, "a retuned lane made the project v38");
    HX_ASSERT(saved_v(11, "a retuned lane with a hit on the other clip") == 37, "a lane note every clip's key carries made the project v38");
    HX_ASSERT(saved_v(12, "a retuned lane on one clip") == 37, "a lane note the active clip's key carries made the project v38");
    static const struct { int k; const char *what; } c[] = {
        { 1, "a grown clip" }, { 2, "a grown drum lane" }, { 3, "a written-in note's strike" },
        { 4, "a written-in drum hit" }, { 5, "a copy's own sounds" }, { 6, "a pressure window" },
        { 8, "a lane's give-back" }, { 9, "a song" },
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        char m[96];
        snprintf(m, sizeof m, "%s did not make the project v38: 2.0.1 would cut it", c[i].what);
        HX_ASSERT(saved_v(c[i].k, c[i].what) == 38, m);
    }
    /* the save worker's pass (off the SPI thread) picks the same version */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_ASSERT(clip_grow(&I->tracks[2].clips[0], 512), "grew");
        static char buf[SONG_BLOB_MAX];
        FILE *fp = fmemopen(buf, sizeof buf - 1, "w");
        seq8_serialize_body(I, fp, 1);
        const long n = ftell(fp);
        fclose(fp);
        buf[n] = '\0';
        HX_ASSERT(version_of(buf) == 38 && buf[n - 1] == '}' && strstr(buf, "_cap\":512"), "the worker's pass: v38, whole");
        hx_destroy(h);
    }
    printf("PASS: a project 2.0.1 would cut saves as v38\n");
    return 0;
}
