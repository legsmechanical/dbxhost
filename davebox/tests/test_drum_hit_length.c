/* tests/test_drum_hit_length.c — a drum hit and its echoes are as long as the
 * hit. A melodic note tells its play effects its own length (Len and Gate
 * applied); a drum hit did not, so its note-off came at a fixed 12 ticks x
 * Gate %: a short hit was stretched to 12 ticks, and every echo (default echo
 * Gate) was 12 ticks long whatever the hit. Bake and Flatten follow. */
#include "unroll_fuzz.h"

/* lane 0 of drum track 2: one hit at 0, `len` ticks; DELAY 1/16 x 2 if echoes */
static void run(int len, int echoes, int *lens, int *n) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "bpm", "120");
    char v[32]; snprintf(v, sizeof v, "0 100 %d", len);
    hx_set_param(h, "t2_l0_note_add", v);
    if (echoes) {
        hx_set_param(h, "t2_l0_pfx_set", "delay_level 127");
        hx_set_param(h, "t2_l0_pfx_set", "delay_repeats 2");
        hx_set_param(h, "t2_l0_pfx_set", "delay_time 5");
        hx_set_param(h, "t2_l0_pfx_set", "delay_retrig 0");
    }
    song_put_live(h, 2, 0, 0, 16, 1);
    hx_clear_capture(h);
    g_seen = 0; g_an = 0;
    song_play_from(h, 0);
    int guard = 400000;
    while (inst->playing && song_now(h) < 120 && guard-- > 0) { hx_render(h, 1); drain(g_a, &g_an, song_now(h)); }
    *n = 0;
    int open = -1; uint32_t at = 0;
    for (int i = 0; i < g_an; i++) {
        if (g_a[i].kind == 0) { open = g_a[i].a; at = g_a[i].tick; }
        else if (g_a[i].kind == 3 && g_a[i].a == open && *n < 8) { lens[(*n)++] = (int)(g_a[i].tick - at); open = -1; }
    }
    hx_set_param(h, "transport", "stop");
    hx_destroy(h);
}

int main(void) {
    int bad = 0;
    static const int L[] = { 3, 6, 20 };
    for (int k = 0; k < 3; k++) for (int e = 0; e <= 1; e++) {
        int lens[8], n;
        run(L[k], e, lens, &n);
        printf("  a %2d-tick hit%s:", L[k], e ? " + 2 echoes" : "");
        int wrong = n != 1 + 2 * e;
        for (int i = 0; i < n; i++) { printf(" %d", lens[i]); wrong += lens[i] < L[k] - 1 || lens[i] > L[k] + 1; }
        printf("%s\n", wrong ? "   <- wrong" : "");
        bad += wrong != 0;
    }
    HX_ASSERT(bad == 0, "a drum hit and its echoes last as long as the hit");
    /* baked: the hit and its echoes written in, each as long as the hit */
    for (int k = 0; k < 3; k++) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        char v[32]; snprintf(v, sizeof v, "0 100 %d", L[k]);
        hx_set_param(h, "t2_l0_note_add", v);
        hx_set_param(h, "t2_l0_pfx_set", "delay_level 127");
        hx_set_param(h, "t2_l0_pfx_set", "delay_repeats 2");
        hx_set_param(h, "t2_l0_pfx_set", "delay_time 5");
        hx_set_param(h, "t2_l0_pfx_set", "delay_retrig 0");
        hx_set_param(h, "bake", "2 0 1 1 0 0");
        const clip_t *cl = &dl_r(inst->tracks[2].drum_clips[0], 0)->clip;
        int wrong = cl->note_count != 3;
        printf("  baked, a %2d-tick hit + 2 echoes:", L[k]);
        for (int i = 0; i < cl->note_count; i++) { printf(" %u@%u", cl->notes[i].gate, cl->notes[i].tick); wrong += cl->notes[i].gate != L[k]; }
        printf("%s\n", wrong ? "   <- wrong" : "");
        bad += wrong != 0;
        hx_destroy(h);
    }
    HX_ASSERT(bad == 0, "baked: a drum hit's echoes as long as the hit");
    printf("PASS: drum hit length\n");
    return 0;
}
