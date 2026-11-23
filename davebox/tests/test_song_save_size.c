/* tests/test_song_save_size.c — a realistic song with every section unique fits
 * the save and loads through the key index, never the per-key file search. */
#include "s8_common.h"

static char big[SEQ8_STATE_MAX];

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    s8_own_rows(h, SONG_MAX_SECTIONS);
    /* 8 tracks x 64 sections x 256 notes */
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int r = 0; r < SONG_MAX_SECTIONS; r++) {
            clip_t *cl = &inst->tracks[t].clips[CLIP_HID0 + r];
            for (int i = 0; i < 256; i++) {
                note_t *n = &cl->notes[i];
                memset(n, 0, sizeof *n);
                n->tick = (uint32_t)i * TICKS_PER_STEP; n->pitch = (uint8_t)(40 + i % 40);
                n->vel = 100; n->gate = 12; n->active = 1;
            }
            cl->note_count = 256;
            cl->length = 256;
        }
    FILE *fp = fmemopen(big, sizeof big, "w");
    HX_ASSERT(fp, "fmemopen");
    seq8_do_serialize(inst, fp);
    long n = ftell(fp);
    fclose(fp);
    HX_ASSERT(n > (long)(1u << 20), "the fixture must be past the OLD 1 MB limit to test the new one");
    HX_ASSERT(n < (long)sizeof(inst->state_buf) - 1, "a realistic full song does not fit");
    big[n] = '\0';
    HX_ASSERT(!save_keys_over(big), "it is over the key limit");
    printf("  full song: %ld bytes\n", n);

    hx_destroy(h);
    hx_t *g = hx_create(NULL);
    seq8_instance_t *in2 = (seq8_instance_t *)g->inst;
    char path[128];
    snprintf(path, sizeof path, "/tmp/hx_s8size_%d.json", (int)getpid());
    FILE *f = fopen(path, "w");
    HX_ASSERT(f && fwrite(big, 1, (size_t)n, f) == (size_t)n, "scratch write");
    fclose(f);
    snprintf(in2->state_path, sizeof in2->state_path, "%s", path);
    jidx_fallbacks = 0;
    seq8_load_state(in2);
    remove(path);
    HX_ASSERT(jidx_fallbacks == 0, "a lookup fell back to searching the whole file");
    HX_ASSERT(in2->song.count == SONG_MAX_SECTIONS, "sections");
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int r = 0; r < SONG_MAX_SECTIONS; r++) {
            const clip_t *cl = &in2->tracks[t].clips[CLIP_HID0 + r];
            int live = 0;
            for (int i = 0; i < cl->note_count; i++) if (cl->notes[i].active) live++;
            HX_ASSERT(live == 256 && cl->length == 256, "a hidden clip came back short");
        }
    hx_destroy(g);
    printf("PASS: a full unique song saves and loads\n");
    return 0;
}
