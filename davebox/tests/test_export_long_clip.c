/* tests/test_export_long_clip.c — the Ableton export and Export to MIDI
 * render each clip off the audio thread, a grown one whole.
 *
 * Both read the notes the engine renders on export_render: the feeder copies
 * each clip asked, renders it to a file of its own (heap room and file I/O,
 * never on the SPI thread) and the SPI thread checks each against its live
 * clip, a block at a time; export_ready answers, tN_cC_export_hdr gives each
 * clip's header. (It was a get_param per clip, rendered on the SPI thread —
 * a grown clip's on the heap there.) Checked:
 *   - nothing is rendered by the key itself; a render block does it
 *   - a 2,048-step clip of 1,024 notes exports every note, the last included
 *   - a ratchet past step 256 plays as its own step's ratchet
 *   - with Apply Conductor the same; with a delay every echo; SEQ ARP to the end
 *   - a drum clip whose lane is grown to 512 steps: every hit, more than 512
 *     a cycle, its ratchet past 256 on its own step
 *   - several clips in one render, each its own file and header
 *   - a clip edited after the feeder rendered it: rendered again, the edit in
 *   - a second ask while the feeder works: its own clips rendered
 *   - a clip that keeps changing: busy (-2) after 8 rounds
 *   - a 256-step clip still exports as before (control) */
#define SEQ8_DBX_DIR        "/tmp/davebox-tests/export-long-dbx"
#define SEQ8_SET_STATE_ROOT "/tmp/davebox-tests/export-long-sets"

#include "harness.h"
#include <sys/stat.h>

static char g_file[1 << 22];
static unsigned g_seq = 100;

/* the note file of clip (t, c), parsed: its count */
static int read_render(int t, int c) {
    char path[256];
    snprintf(path, sizeof path, SEQ8_DBX_DIR "/davebox-exports/render/t%dc%d.txt", t, c);
    FILE *f = fopen(path, "r");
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
/* export_ready's state for the render asked last */
static int ready(hx_t *h) {
    char v[32] = "";
    unsigned s = 0; int st = 9;
    hx_get_param(h, "export_ready", v, sizeof v);
    if (sscanf(v, "%u %d", &s, &st) != 2 || s != g_seq) return 9;
    return st;
}
/* one render of masks (tm, cm), waited for; its state */
static int render_masks(hx_t *h, int cond, unsigned tm, unsigned cm) {
    char v[64];
    snprintf(v, sizeof v, "%u %d %u %u", ++g_seq, cond, tm, cm);
    hx_set_param(h, "export_render", v);
    for (int k = 0; k < 400 && ready(h) == 0; k++) hx_render(h, 1);
    return ready(h);
}
/* one clip's render: its note count from the header (span into *span) */
static int render_clip(hx_t *h, int t, int c, int cond, unsigned *span) {
    char k[32], hdr[64];
    unsigned sp = 0; int n = -9;
    if (render_masks(h, cond, 1u << t, 1u << c) != 1) return -9;
    snprintf(k, sizeof k, "t%d_c%d_export_hdr", t, c);
    hx_get_param(h, k, hdr, sizeof hdr);
    sscanf(hdr, "%u %d", &sp, &n);
    if (span) *span = sp;
    return n;
}

int main(void) {
    mkdir("/tmp/davebox-tests", 0755);
    mkdir(SEQ8_DBX_DIR, 0755);

    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char v[64];

    /* control: a 256-step clip; and nothing rendered by the key itself */
    hx_set_param(h, "t1_c1_step_5_toggle", "60 100");
    remove(SEQ8_DBX_DIR "/davebox-exports/render/t1c1.txt");
    snprintf(v, sizeof v, "%u 0 2 2", ++g_seq);
    hx_set_param(h, "export_render", v);
    HX_ASSERT(ready(h) == 0 && read_render(1, 1) < 0, "the key renders nothing itself (it rendered on the audio thread)");
    for (int k = 0; k < 400 && ready(h) == 0; k++) hx_render(h, 1);
    HX_ASSERT(ready(h) == 1 && read_render(1, 1) == 1 && has_note(5u * inst->tracks[1].clips[1].ticks_per_step, 60),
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

    unsigned span = 0;
    int n = render_clip(h, 1, 0, 0, &span);
    HX_ASSERT(span == 2048u * tps, "the span is the whole clip");
    HX_ASSERT(n == 1026 && read_render(1, 0) == n, "every note exported: 1,024 + the ratchet's 2 extra hits");
    HX_ASSERT(has_note(2046u * tps, 60 + 1023 % 12), "the last note, at step 2,046, is in it");
    HX_ASSERT(count_at(1500u * tps, 1501u * tps) == 3, "the ratchet at step 1,500 plays 3 hits");
    HX_ASSERT(count_at(1500u % 256u * tps, (1500u % 256u + 1u) * tps) == 1,
              "...on its own step, not on step 1,500 mod 256");

    n = render_clip(h, 1, 0, 1, &span);
    HX_ASSERT(n == 1026 && read_render(1, 0) == n, "the Apply-Conductor export the same");

    /* several clips in one render: each its own file and header */
    HX_ASSERT(render_masks(h, 0, 2u, 3u) == 1, "two clips rendered in one");
    {
        char hdr[64]; int n0 = -9, n1 = -9; unsigned s0 = 0, s1 = 0;
        hx_get_param(h, "t1_c0_export_hdr", hdr, sizeof hdr); sscanf(hdr, "%u %d", &s0, &n0);
        hx_get_param(h, "t1_c1_export_hdr", hdr, sizeof hdr); sscanf(hdr, "%u %d", &s1, &n1);
        HX_ASSERT(n0 == 1026 && s0 == 2048u * tps && n1 == 1 && s1 == (unsigned)inst->tracks[1].clips[1].length * tps, "each clip's header its own");
        HX_ASSERT(read_render(1, 0) == 1026 && read_render(1, 1) == 1, "each clip's notes in its own file");
    }

    /* with a MIDI delay: each note's echo too (the delay and same-pitch merge
     * stages past 512 notes, on the feeder's heap) */
    hx_set_param(h, "t1_c0_pfx_set", "delay_level 127");
    hx_set_param(h, "t1_c0_pfx_set", "delay_repeats 1");
    hx_set_param(h, "t1_c0_pfx_set", "delay_retrig 0");
    n = render_clip(h, 1, 0, 0, NULL);
    HX_ASSERT(read_render(1, 0) == n && n >= 2 * 1024, "with a delay: every note and its echo, past 512");
    HX_ASSERT(has_note(2046u * tps, 60 + 1023 % 12), "...the last note still in it");

    /* ...and SEQ ARP on it (the arp stage's two-pass loop past 512 notes) */
    hx_set_param(h, "t1_c0_pfx_set", "seq_arp_style 1");
    n = render_clip(h, 1, 0, 0, NULL);
    HX_ASSERT(read_render(1, 0) == n && n > 1024, "with SEQ ARP: more than 512 notes");
    HX_ASSERT(count_at(2040u * tps, 2048u * tps) > 0, "...arp notes at the clip's end");

    /* a drum clip, lane 5 grown to 512 steps: a hit on every step, step 400
     * ratcheted 3 — 514 hits a cycle, past 512, the ratchet on its own step */
    {
        hx_set_param(h, "t0_l5_note_add", "72 100 12");
        HX_ASSERT(inst->tracks[0].pad_mode == PAD_MODE_DRUM && lane_grow_request(inst, 0, 0, 5, 512), "setup: lane 5 asked to grow");
        hx_render(h, CB_GRACE_PASSES + 4);
        drum_clip_t *dc = inst->tracks[0].drum_clips[0];
        clip_t *l5 = &dc->lane_p[5]->clip;
        const uint8_t n5 = inst->tracks[0].drum_lane_note[5];
        const uint32_t ltps = l5->ticks_per_step;
        HX_ASSERT(l5->ext && l5->cap == 512, "setup: lane 5 grew");
        l5->length = 512;
        for (uint32_t s = 0; s < 512; s++) if (s != 3) clip_insert_note(l5, s * ltps, 12, n5, 100);
        clip_build_steps_from_notes(l5);
        l5->step_ratchet[400] = 3;
        n = render_clip(h, 0, 0, 0, &span);
        HX_ASSERT(span == 512u * ltps, "the drum clip's span is the grown lane's");
        HX_ASSERT(n == 514 && read_render(0, 0) == 514, "every hit of the grown lane, more than 512 a cycle");
        HX_ASSERT(count_at(400u * ltps, 401u * ltps) == 3 && count_at(144u * ltps, 145u * ltps) == 1,
                  "step 400's ratchet on its own step, not on step 144");
    }

    /* edited after the feeder rendered it: rendered again, the edit in */
    {
        clip_t *c2 = &inst->tracks[2].clips[0];
        hx_set_param(h, "t2_c0_step_2_toggle", "60 100");
        inst->lane_pump_inline = 0;                       /* the feeder held */
        snprintf(v, sizeof v, "%u 0 4 1", ++g_seq);
        hx_set_param(h, "export_render", v);
        ex_service(inst);                                 /* the feeder renders it */
        hx_set_param(h, "t2_c0_step_9_toggle", "64 100"); /* ...then the clip is edited */
        inst->lane_pump_inline = 1;
        for (int k = 0; k < 400 && ready(h) == 0; k++) hx_render(h, 1);
        HX_ASSERT(ready(h) == 1 && read_render(2, 0) == 2 && has_note(9u * c2->ticks_per_step, 64),
                  "the edit made after the render is in it (rendered again)");
    }

    /* asked again while the feeder works on the last ask: the new ask's clips
     * are rendered, and export_ready answers for it */
    {
        hx_set_param(h, "t3_c0_step_6_toggle", "67 100");
        remove(SEQ8_DBX_DIR "/davebox-exports/render/t3c0.txt");
        inst->lane_pump_inline = 0;                       /* the feeder held */
        snprintf(v, sizeof v, "%u 0 4 1", ++g_seq);       /* track 2's clip */
        hx_set_param(h, "export_render", v);
        snprintf(v, sizeof v, "%u 0 8 1", ++g_seq);       /* ...then track 3's, before the feeder ran */
        hx_set_param(h, "export_render", v);
        ex_service(inst);
        inst->lane_pump_inline = 1;
        for (int k = 0; k < 400 && ready(h) == 0; k++) hx_render(h, 1);
        HX_ASSERT(ready(h) == 1 && read_render(3, 0) == 1 && has_note(6u * inst->tracks[3].clips[0].ticks_per_step, 67),
                  "a second ask while the feeder works renders its own clips (not the first ask's answer)");
    }

    /* a clip that keeps changing: busy after 8 rounds */
    {
        inst->lane_pump_inline = 0;
        snprintf(v, sizeof v, "%u 0 4 1", ++g_seq);
        hx_set_param(h, "export_render", v);
        for (int k = 0; k < 40 && ready(h) == 0; k++) {
            ex_service(inst);
            snprintf(v, sizeof v, "t2_c0_step_%d_toggle", 20 + k);
            hx_set_param(h, v, "65 100");
            hx_render(h, 1);
        }
        inst->lane_pump_inline = 1;
        HX_ASSERT(ready(h) == -2, "a clip that keeps changing: busy (-2)");
    }

    hx_destroy(h);
    printf("PASS: export long clip (rendered off the audio thread; a 2,048-step clip of 1,024 notes whole; a ratchet past 256 on its own step; "
           "Apply Conductor too; several clips at once; a delay, every echo; SEQ ARP to the end; a grown drum lane whole; "
           "an edit after the render rendered again; busy when it keeps changing; a 256-step clip as before)\n");
    return 0;
}
