/* tests/test_bake_automation.c — Bake of a SESSION clip whose own effects are
 * automated (NOTE FX, HARMONY, the delay, SEQ ARP, Direction; a drum clip's
 * Direction). The bake used to take each effect as it stood and leave the
 * lanes on the clip, so the automation was not in the notes and then played
 * on them as well. Baked, the clip sounds as it did, the lanes that are in
 * its notes are gone, and Undo brings the notes and the lanes back.
 *
 * 1. Random clips (fixed seeds): played, baked, played again, every note
 *    starting and ending as it did — the first passes against a bake that
 *    cuts its tails, the third on against one that wraps them.
 * 2. A lane that holds one value throughout bakes as that setting would.
 * 3. A scene, with and without Apply Conductor; its Undo, a drum track's
 *    Direction lane included; one drum lane alone; the other lanes stay.
 * 4. The export renders what plays, and changes nothing; the print (offline
 *    and live).
 * Seeds: argv[1]..argv[2], default 1..200, 215, 338. */
#define SEQ8_DBX_DIR "/tmp/davebox-tests/bake-autom-dbx"
#include "bake_fuzz.h"
#include <sys/stat.h>

static unsigned g_seq = 1;
static int ready(hx_t *h, unsigned seq) {
    char v[64], want[32];
    snprintf(want, sizeof want, "%u ", seq);
    for (int k = 0; k < 4000; k++) {
        hx_get_param(h, "bake_ready", v, sizeof v);
        HX_ASSERT(!strncmp(v, want, strlen(want)), "bake_ready answers another bake");
        if (atoi(v + strlen(want))) return atoi(v + strlen(want));
        hx_render(h, 1);
    }
    return 0;
}
static int bake(hx_t *h, int t, int c, int m, int loops, int lane, int wrap) {
    char v[64];
    snprintf(v, sizeof v, "%d %d %d %d %d %d %u", t, c, m, loops, lane, wrap, ++g_seq);
    hx_set_param(h, "bake", v);
    return ready(h, g_seq);
}

/* ---- 1 ---- */

/* a note the live clip plays in one pass of the loop and not in the next (an
 * echo on a strike's very tick, by a sample): no bake can have both */
static long g_unsteady, g_rounds;
static int unsteady(const nt_t *x, const nt_t *o, int n, uint32_t w0, uint32_t total) {
    const uint32_t tw = x->on < w0 + total ? x->on + total : x->on - total;
    for (int i = 0; i < n; i++) if (o[i].p == x->p && o[i].on + 1 >= tw && o[i].on <= tw + 1) return 0;
    g_unsteady++;
    return 1;
}
/* pieces edge to edge on one side, one note on the other, under clock
 * feedback: as `joined`, two ticks either way */
static int rounds(const nt_t *x, const nt_t *o, int n) {
    uint32_t a, b;
    if (!run_of(x, o, n, &a, &b) || a > x->on + 2 || b + 2 < x->off) return 0;
    g_rounds++;
    return 1;
}
static long g_cmp, g_autos, g_dirs, g_wraps;
static int g_seeds_autod;
static int one(int seed) {
    rs = (uint32_t)seed * 2654435761u;
    const int drum = seed % 4 == 1, t = drum ? 2 : 1;
    char desc[1024] = "", v[64];
    int w = 0;
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "bpm", "120");
    static const int TPS[] = { 12, 24, 48 };
    const int tps = TPS[rnd(3)], loops = 1 + (int)rnd(3);
    clip_t *cl;
    if (drum) { hx_set_param(h, "t2_l0_note_add", "0 100 6"); cl = &dl_w(I, I->tracks[2].drum_clips[0], 1)->clip; dl_w(I, I->tracks[2].drum_clips[0], 0)->clip.note_count = 0; }
    else { hx_set_param(h, "t1_c0_step_0_toggle", "40 100"); cl = &I->tracks[1].clips[0]; }
    cl->note_count = 0; cl->ticks_per_step = (uint16_t)tps;
    cl->length = (uint16_t)(2 * (2 + (int)rnd(7)));
    cl->loop_start = rnd(4) == 0 ? 4 : 0;
    const uint32_t span = (uint32_t)cl->length * tps, win = (uint32_t)cl->loop_start * tps;
    if (drum) for (int l = 0; l < DRUM_LANES; l++) if (l != 1 && dl_owned(I->tracks[2].drum_clips[0], l)) dl_w(I, I->tracks[2].drum_clips[0], l)->clip.length = 1;
    const int arpd = !drum && rnd(4) == 0;
    int nn = 1 + (int)rnd(4), at = 0;
    for (int i = 0; i < nn; i++) {
        const uint8_t p = drum ? I->tracks[2].drum_lane_note[1] : (uint8_t)(36 + 11 * i);
        int tk = at + (int)rnd(span / (uint32_t)nn), g = 1 + (int)rnd(drum ? 40 : 60);
        if (arpd) { tk = tk / 12 * 12 + 3 + 2 * i; g = (g / 12 + 1) * 12 + 1; }
        if (!drum && g >= (int)span) g = (int)span - 1;
        clip_insert_note(cl, win + (uint32_t)tk, (uint16_t)g, p, (uint8_t)(60 + rnd(60)));
        at += (int)span / nn;
        w += snprintf(desc + w, sizeof desc - (size_t)w, " n%u@%d+%d", p, tk, g);
        const uint16_t sx = note_step(win + (uint32_t)tk, cl->cap, (uint16_t)tps);
        if (!arpd && (uint32_t)tk + (uint32_t)tps < span && rnd(6) == 0) cl->step_ratchet[sx] = (uint8_t)(2 + rnd(3));
    }
    clip_build_steps_from_notes(cl);
    static const int DT12[] = { 2, 5, 7, 8 };
    const int dt = arpd ? DT12[rnd(4)] : (int)rnd(8), rep = rnd(5) ? 1 + (int)rnd(3) : 0, rt = (int)rnd(2);
    int pfb = 0, arp = 0;
    if (drum) {
        drum_lane_t *ln = dl_w(I, I->tracks[2].drum_clips[0], 1);
        ln->pfx_params.delay_level = 127; ln->pfx_params.repeat_times = rep; ln->pfx_params.delay_time_idx = dt; ln->pfx_params.delay_retrig = rt;
    } else {
        pfb = 1 + (int)rnd(4);
        if (arpd) arp = 1 + (int)rnd(4);
#define FX(name, val) do { snprintf(v, sizeof v, name " %d", val); hx_set_param(h, "t1_c0_pfx_set", v); } while (0)
        FX("delay_level", 127); FX("delay_repeats", rep); FX("delay_time", dt); FX("delay_pitch_fb", pfb); FX("delay_retrig", rt);
        if (arp) FX("seq_arp_style", arp);
    }
    snprintf(desc + w, sizeof desc - (size_t)w, " | %s tps%d L%u win%u x%d dt%d rep%d rt%d pfb%d arp%d", drum ? "drum" : "mel", tps, cl->length, cl->loop_start, loops, dt, rep, rt, pfb, arp);
    const int made = automate(I, t, 0, span, arpd, drum, rep, desc, sizeof desc);
    /* (the window's own ticks; and now and then a lane goes round every so
     * many passes of the bake, not with the clip) */
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &I->pa_entries[i];
        if (!e->used || e->track != t || e->clip != 0) continue;
        if (drum || (loops > 1 && rnd(3) == 0)) { e->loop_len = span * (uint32_t)(drum ? 1 : loops); }
        else for (int k = 0; k < (int)e->count; k++) e->points[k].tick += win;
    }
    if (!made) { hx_destroy(h); return 0; }
    g_autos += made; g_seeds_autod++;
    const int dir = strstr(desc, "playback_dir") != NULL;
    /* Direction's lane moves where the clip is when its passes end, so only
     * the first ones stand against the bake: its tails cut */
    const uint32_t total = span * (uint32_t)loops;
    /* (and an arpeggio's steps keep to the song's clock: a loop that is no
     * whole number of them plays another pass each time) */
    const int wrap = !dir && (!arpd || total % 96 == 0) && (int)rnd(2);
    g_dirs += dir; g_wraps += wrap;
    HX_ASSERT(sv_link_len(h, 0, t, 0, (int)(total * 6 / TICKS_PER_STEP)) == 0, "linked");
    hx_render(h, 4);
    const uint32_t end = total * 5;
    /* (a stop gives each setting back its resting value: the Direction a play
     * starts in, which a lane put here by hand has not set) */
    play(h, 1, g_b, &g_bn);
    play(h, end / TICKS_PER_STEP, g_a, &g_an);
    g_strn = 0;
    if (dir) {                              /* where its notes fall, no echo made */
        int *rp = drum ? &dl_w(I, I->tracks[2].drum_clips[0], 1)->pfx_params.repeat_times : &I->tracks[1].clips[0].pfx_params.repeat_times;
        pa_entry_t *le = drum ? NULL : pa_find(I, 1, 0, pa_target_id(I, "seq:1:delay_repeats"));
        const uint8_t fl = le ? le->flags : 0; const int was = *rp;
        *rp = 0; if (le) le->flags &= (uint8_t)~PA_FLAG_ACTIVE;
        play(h, end / TICKS_PER_STEP, g_b, &g_bn);
        for (int i = 0; i < g_bn && g_strn < 4096; i++) if (g_b[i].kind == 0) g_str[g_strn++] = g_b[i].tick;
        *rp = was; if (le) le->flags = fl;
        /* (and where a drum clip's lanes turn: an echo due there is cut or sounds a moment) */
        const pa_entry_t *de = drum ? pa_find(I, 2, 0, pa_target_id(I, "seq:2:all_lanes_playback_dir")) : NULL;
        for (uint32_t x = 0; de && x < end; x += span) for (int i = 0; i < (int)de->count && g_strn < 4096; i++) g_str[g_strn++] = x + de->points[i].tick;
    } else
        for (uint32_t x = 0; x < end; x += span)
            for (int i = 0; i < cl->note_count; i++) {
                const int rr = cl->step_ratchet[note_step(cl->notes[i].tick, cl->cap, cl->ticks_per_step)];
                for (int q = 0; q < (rr > 1 ? rr : 1) && g_strn < 4096; q++) g_str[g_strn++] = x + cl->notes[i].tick - win + (uint32_t)(q * (rr > 1 ? tps / rr : 0));
            }
    const int r = bake(h, t, 0, drum ? 2 : 0, loops, 1, wrap);
    if (r != 1) { printf("  seed %d: the bake answered %d:%s\n", seed, r, desc); hx_destroy(h); return 1; }
    int bad = settings_left(I, t, 0);
    if (bad) printf("  seed %d: %d lanes written in are still there:%s\n", seed, bad, desc);
    play(h, end / TICKS_PER_STEP, g_b, &g_bn);
    HX_ASSERT(!sn_stuck("baked"), "no note left sounding");
    static nt_t A[EV_MAX], B[EV_MAX];
    static char used[EV_MAX];
    const int an = to_notes(g_a, g_an, A, end), bn = to_notes(g_b, g_bn, B, end);
    /* (playback times an echo in samples: each clock feedback rounds again) */
    const uint32_t sl = strstr(desc, "delay_clock_fb") ? 2 : 1;
    if (getenv("BA_DUMP")) {                             /* what each play sounds, the window's */
        for (int i = 0; i < an; i++) if (A[i].on >= (wrap ? total * 2 : 0) && A[i].on < (wrap ? total * 4 : total)) printf("    live  %u v%u @%u-%u\n", A[i].p, A[i].v, A[i].on, A[i].off);
        for (int i = 0; i < bn; i++) if (B[i].on >= (wrap ? total * 2 : 0) && B[i].on < (wrap ? total * 4 : total)) printf("    baked %u v%u @%u-%u\n", B[i].p, B[i].v, B[i].on, B[i].off);
    }
    const uint32_t w0 = wrap ? total * 2 : 0, w1 = wrap ? total * 4 : total;
    if (!wrap) { cap_at(A, an, total); cap_at(B, bn, total); }
    for (int pass = 0; pass < 2 && (pass == 0 || bad); pass++) {
        int nb = 0;
        memset(used, 0, sizeof used);
        if (pass) printf("  seed %d (wrap %d):%s\n", seed, wrap, desc);
        for (int j = 0; j < bn; j++) {
            int q = -1;
            if (B[j].on < w0 || B[j].on >= w1) continue;
            for (int i = 0; i < an && q < 0; i++)
                if (!used[i] && A[i].p == B[j].p && A[i].v == B[j].v && A[i].on + sl >= B[j].on && A[i].on <= B[j].on + sl
                    && (drum || (A[i].off + sl >= B[j].off && A[i].off <= B[j].off + sl))) q = i;
            if (q >= 0) { used[q] = 1; continue; }
            if (B[j].on == B[j].off || joined(&B[j], B, bn, A, an) || on_strike(&B[j]) || (sl > 1 && rounds(&B[j], A, an))) continue;
            nb++; if (pass && nb <= 12) printf("    only baked: %u v%u @%u-%u\n", B[j].p, B[j].v, B[j].on, B[j].off);
        }
        for (int i = 0; i < an; i++) {
            if (A[i].on < w0 || A[i].on + 1 >= w1) continue;
            g_cmp += !pass;
            if (used[i] || A[i].on == A[i].off || joined(&A[i], A, an, B, bn) || on_strike(&A[i])
                || (sl > 1 && rounds(&A[i], B, bn)) || (wrap && unsteady(&A[i], A, an, w0, total))) continue;
            nb++; if (pass && nb <= 24) printf("    only live:  %u v%u @%u-%u\n", A[i].p, A[i].v, A[i].on, A[i].off);
        }
        bad += pass ? 0 : nb;
    }
    hx_destroy(h);
    return bad != 0;
}

/* ---- 2, 3, 4 ---- */

static pa_entry_t *alane(seq8_instance_t *I, int t, int c, const char *key, int v0, uint32_t at, int v1) {
    char tg[64]; int tk, idx;
    snprintf(tg, sizeof tg, "seq:%d:%s", t, key);
    HX_ASSERT(pa_target_is_seq(tg, &tk, &idx) && idx >= 0, "a setting");
    const pa_seq_def_t *d = &pa_seq_defs[idx];
    pa_entry_t *e = pa_get(I, t, c, pa_target_id(I, tg));
    HX_ASSERT(e, "its lane");
    pa_set_point(e, 0, raw_of(v0, d->min, d->max));
    if (at) pa_set_pair(e, at, raw_of(v0, d->min, d->max), raw_of(v1, d->min, d->max));
    return e;
}
static pa_entry_t *find(seq8_instance_t *I, int t, int c, const char *key) {
    char tg[64];
    snprintf(tg, sizeof tg, "seq:%d:%s", t, key);
    pa_entry_t *e = pa_find(I, t, c, pa_target_id(I, tg));
    return e && e->count ? e : NULL;
}
static void text(const clip_t *cl, char *o, size_t n) {
    int w = snprintf(o, n, "len %u tps %u:", cl->length, cl->ticks_per_step);
    for (int i = 0; i < cl->note_count; i++) w += snprintf(o + w, (size_t)w < n ? n - (size_t)w : 0, " %u:%u:%u:%u", cl->notes[i].tick, cl->notes[i].pitch, cl->notes[i].vel, cl->notes[i].gate);
}
static void is(const clip_t *cl, const char *want, const char *msg) {
    static char got[16384];
    text(cl, got, sizeof got);
    if (strcmp(got, want)) { printf("FAIL: %s\n  want %s\n  got  %s\n", msg, want, got); exit(1); }
}
static void put(clip_t *cl, uint32_t tick, uint8_t p) { clip_insert_note(cl, tick, 12, p, 100); clip_build_steps_from_notes(cl); }
/* tracks 1 and 2 of scene 1: a melodic clip, four notes, 16 steps */
static hx_t *scene(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    for (int t = 0; t < 2; t++) {
        char k[24]; snprintf(k, sizeof k, "t%d_pad_mode", t);
        hx_set_param(h, k, "0"); hx_render(h, 8);              /* (track 1 may start a drum track) */
        HX_ASSERT(I->tracks[t].pad_mode == PAD_MODE_MELODIC_SCALE, "control: melodic");
        clip_t *cl = &I->tracks[t].clips[0];
        cl->note_count = 0; cl->length = 16; cl->ticks_per_step = 24;
        for (int i = 0; i < 4; i++) put(cl, (uint32_t)i * 96, (uint8_t)(60 + t * 12 + 2 * i));
    }
    return h;
}

static void constant(void) {
    static const struct { const char *key; int v; const char *set; } K[] = {
        { "noteFX_velocity", -20, "noteFX_velocity -20" }, { "noteFX_offset", 5, "noteFX_offset 5" }, { "noteFX_octave", 1, "noteFX_octave 1" },
        { "noteFX_gate", 50, "noteFX_gate 50" }, { "harm_interval1", 4, "harm_interval1 4" }, { "delay_level", 90, "delay_level 90" },
        { "delay_repeats", 1, "delay_repeats 1" }, { "delay_time", 3, "delay_time 3" }, { "seq_arp_style", 2, "seq_arp_style 2" },
        { "seq_arp_rate", 3, "seq_arp_rate 3" }, { "seq_arp_gate", 80, "seq_arp_gate 80" }, { "clip_playback_dir", 1, NULL }, { "clip_playback_dir", 2, NULL },
    };
    static char want[16384];
    for (size_t k = 0; k < sizeof K / sizeof *K; k++)
        for (int wrap = 0; wrap < 2; wrap++) {
            for (int aut = 0; aut < 2; aut++) {
                hx_t *h = scene();
                seq8_instance_t *I = (seq8_instance_t *)h->inst;
                clip_t *cl = &I->tracks[0].clips[0];
                if (!strncmp(K[k].key, "delay", 5)) { hx_set_param(h, "t0_c0_pfx_set", "delay_level 100"); hx_set_param(h, "t0_c0_pfx_set", "delay_repeats 2"); }
                if (!strncmp(K[k].key, "seq_arp_", 8)) hx_set_param(h, "t0_c0_pfx_set", "seq_arp_style 1");
                if (aut) alane(I, 0, 0, K[k].key, K[k].v, 0, 0);
                else if (K[k].set) hx_set_param(h, "t0_c0_pfx_set", K[k].set);
                else { cl->playback_dir = (uint8_t)K[k].v; cl->pp_dir_state = initial_pp_dir(cl->playback_dir); }
                HX_ASSERT(bake(h, 0, 0, 0, 1, 0, wrap) == 1, "baked");
                if (!aut) text(cl, want, sizeof want);
                else { char m[96]; snprintf(m, sizeof m, "a lane holding %s %d bakes as the setting (wrap %d)", K[k].key, K[k].v, wrap); is(cl, want, m); HX_ASSERT(!find(I, 0, 0, K[k].key), "...and is gone"); }
                hx_destroy(h);
            }
        }
}

/* velocity 100 in the clip's first half, 60 from step 9 */
static void clips(void) {
    char was[512], was2[512];
    hx_t *h = scene();
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    clip_t *cl = &I->tracks[0].clips[0];
    text(cl, was, sizeof was);
    alane(I, 0, 0, "noteFX_velocity", 0, 180, -40);
    HX_ASSERT(pa_set_point(pa_get(I, 0, 0, pa_target_id(I, "synth:cutoff")), 0, 9000) >= 0, "a lane of the instrument's");
    HX_ASSERT(bake(h, 0, 0, 0, 2, 0, 1) == 1, "baked");
    is(cl, "len 32 tps 24: 0:60:100:12 96:62:100:12 192:64:60:12 288:66:60:12 384:60:100:12 480:62:100:12 576:64:60:12 672:66:60:12", "Velocity's lane is in the notes, both passes");
    HX_ASSERT(!find(I, 0, 0, "noteFX_velocity"), "...and gone");
    pa_entry_t *syn = pa_find(I, 0, 0, pa_target_id(I, "synth:cutoff"));
    HX_ASSERT(syn && syn->count, "the instrument's lane stays");
    hx_set_param(h, "undo_restore", "1"); hx_render(h, 2);
    is(cl, was, "Undo: the notes");
    HX_ASSERT(find(I, 0, 0, "noteFX_velocity") && find(I, 0, 0, "noteFX_velocity")->count == 3, "...and the lane");
    hx_set_param(h, "redo_restore", "1"); hx_render(h, 2);
    HX_ASSERT(cl->length == 32 && !find(I, 0, 0, "noteFX_velocity"), "Redo: both baked again");
    hx_set_param(h, "undo_restore", "1"); hx_render(h, 2);

    /* a lane switched off is not played: not in the notes, and it stays */
    find(I, 0, 0, "noteFX_velocity")->flags &= (uint8_t)~PA_FLAG_ACTIVE;
    HX_ASSERT(bake(h, 0, 0, 0, 1, 0, 1) == 1, "baked");
    is(cl, was, "a lane switched off changes nothing");
    HX_ASSERT(find(I, 0, 0, "noteFX_velocity"), "...and stays");
    hx_destroy(h);

    /* baked while it plays, its Direction lane turning the clip all the while */
    h = scene(); I = (seq8_instance_t *)h->inst; cl = &I->tracks[0].clips[0];
    alane(I, 0, 0, "clip_playback_dir", 0, 192, 1);
    hx_set_param(h, "t0_launch_clip", "0"); hx_set_param(h, "transport", "play");
    hx_render(h, 400);
    HX_ASSERT(bake(h, 0, 0, 0, 1, 0, 0) == 1, "baked while its Direction lane plays");
    HX_ASSERT(!find(I, 0, 0, "clip_playback_dir") && cl->length == 16 && cl->playback_dir == 0, "...one pass of the clip as it is, Forward after");
    hx_destroy(h);

    /* the lane edited between the feeder's read and the write: baked again with it */
    h = scene(); I = (seq8_instance_t *)h->inst; cl = &I->tracks[0].clips[0];
    alane(I, 0, 0, "noteFX_velocity", 0, 180, -40);
    I->lane_pump_inline = 0;
    {
        char v[48];
        snprintf(v, sizeof v, "0 0 0 1 0 0 %u", ++g_seq);
        hx_set_param(h, "bake", v);
    }
    hx_render(h, 2);
    lane_pool_refill(I);
    HX_ASSERT(cl->notes[2].vel == 100, "rig: read, not yet written");
    alane(I, 0, 0, "noteFX_velocity", 0, 180, -60);
    I->lane_pump_inline = 1;
    HX_ASSERT(ready(h, g_seq) == 1, "baked");
    is(cl, "len 16 tps 24: 0:60:100:12 96:62:100:12 192:64:40:12 288:66:40:12", "the lane as edited meanwhile");
    hx_destroy(h);

    /* the scene: Velocity on track 1, Offset on track 2, Direction on the drum track's lanes */
    for (int cond = 0; cond < 2; cond++) {
        h = scene(); I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t2_l0_note_add", "0 100 6");
        drum_lane_t *ln = dl_w(I, I->tracks[2].drum_clips[0], 0);
        ln->clip.note_count = 0; ln->clip.length = 16; ln->clip.ticks_per_step = 24;
        put(&ln->clip, 24, I->tracks[2].drum_lane_note[0]);
        if (cond) {                          /* one page C, the next D: the responders unrolled to both */
            hx_set_param(h, "t5_convert_to_conduct", "1"); hx_render(h, 8);
            HX_ASSERT(I->tracks[5].pad_mode == PAD_MODE_CONDUCT && I->conductor_track == 5, "control: a Conductor");
            clip_t *cc = &I->tracks[5].clips[0];
            cc->note_count = 0; cc->length = 32; cc->ticks_per_step = 24;
            clip_insert_note(cc, 0, 384, 60, 100); clip_insert_note(cc, 384, 384, 62, 100); clip_build_steps_from_notes(cc);
            memset(cc->cond_resp, 0, sizeof cc->cond_resp); cc->cond_resp[0] = 1;
            hx_set_param(h, "scale_aware", "0"); hx_set_param(h, "key", "0");
        }
        alane(I, 0, 0, "noteFX_velocity", 0, 180, -40);
        alane(I, 1, 0, "noteFX_offset", 0, 180, 3);
        pa_entry_t *dl = alane(I, 2, 0, "all_lanes_playback_dir", 1, 0, 0); dl->loop_len = 384;
        text(&I->tracks[1].clips[0], was2, sizeof was2);
        char dw[256]; text(&ln->clip, dw, sizeof dw);
        char v[64]; snprintf(v, sizeof v, "0 1 1 %d %u", cond, ++g_seq);
        hx_set_param(h, "bake_scene", v);
        HX_ASSERT(ready(h, g_seq) == 1, "the scene baked");
        is(&I->tracks[0].clips[0], cond ? "len 32 tps 24: 0:60:100:12 96:62:100:12 192:64:60:12 288:66:60:12 384:62:100:12 480:64:100:12 576:66:60:12 672:68:60:12"
                                        : "len 16 tps 24: 0:60:100:12 96:62:100:12 192:64:60:12 288:66:60:12", "track 1, its Velocity lane in");
        is(&I->tracks[1].clips[0], "len 16 tps 24: 0:72:100:12 96:74:100:12 192:79:100:12 288:81:100:12", "track 2, its Offset lane in");
        HX_ASSERT(dl_r(I->tracks[2].drum_clips[0], 0)->clip.note_count == 1 && dl_r(I->tracks[2].drum_clips[0], 0)->clip.notes[0].tick == 14 * 24, "the drum lane backward");
        HX_ASSERT(!settings_left(I, 0, 0) && !settings_left(I, 1, 0) && !settings_left(I, 2, 0), "the lanes are gone");
        hx_set_param(h, "undo_restore", "1"); hx_render(h, 2);
        is(&I->tracks[0].clips[0], was, "Undo: track 1"); is(&I->tracks[1].clips[0], was2, "track 2");
        is(&dl_r(I->tracks[2].drum_clips[0], 0)->clip, dw, "the drum lane");
        HX_ASSERT(settings_left(I, 0, 0) == 1 && settings_left(I, 1, 0) == 1 && settings_left(I, 2, 0) == 1, "...and every lane");
        hx_set_param(h, "redo_restore", "1"); hx_render(h, 2);
        HX_ASSERT(!settings_left(I, 0, 0) && !settings_left(I, 1, 0) && !settings_left(I, 2, 0), "Redo: gone again");
        hx_destroy(h);
    }

    /* one drum lane baked alone leaves the clip's Direction lane playing on over it */
    h = hx_create(NULL); I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t2_l0_note_add", "0 100 6");
    drum_lane_t *ln = dl_w(I, I->tracks[2].drum_clips[0], 0);
    ln->clip.note_count = 0; ln->clip.length = 16; ln->clip.ticks_per_step = 24;
    put(&ln->clip, 24, I->tracks[2].drum_lane_note[0]);
    ln->pfx_params.velocity_offset = -10;
    alane(I, 2, 0, "all_lanes_playback_dir", 0, 192, 1)->loop_len = 384;
    HX_ASSERT(bake(h, 2, 0, 1, 1, 0, 1) == 1, "a lane baked");
    HX_ASSERT(ln->clip.note_count == 1 && ln->clip.notes[0].tick == 24 && ln->clip.notes[0].vel == 90, "its hit where it was, its Velocity in");
    HX_ASSERT(settings_left(I, 2, 0) == 1, "the clip's Direction lane stays");
    hx_destroy(h);
}

/* ---- the export ---- */
static char g_exp[65536];
static unsigned long g_esp;
static void export_it(hx_t *h, int t, int c, int cond) {
    char v[64], k[48]; static unsigned es = 100;
    snprintf(v, sizeof v, "%u %d %u %u", ++es, cond, 1u << t, 1u << c);
    hx_set_param(h, "export_render", v);
    int st = 0;
    for (int i = 0; i < 4000 && !st; i++) { unsigned s = 0; hx_render(h, 1); hx_get_param(h, "export_ready", v, sizeof v); if (sscanf(v, "%u %d", &s, &st) != 2 || s != es) st = 0; }
    HX_ASSERT(st == 1, "the export rendered");
    snprintf(k, sizeof k, "t%d_c%d_export_hdr", t, c); hx_get_param(h, k, v, sizeof v);
    int n = 0; sscanf(v, "%lu %d", &g_esp, &n);
    char path[256]; ex_render_path(path, sizeof path, t, c);
    FILE *f = fopen(path, "r"); HX_ASSERT(f, "its file");
    g_exp[fread(g_exp, 1, sizeof g_exp - 1, f)] = 0; fclose(f);
}
static void exports(void) {
    char was[512];
    hx_t *h = scene(); seq8_instance_t *I = (seq8_instance_t *)h->inst;
    text(&I->tracks[0].clips[0], was, sizeof was);
    alane(I, 0, 0, "noteFX_velocity", 0, 180, -40);
    export_it(h, 0, 0, 0);
    HX_ASSERT(g_esp == 384 && !strcmp(g_exp, "0:60:100:12;96:62:100:12;192:64:60:12;288:66:60:12;"), "the export has the lane in it");
    is(&I->tracks[0].clips[0], was, "...and the clip is as it was");
    HX_ASSERT(find(I, 0, 0, "noteFX_velocity"), "...its lane too");
    find(I, 0, 0, "noteFX_velocity")->loop_len = 768;       /* a lane two passes long: both exported */
    export_it(h, 0, 0, 0);
    HX_ASSERT(g_esp == 768 && strstr(g_exp, "384:60:60:12;"), "a longer lane is exported whole");
    /* the drum clip's Direction */
    hx_set_param(h, "t2_l0_note_add", "0 100 6");
    drum_lane_t *ln = dl_w(I, I->tracks[2].drum_clips[0], 0);
    ln->clip.note_count = 0; ln->clip.length = 16; ln->clip.ticks_per_step = 24;
    put(&ln->clip, 24, I->tracks[2].drum_lane_note[0]);
    alane(I, 2, 0, "all_lanes_playback_dir", 1, 0, 0)->loop_len = 384;
    export_it(h, 2, 0, 0);
    HX_ASSERT(g_esp == 384 && !strncmp(g_exp, "336:", 4) && !strchr(strchr(g_exp, ';') + 1, ';'), "the drum clip's Direction lane is in the export");
    hx_destroy(h);
}

/* ---- the offline print: the stub host's module passes everything on ---- */
static move_midi_fx_offline_ev_t g_ev[4096];
static int g_evn, g_took;
static int x_begin(int slot, float bpm, uint32_t total, uint32_t tail, const move_midi_fx_offline_ev_t *ev, int n) {
    (void)slot; (void)bpm; (void)total; (void)tail;
    HX_ASSERT(n <= 4096, "room");
    memcpy(g_ev, ev, (size_t)n * sizeof *ev); g_evn = n; g_took = 0;
    return 1;
}
static int x_poll(int *e) { if (e) *e = 0; return g_took ? MOVE_MIDI_FX_OFFLINE_IDLE : MOVE_MIDI_FX_OFFLINE_DONE; }
static int x_take(move_midi_fx_offline_ev_t **out, int *n) {
    if (out) { *out = malloc((size_t)(g_evn + 1) * sizeof **out); memcpy(*out, g_ev, (size_t)g_evn * sizeof **out); }
    *n = g_evn; g_took = 1;
    return MOVE_MIDI_FX_OFFLINE_DONE;
}
static void x_cancel(void) { g_took = 1; }
static void run_print(hx_t *h) {
    char v[16] = "";
    for (int i = 0; i < 4000 && atoi(v) != 3; i++) { hx_render(h, 1); hx_get_param(h, "print_state", v, sizeof v); }
    hx_get_param(h, "print_err", g_exp, 16);
    if (atoi(v) != 3) printf("print_state %s err %s\n", v, g_exp);
    HX_ASSERT(atoi(v) == 3, "printed");
    hx_set_param(h, "print_done", "1");
}
static void prints(void) {
    static move_host_ext_v1_t x;
    const move_host_ext_v1_t *was = g_ext;
    char t1[512];
    if (was) x = *was;
    x.midi_fx_offline_begin = x_begin; x.midi_fx_offline_poll = x_poll; x.midi_fx_offline_take = x_take; x.midi_fx_offline_cancel = x_cancel;
    hx_t *h = scene(); seq8_instance_t *I = (seq8_instance_t *)h->inst;
    g_ext = &x;
    I->tracks[0].fx_post = 1;
    text(&I->tracks[0].clips[0], t1, sizeof t1);
    alane(I, 0, 0, "noteFX_velocity", 0, 180, -40);
    hx_set_param(h, "print_offline", "0 0 2 1");
    run_print(h);
    is(&I->tracks[0].clips[0], "len 32 tps 24: 0:60:100:12 96:62:100:12 192:64:60:12 288:66:60:12 384:60:100:12 480:62:100:12 576:64:60:12 672:66:60:12", "printed offline: the lane is in");
    HX_ASSERT(!settings_left(I, 0, 0), "...and gone");
    hx_set_param(h, "undo_restore", "1"); hx_render(h, 2);
    is(&I->tracks[0].clips[0], t1, "Undo: the notes"); HX_ASSERT(settings_left(I, 0, 0) == 1, "...and the lane");
    /* drums */
    hx_set_param(h, "t2_l0_note_add", "0 100 6");
    drum_lane_t *ln = dl_w(I, I->tracks[2].drum_clips[0], 0);
    ln->clip.note_count = 0; ln->clip.length = 16; ln->clip.ticks_per_step = 24;
    put(&ln->clip, 24, I->tracks[2].drum_lane_note[0]);
    I->tracks[2].fx_post = 1;
    alane(I, 2, 0, "all_lanes_playback_dir", 1, 0, 0)->loop_len = 384;
    hx_set_param(h, "print_offline", "2 0 1 1");
    run_print(h);
    const clip_t *dc = &dl_r(I->tracks[2].drum_clips[0], 0)->clip;
    HX_ASSERT(dc->note_count == 1 && dc->notes[0].tick == 336 && !settings_left(I, 2, 0), "a drum clip printed: backward, its lane gone");
    g_ext = was;
    hx_destroy(h);

    /* live: the take is what was heard, the lane in it */
    h = scene(); I = (seq8_instance_t *)h->inst;
    const clip_t *cl = &I->tracks[1].clips[0];
    hx_set_param(h, "t1_route", "schwung"); hx_set_param(h, "t1_fxpost", "1");
    I->active_track = 1;
    hx_set_param(h, "t1_launch_clip", "0"); hx_render(h, 2);
    text(cl, t1, sizeof t1);
    alane(I, 1, 0, "noteFX_velocity", 0, 180, -40);
    hx_set_param(h, "print_arm", "1 0 2");
    char v[16] = "1";
    for (int b = 0; b < 6000 && atoi(v) != 3; b++) {
        hx_clear_capture(h); hx_render(h, 1);
        for (int i = 0, n = hx_stub_event_count(); i < n; i++) {
            const hx_midi_event *e = hx_stub_event(i);
            const uint8_t m[3] = { e->bytes[1], e->bytes[2], e->bytes[3] };
            if (e->kind == HX_MIDI_INTERNAL && e->slot == 1 && ((m[0] & 0xF0) == 0x90 || (m[0] & 0xF0) == 0x80)) move_plugin_slot_midi_v1(h->inst, 1, m, 3);
        }
        hx_get_param(h, "print_state", v, sizeof v);
    }
    HX_ASSERT(atoi(v) == 3 && cl->length == 32 && cl->note_count == 8, "printed live");
    for (int i = 0; i < 8; i++) HX_ASSERT(cl->notes[i].vel == (i % 4 < 2 ? 100 : 60), "...as its lane played it");
    HX_ASSERT(!settings_left(I, 1, 0), "...the lane gone");
    hx_set_param(h, "print_done", "1");
    hx_set_param(h, "undo_restore", "1"); hx_render(h, 2);
    is(cl, t1, "Undo: the notes"); HX_ASSERT(settings_left(I, 1, 0) == 1, "...and the lane");
    hx_destroy(h);
}

int main(int argc, char **argv) {
    const int s0 = argc > 1 ? atoi(argv[1]) : 1, s1 = argc > 2 ? atoi(argv[2]) : 200;
    mkdir("/tmp/davebox-tests", 0755); mkdir(SEQ8_DBX_DIR, 0755);
    if (argc < 2) { clips(); constant(); exports(); prints(); }
    int fails = 0;
    for (int s = s0; s <= s1; s++) fails += one(s);
    /* (215: Retrigger turned off just before the loop point; 338: a Gate the
     * loop starts again with ends the last step's note) */
    if (argc < 2) fails += one(215) + one(338);
    printf("  automated clips baked, seeds %d..%d: %d failed (%d automated, %ld lanes, %ld on Direction, %ld wrapped), %ld notes compared, %ld ties, %ld unsteady live, %ld rounded\n",
           s0, s1, fails, g_seeds_autod, g_autos, g_dirs, g_wraps, g_cmp, g_ties, g_unsteady, g_rounds);
    HX_ASSERT(argc > 1 || (g_cmp > 2000 && g_dirs > 20 && g_wraps > 30), "control: enough was compared");
    HX_ASSERT(fails == 0, "a baked clip sounds as its automation played it");
    printf("PASS: bake automation\n");
    return 0;
}
