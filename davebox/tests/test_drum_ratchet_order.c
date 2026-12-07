/* tests/test_drum_ratchet_order.c — a ratcheted step strikes its notes in the
 * same order every sub-hit, and its bake keeps the echoes it sounded.
 *
 * A step with two notes and a ratchet of 3 queues each sub-hit's notes; the
 * queue dropped a fired entry by moving the last one into its place, so the
 * third sub-hit struck the notes in reverse. A lane's echoes follow the hit
 * struck last, so live play sent them at the other note's velocity than the
 * bake wrote (a Combine that baked such a lane: echoes at 58 where live sent
 * 50). Checked, a drum lane with notes at velocity 60 and 70 in one step,
 * ratchet 3, an echo after each hit (retriggered):
 *   - every sub-hit strikes 60 then 70
 *   - the echo after the last sub-hit has the velocity of the 70's echo
 *   - the lane's bake plays every note-on live play did, at its velocity */
#include "unroll_fuzz.h"

static hx_t *rig(void) {
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    hx_set_param(h, "bpm", "120");
    hx_set_param(h, "t2_l0_note_add", "0 60 6");
    hx_set_param(h, "t2_l0_note_add", "1 70 6");
    hx_set_param(h, "t2_l0_pfx_set", "delay_level 100");
    hx_set_param(h, "t2_l0_pfx_set", "delay_repeats 1");
    hx_set_param(h, "t2_l0_pfx_set", "delay_time 5");
    hx_set_param(h, "t2_l0_pfx_set", "delay_retrig 1");
    hx_set_param(h, "t2_l0_pfx_set", "quantize 100");
    clip_t *lc = &dl_r(((seq8_instance_t *)h->inst)->tracks[2].drum_clips[0], 0)->clip;
    HX_ASSERT(lc->note_count == 2, "setup: two notes in the lane's first step (the second a tick late: quantize strikes both on the step)");
    lc->step_ratchet[0] = 3;
    return h;
}
/* the note-ons of the lane's first pass (tick, velocity), in order sent */
static int played(hx_t *h, ev_t *ons) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_ASSERT(sv_link_len(h, 0, 2, 0, 16) == 0, "setup: the clip linked at 0");
    hx_clear_capture(h); g_seen = 0; g_an = 0;
    song_play_from(h, 0);
    int guard = 400000;
    while (inst->playing && song_now(h) < 90 && guard-- > 0) { hx_render(h, 1); drain(g_a, &g_an, song_now(h)); }
    hx_set_param(h, "transport", "stop");
    int n = 0;
    for (int i = 0; i < g_an && n < 32; i++) if (!g_a[i].kind) ons[n++] = g_a[i];
    return n;
}

int main(void) {
    ev_t a[32], b[32];
    char m[200];
    hx_t *h = rig();
    const int na = played(h, a);
    hx_destroy(h);
    for (int i = 0; i < na; i++) printf("  live  %u v%u\n", a[i].tick, a[i].b);
    HX_ASSERT(na >= 7, "setup: three sub-hits of two notes and an echo");
    for (int s = 0; s < 3; s++) {
        snprintf(m, sizeof m, "sub-hit %d struck v%u then v%u, not 60 then 70", s + 1, a[2 * s].b, a[2 * s + 1].b);
        HX_ASSERT(a[2 * s].b == 60 && a[2 * s + 1].b == 70, m);
    }
    snprintf(m, sizeof m, "the echo after the last sub-hit is v%u, not the 70's echo (v%d)", a[6].b, 70 * 100 / 127);
    HX_ASSERT(a[6].b == 70 * 100 / 127, m);

    h = rig();
    hx_set_param(h, "bake", "2 0 1 1 0 0");
    const int nb = played(h, b);
    hx_destroy(h);
    for (int i = 0; i < nb; i++) printf("  baked %u v%u\n", b[i].tick, b[i].b);
    snprintf(m, sizeof m, "the bake plays %d note-ons, live played %d", nb, na);
    HX_ASSERT(nb == na, m);
    for (int i = 0; i < na; i++) {
        snprintf(m, sizeof m, "note-on %d: baked v%u at %u, live v%u at %u", i, b[i].b, b[i].tick, a[i].b, a[i].tick);
        HX_ASSERT(b[i].b == a[i].b && b[i].tick + 1 >= a[i].tick && b[i].tick <= a[i].tick + 1, m);
    }
    printf("PASS: drum ratchet order (each sub-hit strikes its notes in order; the bake keeps the echoes)\n");
    return 0;
}
