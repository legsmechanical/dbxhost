/* tests/test_song_store.c — the section store: insert, delete, move, clear, and
 * the loop range moving WITH its sections through the one remap hook. */
#include "song_test_util.h"

static song_t *S_;
static void expect_scenes(const char *want, const char *what) {
    char got[128]; int n = 0;
    got[0] = 0;
    for (int i = 0; i < S_->count; i++) n += snprintf(got + n, sizeof got - n, "%d ", S_->sec[i].scene);
    if (strcmp(got, want)) { fprintf(stderr, "FAIL: %s: scenes '%s', want '%s'\n", what, got, want); exit(1); }
}
static void expect_loop(int set, int a, int b, const char *what) {
    if (S_->loop_set != set || (set && (S_->loop_a != a || S_->loop_b != b))) {
        fprintf(stderr, "FAIL: %s: loop set=%d %d..%d, want set=%d %d..%d\n", what, S_->loop_set, S_->loop_a, S_->loop_b, set, a, b);
        exit(1);
    }
}
static void set_loop(int a, int b) { S_->loop_set = 1; S_->loop_on = 1; S_->loop_a = (uint8_t)a; S_->loop_b = (uint8_t)b; }

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    S_ = &inst->song;
    char b[1024];

    HX_ASSERT(S_->count == 0, "a new instance has no song");
    song_fill(h, 4);
    expect_scenes("0 1 2 3 ", "append");
    HX_ASSERT(S_->sec[2].cell[5] == SONG_CELL_FOLLOW && S_->sec[2].bars == 0 && S_->sec[2].uniq == 0, "defaults");

    /* a scene write on a filled section resets its per-track picks */
    song_setp(h, "song_c1_3", "9");
    HX_ASSERT(S_->sec[1].cell[3] == 9, "cell override");
    song_setp(h, "song_c1_3", "x");
    HX_ASSERT(S_->sec[1].cell[3] == SONG_CELL_FOLLOW, "x = follow the scene");
    song_setp(h, "song_c1_3", "9");
    song_setp(h, "song_s1", "7");
    HX_ASSERT(S_->sec[1].scene == 7 && S_->sec[1].cell[3] == SONG_CELL_FOLLOW, "a scene assign resets the picks");
    song_setp(h, "song_s1", "1");

    /* insert: a copy, before the index */
    S_->sec[2].bars = 4;
    song_setp(h, "song_ins1", "2");
    expect_scenes("0 2 1 2 3 ", "insert copy before 1");
    HX_ASSERT(S_->sec[1].bars == 4, "the copy carries the length");
    HX_ASSERT(S_->sel == 1, "the insert is selected");
    /* insert after = index + 1, at the very end too */
    song_setp(h, "song_ins5", "0");
    expect_scenes("0 2 1 2 3 0 ", "append a copy");

    /* delete closes the gap */
    song_setp(h, "song_del1", "");
    expect_scenes("0 1 2 3 0 ", "delete");
    song_setp(h, "song_del4", "");
    expect_scenes("0 1 2 3 ", "delete last");
    HX_ASSERT(S_->sel < S_->count, "sel stays on a section");

    /* move: lands before `to`, in the original indexing */
    song_setp(h, "song_mv0", "3");
    expect_scenes("1 2 0 3 ", "move forward");
    HX_ASSERT(S_->sel == 2, "the moved section is selected");
    song_setp(h, "song_mv3", "0");
    expect_scenes("3 1 2 0 ", "move back");
    song_setp(h, "song_mv1", "4");
    expect_scenes("3 2 0 1 ", "move to the end");
    uint32_t rev = S_->rev;
    song_setp(h, "song_mv1", "2");
    expect_scenes("3 2 0 1 ", "move onto itself");
    HX_ASSERT(S_->rev != rev, "a no-op move still answers the mirror");

    /* ---- the loop moves with its sections ---- */
    song_setp(h, "song_clear", "");
    HX_ASSERT(S_->count == 0, "clear");
    song_fill(h, 8);
    set_loop(2, 5);
    song_setp(h, "song_ins0", "7");  expect_loop(1, 3, 6, "insert before the loop shifts it");
    song_setp(h, "song_ins4", "7");  expect_loop(1, 3, 7, "insert inside grows it");
    song_setp(h, "song_ins8", "7");  expect_loop(1, 3, 7, "insert right after it leaves it");
    song_setp(h, "song_del0", "");   expect_loop(1, 2, 6, "delete before shifts it");
    song_setp(h, "song_del3", "");   expect_loop(1, 2, 5, "delete inside shrinks it");
    song_setp(h, "song_b3", "8");    expect_loop(1, 2, 5, "a length change keeps the range");
    /* move: in -> in keeps, out -> in grows, in -> out shrinks */
    song_setp(h, "song_mv3", "5");   expect_loop(1, 2, 5, "moved within the loop");
    song_setp(h, "song_mv0", "4");   expect_loop(1, 1, 5, "moved in from before");
    song_setp(h, "song_mv2", "0");   expect_loop(1, 2, 5, "moved out to before");
    song_setp(h, "song_mv3", "8");   expect_loop(1, 2, 4, "moved out to after");
    /* a one-section loop follows its section */
    set_loop(3, 3);
    song_setp(h, "song_mv3", "1");   expect_loop(1, 1, 1, "a one-section loop follows it");
    /* deleting every member drops the loop */
    set_loop(1, 2);
    song_setp(h, "song_del2", "");   expect_loop(1, 1, 1, "shrunk to one");
    song_setp(h, "song_del1", "");   expect_loop(0, 0, 0, "the last member deleted");
    HX_ASSERT(!S_->loop_on, "and it is off");

    /* the cap */
    song_setp(h, "song_clear", "");
    song_fill(h, 64);
    HX_ASSERT(S_->count == 64, "fills to 64");
    song_setp(h, "song_s64", "1");
    song_setp(h, "song_ins3", "2");
    HX_ASSERT(S_->count == 64, "a 65th is refused");
    HX_ASSERT(S_->sec[3].scene == 3, "the refusal changed nothing");
    song_setp(h, "song_mv0", "64");
    HX_ASSERT(S_->sec[63].scene == 0 && S_->count == 64, "move is allowed at the cap");

    /* readback */
    song_setp(h, "song_clear", "");
    song_fill(h, 17);
    song_setp(h, "song_c16_2", "5");
    song_setp(h, "song_sel", "16");
    HX_ASSERT(S_->sel == 16, "song_sel");
    song_setp(h, "song_sel", "17");
    HX_ASSERT(S_->sel == 16, "song_sel past the end is refused");
    int n = hx_get_param(h, "song_digest", b, sizeof b);
    HX_ASSERT(n > 0, "digest");
    { unsigned rv; int c, s, ls, lo, a, bb;
      HX_ASSERT(sscanf(b, "%u %d %d %d %d %d %d|", &rv, &c, &s, &ls, &lo, &a, &bb) == 7 && c == 17 && s == 16, "digest fields"); }
    hx_get_param(h, "song_page_1", b, sizeof b);
    HX_ASSERT(!strcmp(b, "0:0:0:x.x.5.x.x.x.x.x;"), "page 1 holds section 17");
    hx_get_param(h, "song_page_0", b, sizeof b);
    HX_ASSERT(!strncmp(b, "0:0:0:x.x.x.x.x.x.x.x;1:0:0:", 28), "page 0");
    hx_get_param(h, "song_page_3", b, sizeof b);
    HX_ASSERT(b[0] == 0, "an empty page reads empty");

    /* the auto length: the longest sounding clip, rounded up to bars */
    song_setp(h, "song_clear", "");
    hx_get_param(h, "song_digest", b, sizeof b);
    HX_ASSERT(!strncmp(strchr(b, '|'), "|1.1.1.1.1.1.1.1.1.1.1.1.1.1.1.1|", 33), "an empty scene is one bar");
    hx_set_param(h, "t1_c2_step_0_toggle", "60 100");
    hx_set_param(h, "t1_c2_clip_length", "24");
    {
        clip_t *cl = &inst->tracks[1].clips[2];
        cl->length = 24;
    }
    hx_get_param(h, "song_digest", b, sizeof b);
    HX_ASSERT(!strncmp(strchr(b, '|'), "|1.1.1.1.1.1.1.1.1.1.1.1.1.1.1.1|", 33), "a scene no section uses is not measured");
    song_setp(h, "song_s0", "2");
    hx_get_param(h, "song_digest", b, sizeof b);
    HX_ASSERT(!strncmp(strchr(b, '|'), "|1.1.2.1.1.1.1.1.1.1.1.1.1.1.1.1|", 33), "24 steps round up to 2 bars");
    song_setp(h, "scene_bars_2", "7");
    hx_get_param(h, "song_digest", b, sizeof b);
    HX_ASSERT(!strncmp(strchr(b, '|'), "|1.1.7.1.1.1.1.1.1.1.1.1.1.1.1.1|", 33), "a set scene length wins");

    hx_destroy(h);
    printf("PASS: song store — insert / delete / move / cap, the loop moves with its sections\n");
    return 0;
}
