/* tests/test_song_goldens.c — the Song mode refactor's safety net: songs built
 * through the keys the UI sends, each pinned three ways against goldens made
 * on the code before the refactor:
 *   - its save bytes (tests/goldens/song/<name>.save, the scratch root shown
 *     as @ROOT@);
 *   - a load of those bytes saved again: the same bytes;
 *   - what it plays from step 0, built and reloaded alike: every MIDI event
 *     and every slot parameter write with the master tick it went out on
 *     (tests/goldens/song/<name>.midi), and a hash of every slot's audio
 *     (<name>.audio — floats: pinned on the platform that made it, skipped
 *     elsewhere).
 * A refactor keeps all of them byte for byte. Regenerate on purpose only, with
 * UPDATE_GOLDENS=1, and read the diff before committing. A mismatch writes
 * what was made beside the golden as <file>.got. */
#include "song_golden_util.h"

/* ---- what a song plays ---------------------------------------------------- */
static int is_slot_transport(const hx_midi_event *e) {
    return e->kind == HX_MIDI_INTERNAL && e->bytes[0] == 0x0F && e->bytes[1] >= 0xF8;
}
static char g_midi[SONG_BLOB_MAX], g_audio[256];
/* The song from step 0 until step `steps` (or it stops), every event with its
 * tick; then stopped (the stop's sweep is not part of it). */
static void play_trace(hx_t *h, uint32_t steps) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    uint64_t ah = 1469598103934665603ull;
    long loud = 0;
    size_t o = 0;
    int seen = 0;
    hx_clear_capture(h);
    hx_stub_feed_reset();
    { pa_change_t ch; while (pa_ring_peek(I, &ch)) pa_ring_pop(I); }
    song_play_from(h, 0);
    const uint32_t end = steps * TICKS_PER_STEP;
    for (int guard = 0; guard < 400000 && (song_now(h) < end) && (guard < 4 || I->playing); guard++) {
        blk(h);
        const uint32_t tk = song_now(h) ? song_now(h) - 1 : 0;
        for (; seen < hx_stub_event_count() && o < sizeof g_midi - 256; seen++) {
            const hx_midi_event *e = hx_stub_event(seen);
            if (is_slot_transport(e)) continue;
            if (e->kind == HX_PARAM_SET)
                o += (size_t)snprintf(g_midi + o, sizeof g_midi - o, "%u P %d %s=%s\n", tk, e->slot, e->key, e->value);
            else
                o += (size_t)snprintf(g_midi + o, sizeof g_midi - o, "%u %d %02X %02X %02X %02X\n", tk, (int)e->kind,
                                      e->bytes[0], e->bytes[1], e->bytes[2], e->bytes[3]);
        }
        {   /* a chain parameter's value handed to the UI (no host resolution here) */
            pa_change_t ch;
            while (pa_ring_peek(I, &ch) && o < sizeof g_midi - 256) {
                o += (size_t)snprintf(g_midi + o, sizeof g_midi - o, "%u R %s=%u\n", tk,
                                      ch.target < PA_MAX_TARGETS ? I->pa_targets[ch.target] : "?", (unsigned)ch.val);
                pa_ring_pop(I);
            }
        }
        for (int s = 0; s < 8; s++) {
            if (hx_stub_feed(s, NULL, NULL) <= 0) continue;
            const int16_t *x = hx_stub_feed_last(s);
            for (int f = 0; f < 256; f++) { ah = (ah ^ (uint16_t)x[f]) * 1099511628211ull; loud += x[f] != 0; }
        }
        const int16_t *m = hx_last_audio();
        for (int f = 0; f < MOVE_FRAMES_PER_BLOCK * 2; f++) { ah = (ah ^ (uint16_t)m[f]) * 1099511628211ull; loud += m[f] != 0; }
        hx_stub_feed_reset();
    }
    HX_ASSERT(o < sizeof g_midi - 256, "the trace did not fit");
    g_midi[o] = 0;
    snprintf(g_audio, sizeof g_audio, "%016llx %ld\n", (unsigned long long)ah, loud);
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) blk(h);
}

/* Pin one song: its bytes, the round trip, and what it plays built and loaded. */
static char g_built_midi[SONG_BLOB_MAX], g_built_audio[256], g_saved[SONG_BLOB_MAX];
static void pin(hx_t *h, const char *name, uint32_t steps) {
    wait_jobs(h);
    printf("  %s\n", name);
    const char *s = save_norm(h);
    golden(name, "save", s);
    strcpy(g_saved, g_blob);
    play_trace(h, steps);
    strcpy(g_built_midi, g_midi);
    strcpy(g_built_audio, g_audio);
    golden(name, "midi", g_built_midi);
    golden_audio(name, g_built_audio);
    /* the same song after it plays: unchanged */
    s = save_norm(h);
    if (strcmp(g_blob, g_saved)) { fprintf(stderr, "FAIL: %s: playing it changed what it saves\n", name); g_fail++; }
    hx_destroy(h);

    /* loaded into a fresh instance: the same bytes, the same playback */
    hx_t *r = hx_create(NULL);
    HX_NO_LEAD(r);
    seq8_instance_t *R = (seq8_instance_t *)r->inst;
    snprintf(R->state_path, sizeof R->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
    {   /* loaded from the project's own file, as a project opens */
        FILE *f = fopen(R->state_path, "w");
        HX_ASSERT(f && fputs(g_saved, f) >= 0, "scratch write");
        fclose(f);
        seq8_load_state(R);
    }
    wait_jobs(r);
    save_norm(r);
    if (strcmp(g_blob, g_saved)) {
        size_t i = 0;
        while (g_blob[i] && g_blob[i] == g_saved[i]) i++;
        fprintf(stderr, "FAIL: %s: load then save is not the same bytes (from byte %zu: ...%.60s)\n", name, i, g_blob + i);
        g_fail++;
    }
    play_trace(r, steps);
    if (strcmp(g_midi, g_built_midi)) {
        int line = 1;
        size_t i = 0;
        while (g_midi[i] && g_midi[i] == g_built_midi[i]) { if (g_midi[i] == '\n') line++; i++; }
        fprintf(stderr, "FAIL: %s: the loaded song plays other MIDI than the built one (line %d)\n", name, line);
        g_fail++;
    }
    if (strcmp(g_audio, g_built_audio)) { fprintf(stderr, "FAIL: %s: the loaded song sounds other than the built one (built %s, loaded %s)\n", name, g_built_audio, g_audio); g_fail++; }
    hx_destroy(r);
}

/* ---- the songs ------------------------------------------------------------ */
int main(void) {
    golden_root("song_goldens");
    hx_t *h;

    /* linked: a region of two tracks, another of a second clip, a drum one,
     * one made longer than its clip (loops), a row of every slot 1 */
    h = project();
    rlink(h, 0, 1, 0); keyf(h, "song_link", "%d %d %d", 0, 2, 0, 0); key(h, "song_link_done", "");
    rlink(h, 16, 1, 1);
    rlink(h, 32, 0, 0);
    rlink(h, 48, 2, 1); keyf(h, "song_len", "%d %d", 48, 40, 0, 0);
    keyf(h, "song_link_row", "%d %d", 96, 0, 0, 0); key(h, "song_link_done", "");
    pin(h, "linked", 128);

    /* unique: made unique, then a copy edited (a note added and one taken
     * out) */
    h = project();
    rlink(h, 0, 1, 0); keyf(h, "song_link", "%d %d %d", 0, 0, 0, 0); key(h, "song_link_done", "");
    rlink(h, 16, 2, 1);
    keyf(h, "song_unique", "%d", 0, 0, 0, 0);
    {
        char k[64];
        const int r1 = hid_row(h, 1, 0);
        snprintf(k, sizeof k, "t1_c%d_step_6_toggle", r1); key(h, k, "67 80");
        snprintf(k, sizeof k, "t1_c%d_step_4_toggle", r1); key(h, k, "64 100");
    }
    pin(h, "unique", 48);

    /* split: a linked 32-step region split at 16, a unique one split at 24 */
    h = project();
    rlink(h, 0, 1, 0); keyf(h, "song_len", "%d %d", 0, 32, 0, 0);
    keyf(h, "song_split", "%d", 16, 0, 0, 0);
    rlink(h, 32, 2, 1); keyf(h, "song_len", "%d %d", 32, 32, 0, 0);
    keyf(h, "song_unique", "%d", 32, 0, 0, 0);
    keyf(h, "song_split", "%d", 56, 0, 0, 0);
    pin(h, "split", 80);

    /* combined melodic: two linked regions and a unique one between, one
     * region; then a part of it made longer */
    h = project();
    rlink(h, 0, 1, 0);
    rlink(h, 16, 2, 1); keyf(h, "song_unique", "%d", 16, 0, 0, 0);
    rlink(h, 40, 1, 1);
    keyf(h, "song_combine", "%d %d", 0, 40, 0, 0);
    rlink(h, 64, 2, 0);
    pin(h, "combine_melodic", 96);

    /* combined drum */
    h = project();
    rlink(h, 0, 0, 0);
    rlink(h, 16, 0, 0); keyf(h, "song_len", "%d %d", 16, 8, 0, 0);
    keyf(h, "song_combine", "%d %d", 0, 16, 0, 0);
    pin(h, "combine_drum", 40);

    /* Audio composite: two samples' regions with a gap, combined */
    h = project();
    audio_track(h);
    rlink(h, 0, 4, 0);
    rlink(h, 24, 4, 1);
    keyf(h, "song_combine", "%d %d", 0, 24, 0, 0);
    rlink(h, 48, 1, 0);
    pin(h, "audio_composite", 64);

    /* Slicer with REMIX: two linked regions of the REMIXed clip, combined */
    h = project();
    slicer_track(h);
    rlink(h, 0, 5, 0);
    rlink(h, 16, 5, 0);
    keyf(h, "song_combine", "%d %d", 0, 16, 0, 0);
    rlink(h, 32, 2, 0);
    pin(h, "slicer_remix", 48);

    /* color: two regions colored, one set back to its kind's */
    h = project();
    rlink(h, 0, 1, 0); rlink(h, 16, 2, 0); rlink(h, 32, 0, 0);
    keyf(h, "song_color", "%d %d", 0, 5, 0, 0);
    keyf(h, "song_color", "%d %d", 16, 21, 0, 0);
    keyf(h, "song_color", "%d %d", 16, 0, 0, 0);
    keyf(h, "song_color", "%d %d", 32, 127, 0, 0);
    pin(h, "color", 48);

    /* loop: the song loop over the middle, played past its end twice */
    h = project();
    rlink(h, 0, 1, 0); rlink(h, 16, 2, 1); rlink(h, 32, 0, 0); rlink(h, 48, 1, 1);
    keyf(h, "song_loop", "%d %d", 16, 40, 0, 0);
    key(h, "song_loop_on", "1");
    pin(h, "loop", 112);

    /* recorded mutes and solos: recording while the song plays, T2 muted at
     * bar 2, unmuted in bar 3, T3 soloed in bar 4 */
    h = project();
    {
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        rlink(h, 0, 1, 0); keyf(h, "song_link", "%d %d %d", 0, 2, 0, 0); key(h, "song_link_done", "");
        keyf(h, "song_len", "%d %d", 0, 64, 0, 0);
        hx_set_param(h, "song_rec", "1");
        song_play_from(h, 0);
        song_run_to(h, 16 * TICKS_PER_STEP + 3);   hx_set_param(h, "t1_mute", "1");
        song_run_to(h, 36 * TICKS_PER_STEP + 30);  hx_set_param(h, "t1_mute", "0");
        song_run_to(h, 50 * TICKS_PER_STEP);       hx_set_param(h, "t2_solo", "1");
        song_run_to(h, 58 * TICKS_PER_STEP);       hx_set_param(h, "t2_solo", "0");
        hx_set_param(h, "transport", "stop");
        hx_set_param(h, "song_rec", "0");
        for (int i = 0; i < 64; i++) hx_render(h, 1);
        HX_ASSERT(I->song.ms_n == 4, "setup: the four mute/solo changes were recorded");
    }
    pin(h, "mutes", 64);

    /* lanes: a master FX parameter's song lane, points and a rest value */
    h = project();
    rlink(h, 0, 1, 0); keyf(h, "song_len", "%d %d", 0, 64, 0, 0);
    {
        const char *TG = "0:master_fx:fx1:cutoff";
        char v[96];
        snprintf(v, sizeof v, "%s 0 200", TG);    key(h, "song_pa_set", v);
        snprintf(v, sizeof v, "%s 400 3000", TG); key(h, "song_pa_set", v);
        snprintf(v, sizeof v, "%s 900 1200", TG); key(h, "song_pa_set", v);
        snprintf(v, sizeof v, "%s 500", TG);      key(h, "song_pa_rest", v);
    }
    pin(h, "lanes", 72);

    /* empty region: a kept empty unique region, one track given an empty
     * clip of its own there, another region around it */
    h = project();
    rlink(h, 0, 1, 0);
    keyf(h, "song_new", "%d %d", 16, 32, 0, 0);
    keyf(h, "song_blank", "%d %d", 16, 3, 0, 0);
    rlink(h, 64, 2, 0);
    pin(h, "empty_region", 80);

    /* edits: pasted over, pasted rippling, cut-pasted, steps inserted and
     * removed song-wide, a range cleared song-wide, a track taken out */
    h = project();
    rlink(h, 0, 1, 0); keyf(h, "song_link", "%d %d %d", 0, 0, 0, 0); key(h, "song_link_done", "");
    rlink(h, 16, 2, 1);
    rlink(h, 32, 1, 1); keyf(h, "song_unique", "%d", 32, 0, 0, 0);
    keyf(h, "song_paste", "%d %d %d %d", 0, 64, 0, 0);
    keyf(h, "song_paste", "%d %d %d %d", 32, 16, 1, 0);
    keyf(h, "song_paste", "%d %d %d %d", 16, 112, 0, 1);
    keyf(h, "song_ins", "%d %d %d", -1, 8, 4, 0);
    keyf(h, "song_rm", "%d %d %d", -1, 40, 4, 0);
    keyf(h, "song_clr", "%d %d %d", -1, 70, 74, 0);
    keyf(h, "song_out", "%d %d", 0, 0, 0, 0);
    pin(h, "edits", 144);

    printf(g_fail ? "FAIL: %d song golden(s) differ\n" : "song goldens: all held\n", g_fail);
    golden_root_rm();
    return g_fail ? 1 : 0;
}
