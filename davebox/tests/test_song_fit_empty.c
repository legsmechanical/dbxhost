/* tests/test_song_fit_empty.c — the region clip editor's switch to an EMPTY
 * clip (song_link "start t c 1", Josh 2026-12-02: "default length for newly
 * created clip should be region length when created via song clip edit"):
 * the clip a region gets takes the region's length — a linked region's
 * Session clip itself, a unique region's copy (and not the Session clip it
 * was copied from) — on a melodic and a drum track (every lane); in the
 * clip's own steps (its resolution); clamped to what a clip holds; a linked
 * Session clip only while it is as a fresh one is (not sized by the user, no
 * other region linking it); the playing clip's playheads left alone when
 * another clip is fitted; a drum clip short of lanes refused whole (linked)
 * or waited for (a copy); a clip with content, and the plain 3-field link,
 * keep their own length. */
#include "song_test_util.h"

static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 8000, 0) >= 0, "the jobs never finished");
}
/* the region starting at step start (its index in song_sr, *w a copy), or -1 */
static int sr_at(hx_t *h, uint32_t start, song_rb_region_t *w) {
    static song_rb_region_t l[SONG_RB_MAX];
    const int n = song_regions(h, l);
    for (int k = 0; k < n && k < SONG_RB_MAX; k++) if (l[k].start == start) { if (w) *w = l[k]; return k; }
    return -1;
}
/* the length of every lane of track t's drum clip c, or -1 if they differ */
static int lanes_len(seq8_instance_t *I, int t, int c) {
    const drum_clip_t *dc = I->tracks[t].drum_clips[c];
    if (!dc) return -2;
    const int n = dl_r(dc, 0)->clip.length;
    for (int l = 1; l < DRUM_LANES; l++) if (dl_r(dc, l)->clip.length != n) return -1;
    return n;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);

    /* track 1: clip 0 one bar of content, clip 1 empty; track 2 a drum track,
     * clip 0 with a hit, clip 1 empty; track 3 clip 0 content, clip 1 empty */
    song_note(h, 1, 0, 0, 60);
    song_note(h, 3, 0, 0, 64);
    hx_set_param(h, "t2_pad_mode", "1");
    hx_set_param(h, "t2_l0_note_add", "0 100 24");
    HX_ASSERT(I->tracks[1].clips[1].length == 16, "control: an empty clip's own length");

    /* a 3-bar linked region at 0 (tracks 1 and 2), a 3-bar one at 64 for Make unique */
    hx_set_param(h, "song_link", "0 1 0"); hx_set_param(h, "song_link", "0 2 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 48");
    {
        static song_rb_region_t l[SONG_RB_MAX];
        const int n = song_regions(h, l);
        HX_ASSERT(n == 1 && l[0].len == 48, "setup: the linked region");
    }

    /* ---- the plain link of an empty clip: refused, nothing changed ---- */
    hx_set_param(h, "song_link", "0 1 1");
    HX_ASSERT(song_dg(h).err == SONG_JOB_EMPTY && I->tracks[1].clips[1].length == 16, "the 3-field link took an empty clip");

    /* ---- linked: the Session clip itself takes the region's length ---- */
    hx_set_param(h, "song_link", "0 1 1 1");
    {
        song_rb_entry_t e;
        const int i = song_entry_at(h, 1, 0, &e);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && i >= 0 && e.slot == 1, "setup: linked to the empty clip");
    }
    HX_ASSERT(I->tracks[1].clips[1].length == 48, "a linked empty clip did not take the region's length");
    hx_set_param(h, "t1_c1_length", "20");                 /* from there, any clip's length */
    HX_ASSERT(I->tracks[1].clips[1].length == 20, "its length could not be changed");

    /* ---- linked, a drum track: every lane ---- */
    hx_set_param(h, "song_link", "0 2 1 1");
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "setup: the drum track linked");
    HX_ASSERT(lanes_len(I, 2, 1) == 48, "a drum clip's lanes did not take the region's length");

    /* ---- the playing clip's playheads: another clip's fit leaves them ---- */
    {
        I->tracks[2].active_clip = 0;
        /* (past the fitted clip's 48 steps: a fit that took them for its own
         * would put them back to its start) */
        for (int l = 0; l < DRUM_LANES; l++) I->tracks[2].drum_current_step[l] = 50;
        I->tracks[1].active_clip = 0; I->tracks[1].current_step = 50;
        hx_set_param(h, "song_link", "0 2 3 1");          /* drum clip 3: fresh, not the playing one */
        hx_set_param(h, "song_link", "0 1 3 1");          /* melodic clip 3 */
        HX_ASSERT(lanes_len(I, 2, 3) == 48 && I->tracks[1].clips[3].length == 48, "setup: clips 3 fitted");
        int moved = 0;
        for (int l = 0; l < DRUM_LANES; l++) moved |= I->tracks[2].drum_current_step[l] != 50;
        HX_ASSERT(!moved, "another clip's fit moved the playing drum clip's lane playheads");
        HX_ASSERT(I->tracks[1].current_step == 50, "another clip's fit moved the playing clip's playhead");
        /* the playing clip itself: a playhead inside the longer clip stays */
        I->tracks[1].active_clip = 5; I->tracks[1].current_step = 7;
        hx_set_param(h, "song_link", "0 1 5 1");
        HX_ASSERT(I->tracks[1].clips[5].length == 48 && I->tracks[1].current_step == 7, "the playing clip's fit moved a playhead inside it");
        I->tracks[1].active_clip = 0;
    }

    /* ---- a linked clip not new to the song keeps its length ---- */
    hx_set_param(h, "t1_c4_length", "20");                /* sized by the user, still empty */
    hx_set_param(h, "song_link", "0 1 4 1");
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK && I->tracks[1].clips[4].length == 20, "a clip the user sized was refit");
    hx_set_param(h, "song_link", "64 1 3"); hx_set_param(h, "song_link_done", "");   /* (refused: empty — a region at 64 first) */
    hx_set_param(h, "song_link", "64 1 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "64 32");
    hx_set_param(h, "song_link", "64 1 3 1");             /* clip 3, already linked at 0 (48) */
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK && I->tracks[1].clips[3].length == 48, "a clip another region links was refit");
    hx_set_param(h, "song_link", "64 1 0 1");
    /* ...nor one at its default length that another region links (a clip
     * emptied after it went in) */
    song_note(h, 4, 0, 0, 67);
    hx_set_param(h, "song_link", "0 4 0");
    song_note(h, 4, 0, 0, 67);                            /* (toggled off: empty again) */
    HX_ASSERT(!song_slot_has_content(I, 4, 0) && I->tracks[4].clips[0].length == 16, "setup: track 5 clip 1 empty, linked at 0");
    hx_set_param(h, "song_link", "64 4 0 1");
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK && I->tracks[4].clips[0].length == 16, "a clip another region links was refit");

    /* ---- a drum clip short of lanes: refused whole, nothing changed ---- */
    {
        lane_blk_t *keep_free = I->lane_free;
        const uint32_t keep_tail = I->lane_ring_tail;
        I->lane_free = NULL; I->lane_ring_tail = I->lane_ring_head;
        static song_rb_region_t l[SONG_RB_MAX];
        song_regions(h, l);
        const int had = l[0].slot[2];
        hx_set_param(h, "song_link", "0 2 5 1");
        song_regions(h, l);
        HX_ASSERT(song_dg(h).err == SONG_JOB_FULL && l[0].slot[2] == had && lanes_len(I, 2, 5) != 48, "a drum clip short of lanes was linked or half fitted");
        I->lane_free = keep_free; I->lane_ring_tail = keep_tail;
    }

    /* ---- a clip with content keeps its own length ---- */
    hx_set_param(h, "song_link", "0 1 0 1");
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK && I->tracks[1].clips[0].length == 16, "a clip with content was refit");

    /* ---- unique: the copy takes it; the Session clip stays as it was ---- */
    hx_set_param(h, "song_link", "128 3 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "128 48");
    hx_set_param(h, "song_unique", "128");
    wait_jobs(h);
    {
        song_rb_region_t w;
        const int k = sr_at(h, 128, &w);
        HX_ASSERT(k >= 0 && (w.flags & SONG_SR_UNIQUE) && w.len == 48, "setup: a unique region");
    }
    hx_set_param(h, "song_link", "128 3 1 1");
    wait_jobs(h);
    {
        song_rb_entry_t e;
        const int i = song_entry_at(h, 3, 128, &e);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && i >= 0 && e.slot < 0, "setup: the copy in");   /* (slot -1: a copy) */
        const clip_t *cp = &I->tracks[3].clips[CLIP_HID0 + e.row];
        char m[96];
        snprintf(m, sizeof m, "the copy's length %u (want 48)", cp->length);
        HX_ASSERT(cp->length == 48, m);
        HX_ASSERT(I->tracks[3].clips[1].length == 16, "the Session clip a copy was made from was refit");
    }
    /* ...and a clip that gains notes between the link and its copy (the copy
     * is a job, built later) keeps its own length: empty when asked, so the
     * plan copies it as it is; written into before the job runs */
    HX_ASSERT(!song_slot_has_content(I, 3, 2), "setup: track 3 clip 2 empty");
    hx_set_param(h, "song_link", "128 3 2 1");
    HX_ASSERT(song_dg(h).jobs != 0, "setup: the copy is still to be built");
    song_note(h, 3, 2, 0, 65);
    HX_ASSERT(song_slot_has_content(I, 3, 2) && I->tracks[3].clips[2].length == 16, "setup: notes in, its own length");
    wait_jobs(h);
    {
        song_rb_entry_t e;
        const int i = song_entry_at(h, 3, 128, &e);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && i >= 0, "setup: the second copy in");
        const clip_t *cp = &I->tracks[3].clips[CLIP_HID0 + e.row];
        char m[96];
        snprintf(m, sizeof m, "a copy with content was refit: length %u notes %u", cp->length, cp->note_count);
        HX_ASSERT(cp->note_count && cp->length == 16, m);
    }
    /* ...a drum track's copy, every lane, from a clip never touched (its
     * Session clip stays as it was) */
    HX_ASSERT(lanes_len(I, 2, 6) != 48, "setup: drum clip 6 untouched");
    hx_set_param(h, "song_link", "128 2 6 1");
    wait_jobs(h);
    {
        song_rb_entry_t e;
        const int i = song_entry_at(h, 2, 128, &e);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && i >= 0 && e.slot < 0, "setup: the drum copy in");
        HX_ASSERT(lanes_len(I, 2, CLIP_HID0 + e.row) == 48, "a drum copy's lanes did not take the region's length");
        HX_ASSERT(I->tracks[2].clips[6].length == 16 && (lanes_len(I, 2, 6) == 16 || lanes_len(I, 2, 6) == -2), "the drum Session clip was refit");
    }
    /* ...a clip at another resolution: in its own steps, so it spans the region
     * (resolution 0: 12 ticks a step, so twice the steps) */
    hx_set_param(h, "t3_c3_resolution", "0");
    HX_ASSERT(I->tracks[3].clips[3].ticks_per_step == 12, "setup: resolution");
    hx_set_param(h, "song_link", "128 3 3 1");
    wait_jobs(h);
    {
        song_rb_entry_t e = { 0 };
        const int i = song_entry_at(h, 3, 128, &e);
        const clip_t *cp = &I->tracks[3].clips[CLIP_HID0 + e.row];
        char m[96];
        snprintf(m, sizeof m, "a 12-tick copy: length %u (want 96)", cp->length);
        HX_ASSERT(i >= 0 && cp->length == 96, m);
    }
    /* ...a copy short of lanes waits for them, then takes the length */
    {
        lane_blk_t *keep_free = I->lane_free;
        const uint32_t keep_tail = I->lane_ring_tail;
        HX_ASSERT(lanes_len(I, 2, 7) != 48, "setup: drum clip 7 untouched");
        const int keep_pump = I->lane_pump_inline;
        hx_set_param(h, "song_link", "128 2 7 1");
        I->lane_pump_inline = 0;                        /* (the harness tops the pool up each block) */
        I->lane_free = NULL; I->lane_ring_tail = I->lane_ring_head;
        for (int k = 0; k < 200; k++) hx_render(h, 1);
        HX_ASSERT(song_dg(h).jobs != 0, "a copy short of lanes did not wait");
        I->lane_free = keep_free; I->lane_ring_tail = keep_tail;
        I->lane_pump_inline = keep_pump;
        wait_jobs(h);
        song_rb_entry_t e = { 0 };
        const int i = song_entry_at(h, 2, 128, &e);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && i >= 0 && lanes_len(I, 2, CLIP_HID0 + e.row) == 48, "the waiting copy was not fitted");
    }

    /* ---- clamped to what a clip holds ---- */
    hx_set_param(h, "song_link", "200 1 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "200 400");
    {
        song_rb_region_t w;
        const int k = sr_at(h, 200, &w);
        HX_ASSERT(k >= 0 && w.len == 400, "setup: a 25-bar region");
    }
    hx_set_param(h, "song_link", "200 1 2 1");
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "setup: linked into the long region");
    {
        const clip_t *cl = &I->tracks[1].clips[2];
        char m[96];
        snprintf(m, sizeof m, "a long region's empty clip: length %u, cap %u", cl->length, cl->cap);
        HX_ASSERT(cl->length >= 1 && cl->length == cl->cap - cl->loop_start, m);
    }

    hx_destroy(h);
    printf("PASS: an empty clip the region editor switches to takes the region's length\n");
    return 0;
}
