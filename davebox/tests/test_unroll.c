/* tests/test_unroll.c — Make unique writes a looping clip out as it plays.
 *
 * Each case links a clip into the song (a link plays the Session clip itself,
 * live, looping) and records every note-on (and, for automation, every CC)
 * with the master tick it went out on; then makes the region unique (its
 * copy written out by the unroll engine), plays the same span again and
 * compares: the two must be identical. Covered: Iter conditions, Backward,
 * Pingpong (Step and Audio styles), a region starting partway into its
 * content (the head of a longer link cleared: it launches there), a slower
 * clip resolution, a long result (the copy grows), a long source loop past
 * 256 steps, ratchet and random kept as step settings, automation following
 * the clip (Forward and Backward), a lane with its own window, quantize kept
 * live; and a source changed while its copy is written. */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

typedef struct { uint32_t tick; uint8_t kind, a, b; } ev_t;   /* kind 0 note-on, 1 CC */
#define EV_MAX 4096
static ev_t g_a[EV_MAX], g_b[EV_MAX];
static int g_an, g_bn, g_seen;

static void drain(ev_t *out, int *n, uint32_t tick) {
    for (; g_seen < hx_stub_event_count(); g_seen++) {
        const hx_midi_event *e = hx_stub_event(g_seen);
        if (e->kind == HX_PARAM_SET) continue;
        const uint8_t st = e->bytes[1] & 0xF0;
        if (*n >= EV_MAX) continue;
        if (st == 0x90 && e->bytes[3] > 0) out[(*n)++] = (ev_t){ tick, 0, e->bytes[2], e->bytes[3] };
        else if (st == 0xB0) out[(*n)++] = (ev_t){ tick, 1, e->bytes[2], e->bytes[3] };
    }
}
/* Play the song from step 0 up to (not including) step `end`, recording. */
static void play(hx_t *h, uint32_t end, ev_t *out, int *n) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_clear_capture(h);
    g_seen = 0; *n = 0;
    song_play_from(h, 0);
    int guard = 2000000;
    while (inst->playing && song_now(h) < ST(end) && guard-- > 0) {
        hx_render(h, 1);
        drain(out, n, song_now(h) ? song_now(h) - 1 : 0);
    }
    HX_ASSERT(guard > 0, "the clock did not get there");
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) hx_render(h, 1);
}
/* Make unique on the region over step pos: 0 = done */
static int uniq(hx_t *h, int pos) { return sv_unique(h, pos); }
static int n_ons(const ev_t *e, int n) { int c = 0; for (int i = 0; i < n; i++) c += !e[i].kind; return c; }
/* Notes: every note-on, exactly. Automation: the value each CC holds on every
 * tick matches, within one 7-bit step, what the unrolled lane holds within one
 * tick of it — a glide written out has new end points, a slower lane reads
 * whole lane ticks, and a faster one's points fall between output ticks. */
static int cc_at(const ev_t *e, int n, uint8_t cc, uint32_t tick) {
    int v = -1;
    for (int i = 0; i < n && e[i].tick <= tick; i++) if (e[i].kind && e[i].a == cc) v = e[i].b;
    return v;
}
static void same(const char *what, int notes_only) {
    char m[256];
    int ai = 0, bi = 0;
    for (;;) {
        while (ai < g_an && g_a[ai].kind) ai++;
        while (bi < g_bn && g_b[bi].kind) bi++;
        if (ai >= g_an || bi >= g_bn) break;
        if (g_a[ai].tick != g_b[bi].tick || g_a[ai].a != g_b[bi].a || g_a[ai].b != g_b[bi].b) {
            snprintf(m, sizeof m, "%s: a note-on differs: looping %u @%u, unrolled %u @%u", what,
                     g_a[ai].a, g_a[ai].tick, g_b[bi].a, g_b[bi].tick);
            HX_ASSERT(0, m);
        }
        ai++; bi++;
    }
    snprintf(m, sizeof m, "%s: %d note-ons looping, %d unrolled", what, n_ons(g_a, g_an), n_ons(g_b, g_bn));
    HX_ASSERT(ai >= g_an && bi >= g_bn, m);
    if (notes_only) return;
    const uint32_t end = g_an ? g_a[g_an - 1].tick : 0;
    for (int i = 0; i < g_an; i++) {
        if (!g_a[i].kind) continue;
        const uint8_t cc = g_a[i].a;
        for (uint32_t t = 0; t <= end; t++) {
            const int va = cc_at(g_a, g_an, cc, t);
            int vb = cc_at(g_b, g_bn, cc, t), best = 999;
            if (va < 0 && vb < 0) continue;
            for (int dt = -1; dt <= 1; dt++) {        /* the value, within a tick */
                if ((int64_t)t + dt < 0) continue;
                const int w = cc_at(g_b, g_bn, cc, (uint32_t)((int64_t)t + dt));
                if (va >= 0 && w >= 0 && (va > w ? va - w : w - va) < best) best = va > w ? va - w : w - va;
            }
            if (va < 0 || vb < 0 || best > 1) {
                snprintf(m, sizeof m, "%s: cc %u at tick %u is %d looping, %d unrolled", what, cc, t, va, vb);
                HX_ASSERT(0, m);
            }
        }
        break;   /* one lane per case */
    }
}
static int n_ccs(const ev_t *e, int n) { int c = 0; for (int i = 0; i < n; i++) c += e[i].kind; return c; }
static pa_entry_t *lane(seq8_instance_t *inst, int t, int c, const char *tgt) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && !strcmp(inst->pa_targets[e->target], tgt)) return e;
    }
    return NULL;
}
static void iter(seq8_instance_t *inst, int t, int c, int step, int len, int idx) {
    inst->tracks[t].clips[c].step_iter[step] = (uint8_t)(len << 4 | idx);
}
/* Track t's Session clip 0 linked at step 0 for `len` steps (the clip as it
 * plays live), and track 7's clip 1 linked at `len` for one step, a region
 * of its own, so the song runs past it. */
static void region(hx_t *h, int t, int len) {
    hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
    HX_ASSERT(sv_link_len(h, 0, t, 0, len) == 0, "control: the clip linked");
    HX_ASSERT(sv_link_len(h, len, 7, 1, 1) == 0, "control: the end marker linked");
}
/* ...the region starting `off` steps into its content: a link `off + len`
 * long with its first `off` steps cleared, so the rest launches `off` in */
static void region_off(hx_t *h, int t, int off, int len) {
    region(h, t, off + len);
    if (!off) return;
    HX_ASSERT(sv_clr(h, 0, off) == 0, "control: the head cleared");
    song_rb_entry_t e;
    HX_ASSERT(song_entry_at(h, t, (uint32_t)off, &e) >= 0 && e.slot == 0 && e.off == (uint32_t)off
              && e.len == (uint32_t)len, "control: a link launching `off` steps in");
}
/* track t's copy (its hidden row's clip) in the region starting at `at` */
static const clip_t *copy_of(hx_t *h, int t, int at) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    song_rb_entry_t e;
    HX_ASSERT(song_entry_at(h, t, (uint32_t)at, &e) >= 0 && e.slot < 0, "control: a copy");
    return &inst->tracks[t].clips[CLIP_HID0 + e.row];
}
/* the whole check: play, make unique, play, compare (the region at `at`,
 * `len` steps; the song plays to its end marker at at + len) */
static void check_at(hx_t *h, int t, int at, int len, const char *what, int notes_only) {
    play(h, (uint32_t)(at + len), g_a, &g_an);
    HX_ASSERT(n_ons(g_a, g_an) > 0, "control: the looping region plays notes");
    const int err = uniq(h, at);
    song_rb_entry_t e;
    char m[160];
    snprintf(m, sizeof m, "%s: made unique (err %d)", what, err);
    /* a written-out copy loops, being exactly its span, from its top */
    HX_ASSERT(err == 0 && song_entry_at(h, t, (uint32_t)at, &e) >= 0 && e.slot < 0 && e.loop && e.off == 0
              && e.len == (uint32_t)len, m);
    const clip_t *cl = copy_of(h, t, at);
    HX_ASSERT(cl->playback_dir == 0 && cl->loop_start == 0 && (uint32_t)cl->length * cl->ticks_per_step == ST(len),
              "one forward pass the length of the region");
    play(h, (uint32_t)(at + len), g_b, &g_bn);
    same(what, notes_only);
}
static void check(hx_t *h, int t, int len, const char *what, int notes_only) { check_at(h, t, 0, len, what, notes_only); }

int main(void) {
    /* ---- 1. Forward with Iter conditions ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 4, 62); song_note(h, 1, 0, 9, 64);
        iter(inst, 1, 0, 0, 2, 1);                    /* 1:2 */
        iter(inst, 1, 0, 9, 3, 2);                    /* 2:3 */
        region(h, 1, 96);
        check(h, 1, 96, "forward, Iter 1:2 and 2:3", 1);
        HX_ASSERT(n_ons(g_b, g_bn) == 3 + 6 + 2, "6 passes: 3 + 6 + 2 notes");
        const clip_t *cl = copy_of(h, 1, 0);
        int iters = 0;
        for (int s = 0; s < cl->cap; s++) iters += cl->step_iter[s] != 0;
        HX_ASSERT(!iters, "no Iter conditions left: they are written out");
        hx_destroy(h);
    }

    /* ---- 2. Backward ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 3, 62); song_note(h, 1, 0, 11, 65);
        iter(inst, 1, 0, 3, 2, 2);
        inst->tracks[1].clips[0].playback_dir = 1;
        region(h, 1, 64);
        check(h, 1, 64, "backward", 1);
        hx_destroy(h);
    }

    /* ---- 3. Pingpong, Step style, a region that is not a whole number of cycles ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t1_c0_length", "6");
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 2, 62); song_note(h, 1, 0, 5, 64);
        inst->tracks[1].clips[0].playback_dir = 2;
        region(h, 1, 40);
        check(h, 1, 40, "pingpong forward, step style", 1);
        hx_destroy(h);
    }

    /* ---- 4. Pingpong backward, Audio style (notes play from their end) ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t1_c0_length", "8");
        song_note(h, 1, 0, 1, 60); song_note(h, 1, 0, 4, 62); song_note(h, 1, 0, 6, 64);
        inst->tracks[1].clips[0].playback_dir = 3;
        inst->tracks[1].clips[0].playback_audio_reverse = 1;
        region(h, 1, 48);
        check(h, 1, 48, "pingpong backward, audio style", 1);
        hx_destroy(h);
    }

    /* ---- 5. Starting more than a pass into the content, with Iter ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 4, 62); song_note(h, 1, 0, 12, 64);
        iter(inst, 1, 0, 12, 2, 1);
        region_off(h, 1, 21, 40);                     /* more than one pass in: the Iter count still starts at the region */
        check_at(h, 1, 21, 40, "offset 21", 1);
        hx_destroy(h);
    }

    /* ---- 6. A slower clip (1/8 steps), Backward ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t1_c0_length", "8");
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 5, 62);
        hx_set_param(h, "t1_c0_resolution", "2");    /* 48 ticks a step */
        HX_ASSERT(inst->tracks[1].clips[0].ticks_per_step == 48, "control: 1/8 steps");
        inst->tracks[1].clips[0].playback_dir = 1;
        region(h, 1, 56);
        check(h, 1, 56, "1/8 steps, backward", 1);
        hx_destroy(h);
    }

    /* ---- 7. A long result: 64 bars of a 1-bar loop; the clip grows ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 62);
        iter(inst, 1, 0, 8, 4, 3);
        region(h, 1, 1024);
        check(h, 1, 1024, "64 bars", 1);
        const clip_t *cl = copy_of(h, 1, 0);
        HX_ASSERT(cl->ext && cl->cap >= 1024 && cl->steps[1000 - 1000 % 16] , "grown, a note in the last bars");
        hx_destroy(h);
    }

    /* ---- 8. A long source loop (320 steps, Backward) ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t1_c0_step_0_toggle", "59 100");
        clip_t *rc = &inst->tracks[1].clips[0];       /* the Session clip, grown */
        HX_ASSERT(clip_grow(rc, 512), "control: a grown clip");
        hx_set_param(h, "t1_c0_length", "320");
        hx_set_param(h, "t1_c0_step_300_toggle", "61 100");
        hx_set_param(h, "t1_c0_step_10_toggle", "62 100");
        HX_ASSERT(rc->length == 320 && rc->steps[300] && rc->steps[10], "control: a 320-step clip");
        rc->playback_dir = 1;
        region(h, 1, 640);
        check(h, 1, 640, "a 320-step source loop, backward", 1);
        hx_destroy(h);
    }

    /* ---- 9. Ratchet and random stay step settings ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 4, 62);
        inst->tracks[1].clips[0].step_ratchet[4] = 3;
        inst->tracks[1].clips[0].step_random[4] = 40;
        region(h, 1, 32);
        HX_ASSERT(uniq(h, 0) == 0, "control: made unique");
        const clip_t *cl = copy_of(h, 1, 0);
        HX_ASSERT(cl->steps[4] && cl->steps[20] && cl->step_ratchet[4] == 3 && cl->step_ratchet[20] == 3
                  && cl->step_random[4] == 40 && cl->step_random[20] == 40, "both passes' steps keep ratchet 3 and random 40");
        hx_destroy(h);
    }

    /* ---- 10. Automation following the clip, Forward ---- */
    {
        hx_t *h = hx_create(NULL);
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 62);
        hx_set_param(h, "t1_pa_set", "0 cc:20 0 1000");
        hx_set_param(h, "t1_pa_set", "0 cc:20 120 9000");
        hx_set_param(h, "t1_pa_set", "0 cc:20 300 16000");
        region_off(h, 1, 3, 48);
        check_at(h, 1, 3, 48, "a lane following the clip, forward, offset 3", 0);
        HX_ASSERT(n_ccs(g_a, g_an) > 20, "control: the lane sends its values");
        hx_destroy(h);
    }

    /* ---- 11. Automation following the clip, Backward ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 62);
        hx_set_param(h, "t1_pa_set", "0 cc:21 0 2000");
        hx_set_param(h, "t1_pa_set", "0 cc:21 96 12000");
        hx_set_param(h, "t1_pa_set", "0 cc:21 240 4000");
        inst->tracks[1].clips[0].playback_dir = 1;
        region(h, 1, 40);
        check(h, 1, 40, "a lane following the clip, backward", 0);
        HX_ASSERT(n_ccs(g_a, g_an) > 20, "control: the lane sends its values");
        hx_destroy(h);
    }

    /* ---- 13. A half-speed lane under Pingpong; a double-speed one under Backward ---- */
    for (int v = 0; v < 2; v++) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t1_c0_length", "8");
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 3, 62);
        hx_set_param(h, "t1_pa_set", "0 cc:22 0 1000");
        hx_set_param(h, "t1_pa_set", "0 cc:22 72 15000");
        hx_set_param(h, "t1_pa_set", "0 cc:22 150 6000");
        pa_entry_t *e = lane(inst, 1, 0, "cc:22");
        HX_ASSERT(e, "control: the lane");
        e->resolution = (uint16_t)(v ? PA_RATE_UNITY + 1 : PA_RATE_UNITY - 1);
        inst->tracks[1].clips[0].playback_dir = v ? 1 : 2;
        region(h, 1, 64);
        check(h, 1, 64, v ? "a x2 lane, backward" : "a /2 lane, pingpong", 0);
        HX_ASSERT(n_ccs(g_a, g_an) > 20, "control: the lane sends its values");
        hx_destroy(h);
    }

    /* ---- 14. A lane with its own window, from its start and under an offset ---- */
    for (int off = 0; off <= 5; off += 5) {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_note(h, 1, 0, 0, 60);
        hx_set_param(h, "t1_pa_set", "0 cc:23 0 3000");
        hx_set_param(h, "t1_pa_set", "0 cc:23 100 14000");
        pa_entry_t *e = lane(inst, 1, 0, "cc:23");
        e->loop_off = 0; e->loop_len = 6 * TICKS_PER_STEP;      /* its own 6-step window */
        region_off(h, 1, off, 40);
        check_at(h, 1, off, 40, off ? "a lane with its own window, offset 5" : "a lane with its own window", 0);
        HX_ASSERT(n_ccs(g_a, g_an) > 20, "control: the lane sends its values");
        hx_destroy(h);
    }

    /* ---- 15. Quantize 60 %, notes early and late, Backward: quantize stays live ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        cl->note_count = 0;
        clip_insert_note(cl, 4 * 24 - 9, 12, 61, 100);    /* 9 ticks early for step 4 */
        clip_insert_note(cl, 9 * 24 + 7, 12, 62, 100);    /* 7 ticks late for step 9 */
        clip_insert_note(cl, 0, 12, 60, 100);
        clip_build_steps_from_notes(cl);
        cl->pfx_params.quantize = 60;
        cl->playback_dir = 1;
        region(h, 1, 48);
        check(h, 1, 48, "quantize 60, backward", 1);
        const clip_t *dc = copy_of(h, 1, 0);
        HX_ASSERT(dc->pfx_params.quantize == 60, "the written clip keeps its quantize: live");
        {   /* the early note keeps its 9 ticks of micro-timing in the written clip */
            int early = 0;
            for (int i = 0; i < dc->note_count; i++)
                if (dc->notes[i].pitch == 61 && dc->notes[i].tick % 24 == 24 - 9) early++;
            HX_ASSERT(early > 0, "...and the notes keep their raw micro-timing");
        }
        hx_destroy(h);
    }

    /* ---- 12. The source changed while its copy is written: the edit is
     * abandoned (MOVED), the region still linked, the row let go ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        song_note(h, 1, 0, 0, 60);
        inst->tracks[1].clips[0].step_iter[0] = 2 << 4 | 1;
        region(h, 1, 1024);
        hx_set_param(h, "song_unique", "0");
        hx_render(h, 1);
        HX_ASSERT(song_jobs_busy(inst), "control: the copy still being written");
        hx_set_param(h, "t1_c0_length", "8");         /* the source changes under it */
        song_jobs_wait(h);
        song_rb_entry_t e;
        HX_ASSERT(song_dg(h).err == SONG_JOB_MOVED && song_entry_at(h, 1, 0, &e) >= 0 && e.slot == 0 && e.len == 1024,
                  "a source changed: the copy is abandoned, the region still linked");
        uint64_t held = 0;
        for (int t = 0; t < SONG_TRACKS; t++) held |= inst->song.hold[t];   /* internal: rows held for a build have no read-back */
        HX_ASSERT(!held, "...and the row it was building in is let go");
        hx_destroy(h);
    }

    printf("PASS: unroll via Make unique (forward + Iter, backward, pingpong step / audio, offset, 1/8 steps, 64 bars grown, "
           "a 320-step source, ratchet / random kept, lanes forward + backward, /2 pingpong, x2 backward, own window, "
           "quantize live, a source changed mid-write)\n");
    return 0;
}
