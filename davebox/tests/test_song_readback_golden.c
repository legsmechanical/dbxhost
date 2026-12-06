/* tests/test_song_readback_golden.c — the engine→UI contract of Song mode,
 * pinned for the refactor: one script of every song key the UI sends (each
 * edit with its Undo and Redo, the refusals, the transport), and after every
 * step every song read-back the UI reads — song_digest, song_sr, song_rg_<t>,
 * song_rgx_<t>, song_cs, song_ms, song_pa, song_comps, song_pos and
 * song_src_<t>_<c> for each hidden row in use — written to
 * tests/goldens/song/readback.txt.
 *
 * song_digest's three counters (rev, job_seq, ud_seq) are written as how far
 * each moved in that step: the UI only ever compares them with what it last
 * saw, so a refactor may number them differently but must move them in the
 * same steps. Everything else is written as the engine answers it.
 *
 * Not in it: song_take and song_au_bake (they write files off the audio
 * thread; test_song_take*.c and test_song_combine_audio*.c pin them).
 * UPDATE_GOLDENS=1 rewrites the golden: read the diff before committing. */
#include "song_golden_util.h"

static char g_out[SONG_BLOB_MAX];
static size_t g_o;
static unsigned g_rev, g_jseq, g_udseq;
static void out(const char *fmt, const char *a, const char *b) {
    g_o += (size_t)snprintf(g_out + g_o, sizeof g_out - g_o, fmt, a, b);
    HX_ASSERT(g_o < sizeof g_out - 1024, "the read-back golden did not fit");
}
static void rd(hx_t *h, const char *k, char *buf, int n) {
    buf[0] = 0;
    const int r = hx_get_param(h, k, buf, n);
    if (r < 0) snprintf(buf, (size_t)n, "<%d>", r);
}
static void dump(hx_t *h, const char *what) {
    static char b[65536];
    char k[48], line[128];
    out("## %s%s\n", what, "");
    rd(h, "song_digest", b, sizeof b);
    {
        unsigned rev, len, a, z, jseq, udseq;
        int ls, lo, jobs, jerr, owner;
        if (sscanf(b, "%u %u %d %d %u %u %d %d %u %u %d", &rev, &len, &ls, &lo, &a, &z, &jobs, &jerr, &jseq, &udseq, &owner) == 11) {
            snprintf(line, sizeof line, "rev+%u len %u loop %d %d %u %u jobs %d err %d jseq+%u udseq+%u owner %d",
                     rev - g_rev, len, ls, lo, a, z, jobs, jerr, jseq - g_jseq, udseq - g_udseq, owner);
            g_rev = rev; g_jseq = jseq; g_udseq = udseq;
            out("digest %s%s\n", line, "");
        } else out("digest ?%s%s\n", b, "");
    }
    rd(h, "song_sr", b, sizeof b);    out("sr %s%s\n", b, "");
    for (int t = 0; t < NUM_TRACKS; t++) {
        snprintf(k, sizeof k, "song_rg_%d", t);  rd(h, k, b, sizeof b);
        if (strcmp(b, "0|")) { snprintf(line, sizeof line, "rg%d ", t); out("%s%s\n", line, b); }
        snprintf(k, sizeof k, "song_rgx_%d", t); rd(h, k, b, sizeof b);
        if (strcmp(b, "0|")) { snprintf(line, sizeof line, "rgx%d ", t); out("%s%s\n", line, b); }
        static song_rb_entry_t e[SONG_RB_MAX];
        const int ne = song_entries(h, t, e);
        for (int i = 0; i < ne; i++) {
            const int c = CLIP_HID0 + e[i].row;
            if (e[i].slot >= 0) continue;
            snprintf(k, sizeof k, "song_src_%d_%d", t, c); rd(h, k, b, sizeof b);
            snprintf(line, sizeof line, "src %d %d ", t, c); out("%s%s\n", line, b);
        }
    }
    rd(h, "song_cs", b, sizeof b);    out("cs %s%s\n", b, "");
    rd(h, "song_ms", b, sizeof b);    out("ms %s%s\n", b, "");
    rd(h, "song_pa", b, sizeof b);    out("pa %s%s\n", b, "");
    rd(h, "song_comps", b, sizeof b); out("comps %s%s\n", b, "");
    rd(h, "song_pos", b, sizeof b);   out("pos %s%s\n", b, "");
}
/* one key, its jobs run out, then everything read back */
static void step(hx_t *h, const char *k, const char *v) {
    char w[256];
    hx_set_param(h, k, v);
    wait_jobs(h);
    snprintf(w, sizeof w, "%s %s", k, v);
    dump(h, w);
}
static void stepf(hx_t *h, const char *k, const char *fmt, int a, int b, int c, int d) {
    char v[96];
    snprintf(v, sizeof v, fmt, a, b, c, d);
    step(h, k, v);
}
static void undo_redo(hx_t *h) { step(h, "song_undo", ""); step(h, "song_redo", ""); }
static void blocks(hx_t *h, int n, const char *what) {
    for (int i = 0; i < n; i++) blk(h);
    dump(h, what);
}

int main(void) {
    golden_root("song_readback");
    hx_t *h = project();
    audio_track(h);
    dump(h, "(the project, no song)");

    /* a region made by a held step: links grow it, then the step is let go */
    step(h, "song_link", "0 1 0");
    step(h, "song_link", "0 2 0");
    step(h, "song_link", "0 0 0");
    step(h, "song_link_done", "");
    undo_redo(h);
    /* refusals: an empty slot, past the song's end, an empty row */
    step(h, "song_link", "16 3 5");
    step(h, "song_link", "999999 1 0");
    step(h, "song_link_row", "16 7");
    /* a row of every slot 1, made longer and shorter */
    step(h, "song_link_row", "32 0");
    step(h, "song_link_done", "");
    step(h, "song_len", "32 24");
    step(h, "song_len", "32 20");
    undo_redo(h);
    step(h, "song_len", "0 8");
    /* an Audio region */
    step(h, "song_link", "64 4 0");
    step(h, "song_link_done", "");
    step(h, "song_color", "32 9");
    step(h, "song_color", "32 0");
    undo_redo(h);
    /* Make unique, split, paste (over, rippling, cut) */
    step(h, "song_unique", "0");
    undo_redo(h);
    step(h, "song_split", "4");
    undo_redo(h);
    step(h, "song_split", "0");
    step(h, "song_paste", "32 96 0 0");
    step(h, "song_paste", "0 64 1 0");
    step(h, "song_paste", "100 140 0 1");
    step(h, "song_undo", ""); step(h, "song_undo", ""); step(h, "song_undo", "");
    step(h, "song_redo", ""); step(h, "song_redo", ""); step(h, "song_redo", "");
    /* an empty unique region, a track given an empty clip there, an Audio
     * track refused one, a track taken out of a region */
    step(h, "song_new", "200 16");
    step(h, "song_blank", "200 3");
    step(h, "song_blank", "200 4");
    undo_redo(h);
    step(h, "song_new", "201 4");
    step(h, "song_out", "0 2");
    step(h, "song_undo", "");
    /* song-wide clear, insert, remove */
    step(h, "song_clr", "-1 4 12");
    undo_redo(h);
    step(h, "song_ins", "-1 16 8");
    step(h, "song_rm", "-1 16 8");
    undo_redo(h);
    /* Combine: refused across nothing, then two regions made one */
    step(h, "song_combine", "-1 -1");
    step(h, "song_combine", "0 32");
    undo_redo(h);
    /* the song loop */
    step(h, "song_loop", "0 32");
    step(h, "song_loop_on", "1");
    step(h, "song_loop_on", "0");
    step(h, "song_loop_clear", "");
    step(h, "song_loop_on", "1");
    /* the region clip editor */
    step(h, "song_aud", "0 16");
    {
        song_rb_region_t w;
        HX_ASSERT(song_region_at(h, 0, &w) >= 0, "a region at step 0");
        stepf(h, "song_edit", "%d %d", 1, w.id, 0, 0);
    }
    step(h, "song_edit", "1 0");
    step(h, "song_aud", "-1");
    /* the transport: playing, a jump, a lane point and a mute recorded,
     * edits refused while it plays, back on the song, stopped */
    step(h, "song_rec", "1");
    step(h, "song_play", "0");
    blocks(h, 200, "(200 blocks)");
    step(h, "song_jump", "32");
    blocks(h, 400, "(400 blocks)");
    step(h, "song_pa_rec", "0:master_fx:fx1:cutoff 2000");
    step(h, "t2_mute", "1");
    step(h, "song_unique", "32");
    step(h, "song_undo", "");
    step(h, "song_back", "1");
    blocks(h, 200, "(200 blocks)");
    step(h, "transport", "stop");
    step(h, "song_rec", "0");
    step(h, "song_pa_rest", "0:master_fx:fx1:cutoff 300 1");
    step(h, "song_pa_rest", "0:master_fx:fx1:cutoff 400");
    /* the Undo button gone to something else; then nothing to undo */
    step(h, "song_undo_drop", "");
    step(h, "song_undo", "");
    step(h, "song_redo", "");
    step(h, "song_clear", "");

    golden("readback", "txt", g_out);
    hx_destroy(h);
    golden_root_rm();
    printf(g_fail ? "FAIL: the song read-back golden differs\n" : "song read-back golden: held\n");
    return g_fail ? 1 : 0;
}
