/* tests/test_song_linked_edits.c — song-wide edits around linked regions:
 * bars inserted or removed on every track move the song-wide regions with
 * their entries (a region across the edit becomes two, the second its own
 * region, its entries keeping their phase); a link onto several tracks'
 * copies checks the splits of all of them together (queue room is shared),
 * all or nothing; and Record refuses on a track playing a link (its take
 * would write through into the Session clip). */
#include "song_test_util.h"

static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
    hx_set_param(h, "song_link_done", "");
}
static int sr_at(seq8_instance_t *I, uint32_t start) {
    for (int k = 0; k < I->song.sr_n; k++) if (I->song.sr[k].start == start) return k;
    return -1;
}
static int rg_at(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++) if (I->song.rg[t][i].start == start) return i;
    return -1;
}
/* region k is [start, start+len) and holds exactly `tracks` */
static void expect_sr(seq8_instance_t *I, uint32_t start, uint32_t len, uint8_t tracks, const char *what) {
    char m[160];
    const int k = sr_at(I, start);
    snprintf(m, sizeof m, "%s: region at %u: %s len %u tracks %02x (want len %u tracks %02x)", what, start,
             k >= 0 ? "found" : "MISSING", k >= 0 ? I->song.sr[k].len : 0, k >= 0 ? I->song.sr[k].tracks : 0, len, tracks);
    HX_ASSERT(k >= 0 && I->song.sr[k].len == len && I->song.sr[k].tracks == tracks, m);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_t *s = &I->song;

    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 62);
    song_note(h, 1, 2, 0, 64);
    song_note(h, 2, 0, 0, 70);

    /* ---- inserted / removed bars move the regions with their entries ---- */
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");   /* [0,16) tracks 1, 2 */
    link1(h, 32, 1, 2);                                                               /* [32,48) track 1 */
    const int idA = s->sr[0].id, idB = s->sr[1].id;
    hx_set_param(h, "song_ins", "-1 0 16");
    HX_ASSERT(s->sr_n == 2, "an insert dissolved a region");
    expect_sr(I, 16, 16, 0x06, "moved by the insert");
    expect_sr(I, 48, 16, 0x02, "the later one moved too");
    HX_ASSERT(s->sr[0].id == idA && s->sr[1].id == idB, "the ids changed");
    hx_set_param(h, "song_rm", "-1 0 16");
    expect_sr(I, 0, 16, 0x06, "back after the removal");
    expect_sr(I, 32, 16, 0x02, "the later one back");

    /* an insert inside a region: two regions, the second after the gap,
     * its entries carrying the phase on */
    hx_set_param(h, "song_ins", "-1 8 4");
    HX_ASSERT(s->sr_n == 3, "an insert inside a region did not split it");
    expect_sr(I, 0, 8, 0x06, "the first half");
    expect_sr(I, 12, 8, 0x06, "the second half, after the gap");
    HX_ASSERT(s->sr[sr_at(I, 12)].id != idA && s->sr[sr_at(I, 0)].id == idA, "the second half is a region of its own");
    { const int i = rg_at(I, 1, 12);
      HX_ASSERT(i >= 0 && SONG_RG_LINKED(&s->rg[1][i]) && s->rg[1][i].off == 8 && s->rg[1][i].id == s->sr[sr_at(I, 12)].id,
                "the second half's entry: a link 8 steps into its clip"); }
    expect_sr(I, 36, 16, 0x02, "the region after moved by the insert");
    /* removing bars across a whole region's middle: two regions meeting at the cut */
    hx_set_param(h, "song_rm", "-1 40 4");
    expect_sr(I, 36, 4, 0x02, "before the cut");
    expect_sr(I, 40, 8, 0x02, "after the cut");
    { const int i = rg_at(I, 1, 40);
      HX_ASSERT(i >= 0 && s->rg[1][i].off == 8, "the part after the cut keeps its phase"); }
    /* removing a range holding a whole region drops it; one it cuts shrinks */
    { const int n = s->sr_n;
      hx_set_param(h, "song_rm", "-1 14 26");                /* [14,40): the tail of [12,20) and all of [36,40) */
      HX_ASSERT(s->sr_n == n - 1, "a removed region stayed");
      expect_sr(I, 12, 2, 0x06, "a region the removal cut");
      expect_sr(I, 14, 8, 0x02, "the region after, moved back"); }
    /* a split when the table is full: refused whole */
    {
        hx_set_param(h, "song_clear", "");
        song_note(h, 3, 0, 0, 66); song_note(h, 4, 0, 0, 67);
        for (int k = 0; k < SONG_SR_MAX; k++) link1(h, 16 * k, 1 + (k & 3), 0);   /* 32 a track: room in each */
        HX_ASSERT(s->sr_n == SONG_SR_MAX, "control: the table is full");
        const uint32_t seq = s->job_seq;
        hx_set_param(h, "song_ins", "-1 8 4");
        HX_ASSERT(s->job_err == SONG_JOB_REGIONS && s->job_seq != seq, "a split with the table full was not refused");
        HX_ASSERT(s->sr[0].start == 0 && s->sr[0].len == 16 && s->sr[1].start == 16, "a refused insert changed something");
        hx_set_param(h, "song_ins", "-1 16 4");               /* on a boundary: nothing to split */
        HX_ASSERT(s->sr_n == SONG_SR_MAX && s->sr[1].start == 20, "an insert between regions was refused");
    }

    /* ---- a link onto several tracks' copies: their splits checked together ---- */
    {
        hx_set_param(h, "song_clear", "");
        hx_set_param(h, "t2_c0_length", "16");
        song_put(h, 1, 0, 1000, 64, 1);
        song_put(h, 2, 0, 1000, 64, 1);
        for (int k = 0; k < 400 && s->job_head != s->job_tail; k++) hx_render(h, 1);
        HX_ASSERT(s->rg_n[1] == 1 && s->rg_n[2] == 1, "setup: a long copy on tracks 1 and 2");
        /* the queue with one slot left: each split alone fits, the two do not */
        while ((uint8_t)(s->job_head - s->job_tail) < SONG_JOBS - 1) {
            song_job_t *j = &s->job[s->job_head % SONG_JOBS];
            memset(j, 0, sizeof *j);
            j->kind = SONG_JOB_DONE; j->t = 7;
            s->job_head++;
        }
        const uint32_t seq = s->job_seq;
        hx_set_param(h, "song_link_row", "1016 0");
        HX_ASSERT(s->job_err == SONG_JOB_QUEUE && s->job_seq != seq, "two splits into one queue slot were not refused");
        HX_ASSERT(s->sr_n == 0 && s->rg_n[1] == 1 && s->rg_n[2] == 1, "a refused link changed something");
        HX_ASSERT(s->rg[1][0].len == 64 && s->rg[2][0].len == 64, "a refused link cut a copy");
        for (int k = 0; k < 400 && s->job_head != s->job_tail; k++) hx_render(h, 1);
        hx_set_param(h, "song_link_row", "1016 0");            /* control: with room, it lands */
        HX_ASSERT(s->sr_n == 1 && s->rg_n[1] == 3 && s->rg_n[2] == 3, "control: the link with room");
        for (int t = 1; t <= 2; t++)
            for (int i = 1; i < s->rg_n[t]; i++)
                HX_ASSERT(s->rg[t][i - 1].start + s->rg[t][i - 1].len <= s->rg[t][i].start, "regions overlap");
        for (int k = 0; k < 400 && s->job_head != s->job_tail; k++) hx_render(h, 1);
    }

    /* ---- Record refuses on a track playing a link ---- */
    {
        hx_set_param(h, "song_clear", "");
        link1(h, 0, 1, 0);
        hx_set_param(h, "song_rglen", "1 0 64");
        song_put(h, 2, 0, 0, 64, 1);                          /* a copy: Record works there */
        song_play_from(h, 0);
        song_run_to(h, song_now(h) + 4 * TICKS_PER_STEP);
        const uint32_t rs = s->rec_seq;
        hx_set_param(h, "t1_recording", "1");
        HX_ASSERT(!I->tracks[1].recording && s->rec_err == SONG_JOB_LINKED && s->rec_seq != rs,
                  "Record armed on a linked track");
        {
            char out[64];
            HX_ASSERT(song_get_param(I, "song_ms", out, sizeof out) > 0, "song_ms");
            int ev, full, rec, rev, rseq, rerr;
            HX_ASSERT(sscanf(out, "%d %d %d %d %d %d", &ev, &full, &rec, &rev, &rseq, &rerr) == 6 && rerr == SONG_JOB_LINKED,
                      "the refusal is not in the readback");
        }
        hx_set_param(h, "t2_recording", "1");
        HX_ASSERT(I->tracks[2].recording, "Record refused on a copy");
        hx_set_param(h, "t2_recording", "0");
        hx_set_param(h, "transport", "stop");
        song_flush(h);
        hx_set_param(h, "t1_recording", "1");                 /* off the song: as ever */
        HX_ASSERT(I->tracks[1].recording, "Record refused with no song running");
        hx_set_param(h, "t1_recording", "0");
    }

    hx_destroy(h);
    printf("PASS: song-wide edits around links: shift, shared split check, Record refused\n");
    return 0;
}
