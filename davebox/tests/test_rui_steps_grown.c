/* tests/test_rui_steps_grown.c — the remote surface's step digest covers a
 * grown clip's whole length.
 *
 * rui_steps (a melodic clip) and rui_dsteps (a drum lane) list each step's
 * trig condition, random, ratchet and nudge for the browser's step strip. The
 * digest stopped at step 256, so a remote editor never saw a grown clip's
 * steps past it. Checked:
 *   - a 1,024-step clip: a ratchet at step 5 (control), a condition at step
 *     300, a ratchet at step 1,000 all in rui_steps
 *   - a clip whose loop starts past 256: its loop's steps are in it
 *   - a drum lane grown to 512 steps: a ratchet at step 400 in rui_dsteps
 *   - a snapshot too small for every step: still whole JSON, rui_trunc 1 */
#include "harness.h"

static char g_buf[1 << 17];
static int snap(hx_t *h, int cap) {
    return hx_get_param(h, "state", g_buf, cap);
}
/* the "s:iter:rand:ratch:nudge" token of step s in field `f`, or 0 */
static int has_step(const char *f, const char *want) {
    char key[32];
    snprintf(key, sizeof key, "\"%s\":\"", f);
    const char *p = strstr(g_buf, key);
    if (!p) return 0;
    p += strlen(key);
    const char *e = strchr(p, '"');
    const size_t wl = strlen(want);
    for (const char *q = p; q && q < e; ) {
        if (!strncmp(q, want, wl) && q + wl <= e) return 1;
        q = strchr(q, ';');
        if (q) q++;
    }
    return 0;
}

int main(void) {
    char m[160];

    /* ---- a 1,024-step melodic clip ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        HX_ASSERT(clip_grow(cl, 1024), "setup: grew to 1,024 steps");
        hx_set_param(h, "t1_c0_length", "1024");
        HX_ASSERT(cl->length == 1024, "setup: 1,024 steps long");
        cl->step_ratchet[5] = 2;
        cl->step_iter[300] = 3;
        cl->step_ratchet[1000] = 4;
        hx_set_param(h, "t1_c0_ruisel", "");
        HX_ASSERT(snap(h, (int)sizeof g_buf) > 0, "setup: a snapshot");
        HX_ASSERT(has_step("rui_steps", "5:0:0:2:0;"), "control: step 5's ratchet in rui_steps");
        HX_ASSERT(has_step("rui_steps", "300:3:0:0:0;"), "step 300's condition is not in rui_steps");
        HX_ASSERT(has_step("rui_steps", "1000:0:0:4:0;"), "step 1,000's ratchet is not in rui_steps");

        /* a loop that starts past 256 */
        hx_set_param(h, "t1_c0_length", "256");
        cl->loop_start = 512;
        cl->step_ratchet[600] = 3;
        HX_ASSERT(snap(h, (int)sizeof g_buf) > 0, "setup: a snapshot");
        HX_ASSERT(has_step("rui_steps", "600:0:0:3:0;"), "a loop from step 512: step 600's ratchet is not in rui_steps");

        /* too small for every step: whole JSON, marked */
        cl->loop_start = 0;
        hx_set_param(h, "t1_c0_length", "1024");
        for (int s = 0; s < 1024; s++) cl->step_iter[s] = 2;
        const int n = snap(h, 4096);
        snprintf(m, sizeof m, "a snapshot too small for every step is not whole JSON (%d bytes, ends '%c')", n, n > 0 ? g_buf[n - 1] : '?');
        HX_ASSERT(n > 0 && n < 4096 && g_buf[n - 1] == '}', m);
        HX_ASSERT(strstr(g_buf, "\"rui_trunc\":1"), "a snapshot too small for every step does not say rui_trunc 1");
        hx_destroy(h);
    }

    /* ---- a drum lane grown to 512 steps ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t2_l5_note_add", "0 100 6");
        seq8_track_t *tr = &inst->tracks[2];
        HX_ASSERT(tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[0], "setup: track 3 is a drum track");
        HX_ASSERT(lane_grow_request(inst, 2, 0, 5, 512), "setup: asked");
        hx_render(h, 3);
        clip_t *lc = &tr->drum_clips[0]->lane_p[5]->clip;
        HX_ASSERT(lc->cap == 512, "setup: lane 5 grew to 512 steps");
        lc->length = 512;
        lc->step_ratchet[3] = 2;
        lc->step_ratchet[400] = 3;
        hx_set_param(h, "t2_c0_ruisel", "5");
        HX_ASSERT(snap(h, (int)sizeof g_buf) > 0, "setup: a snapshot");
        HX_ASSERT(has_step("rui_dsteps", "3:0:0:2:0;"), "control: lane step 3's ratchet in rui_dsteps");
        HX_ASSERT(has_step("rui_dsteps", "400:0:0:3:0;"), "lane step 400's ratchet is not in rui_dsteps");
        hx_destroy(h);
    }

    printf("PASS: rui steps grown (the remote step digest covers a grown clip's and lane's whole length)\n");
    return 0;
}
