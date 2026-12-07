/* tests/test_export_long_clip.c — the Ableton export and Export to MIDI
 * render a grown clip whole.
 *
 * Both read the notes the engine renders through tN_cC_export (and
 * _export_cond), which writes them to the export's note file. The render held
 * at most 512 notes a cycle and read step conditions on a 256-step grid, so a
 * clip grown past 256 steps (a Drum -> Melodic conversion, a region's copy)
 * exported cut short, without a word. Checked through the get_param itself:
 *   - a 2,048-step clip of 1,024 notes exports every note, the last included
 *   - a ratchet past step 256 plays as its own step's ratchet
 *   - the _export_cond variant the same
 *   - a 256-step clip still exports as before (control) */
#define SEQ8_DBX_DIR        "/tmp/davebox-tests/export-long-dbx"
#define SEQ8_SET_STATE_ROOT "/tmp/davebox-tests/export-long-sets"

#include "harness.h"
#include <sys/stat.h>

#define RENDER SEQ8_DBX_DIR "/davebox-exports/staging/render.txt"

static char g_file[1 << 22];

/* the note file, parsed: count, and whether a note at (tick, pitch) is in it */
static int read_render(void) {
    FILE *f = fopen(RENDER, "r");
    if (!f) return -1;
    size_t n = fread(g_file, 1, sizeof g_file - 1, f);
    fclose(f);
    g_file[n] = 0;
    int k = 0;
    for (const char *p = g_file; *p; p++) if (*p == ';') k++;
    return k;
}
static int has_note(unsigned tick, int pitch) {
    char want[32];
    snprintf(want, sizeof want, "%u:%d:", tick, pitch);
    for (const char *p = g_file; (p = strstr(p, want)); p++)
        if (p == g_file || p[-1] == ';') return 1;
    return 0;
}
static int count_at(unsigned lo, unsigned hi) {
    int k = 0;
    for (const char *p = g_file; *p; ) {
        unsigned t = (unsigned)strtoul(p, NULL, 10);
        if (t >= lo && t < hi) k++;
        p = strchr(p, ';');
        if (!p) break;
        p++;
    }
    return k;
}

int main(void) {
    mkdir("/tmp/davebox-tests", 0755);
    mkdir(SEQ8_DBX_DIR, 0755);
    mkdir(SEQ8_DBX_DIR "/davebox-exports", 0755);
    mkdir(SEQ8_DBX_DIR "/davebox-exports/staging", 0755);

    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char hdr[128];

    /* control: a 256-step clip */
    hx_set_param(h, "t1_c1_step_5_toggle", "60 100");
    remove(RENDER);
    hx_get_param(h, "t1_c1_export", hdr, sizeof hdr);
    HX_ASSERT(read_render() == 1 && has_note(5u * inst->tracks[1].clips[1].ticks_per_step, 60),
              "control: a 256-step clip exports its note");

    clip_t *cl = &inst->tracks[1].clips[0];
    const uint32_t tps = cl->ticks_per_step;
    HX_ASSERT(clip_grow(cl, 2048), "grew to 2,048 steps");
    hx_set_param(h, "t1_c0_length", "2048");
    for (int s = 0; s < 2048; s += 2)
        clip_insert_note(cl, (uint32_t)s * tps, (uint16_t)(tps / 2), (uint8_t)(60 + (s / 2) % 12), 90);
    clip_build_steps_from_notes(cl);
    cl->step_ratchet[1500] = 3;
    HX_ASSERT(cl->note_count == 1024, "control: 1,024 notes, more than 512");

    remove(RENDER);
    hx_get_param(h, "t1_c0_export", hdr, sizeof hdr);
    unsigned span = 0; int n = 0;
    sscanf(hdr, "%u %d", &span, &n);
    const int k = read_render();
    HX_ASSERT(span == 2048u * tps, "the span is the whole clip");
    HX_ASSERT(n == 1026 && k == n, "every note exported: 1,024 + the ratchet's 2 extra hits");
    HX_ASSERT(has_note(2046u * tps, 60 + 1023 % 12), "the last note, at step 2,046, is in it");
    HX_ASSERT(count_at(1500u * tps, 1501u * tps) == 3, "the ratchet at step 1,500 plays 3 hits");
    HX_ASSERT(count_at(1500u % 256u * tps, (1500u % 256u + 1u) * tps) == 1,
              "...on its own step, not on step 1,500 mod 256");

    remove(RENDER);
    hx_get_param(h, "t1_c0_export_cond", hdr, sizeof hdr);
    sscanf(hdr, "%u %d", &span, &n);
    HX_ASSERT(n == 1026 && read_render() == n, "the Apply-Conductor export the same");

    /* with a MIDI delay: each note's echo too (the delay and same-pitch merge
     * stages past 512 notes) */
    hx_set_param(h, "t1_c0_pfx_set", "delay_level 127");
    hx_set_param(h, "t1_c0_pfx_set", "delay_repeats 1");
    hx_set_param(h, "t1_c0_pfx_set", "delay_retrig 0");
    remove(RENDER);
    hx_get_param(h, "t1_c0_export", hdr, sizeof hdr);
    sscanf(hdr, "%u %d", &span, &n);
    HX_ASSERT(read_render() == n && n >= 2 * 1024, "with a delay: every note and its echo, past 512");
    HX_ASSERT(has_note(2046u * tps, 60 + 1023 % 12), "...the last note still in it");

    /* ...and SEQ ARP on it (the arp stage's two-pass loop past 512 notes) */
    hx_set_param(h, "t1_c0_pfx_set", "seq_arp_style 1");
    remove(RENDER);
    hx_get_param(h, "t1_c0_export", hdr, sizeof hdr);
    sscanf(hdr, "%u %d", &span, &n);
    HX_ASSERT(read_render() == n && n > 1024, "with SEQ ARP: more than 512 notes");
    HX_ASSERT(count_at(2040u * tps, 2048u * tps) > 0, "...arp notes at the clip's end");

    hx_destroy(h);
    printf("PASS: export long clip (a 2,048-step clip of 1,024 notes exports whole; a ratchet past 256 on its own step; _export_cond too; with a delay, every echo; SEQ ARP to the end; a 256-step clip as before)\n");
    return 0;
}
