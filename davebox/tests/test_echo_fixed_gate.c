/* tests/test_echo_fixed_gate.c — DELAY's fixed Gate is the echo's length even
 * while the note it echoes is held (ruled 2026-11-25: short means short). A
 * note held 4 steps, echoes every step, Gate 1/64 (6 ticks): each echo ends
 * 6 ticks after it starts, not when the note is released. Melodic and drum.
 * And the default Gate still gives an echo its note's own length (melodic). */
#include "unroll_fuzz.h"

static hx_t *rig(int drum, int fixed) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "bpm", "120");
    clip_t *cl;
    drum_lane_t *ln = NULL;
    if (drum) {
        hx_set_param(h, "t2_l0_note_add", "0 100 6");
        ln = dl_w(inst, inst->tracks[2].drum_clips[0], 1);
        HX_ASSERT(ln, "control: the lane");
        cl = &ln->clip;
    } else {
        hx_set_param(h, "t1_c0_step_0_toggle", "40 100");
        cl = &inst->tracks[1].clips[0];
    }
    cl->note_count = 0;
    cl->ticks_per_step = 24; cl->length = 16; cl->loop_start = 0;
    clip_insert_note(cl, 0, 96, drum ? inst->tracks[2].drum_lane_note[1] : 40, 100);
    clip_build_steps_from_notes(cl);
    if (drum) {
        ln->pfx_params.delay_level = 127; ln->pfx_params.repeat_times = 2;
        ln->pfx_params.delay_time_idx = 5;           /* 1/16: 24 ticks */
        ln->pfx_params.delay_retrig = 0;
        ln->pfx_params.fb_gate_time = fixed;
        ln->pfx_params.gate_time = 800;              /* the hit itself rings 96 ticks */
    } else {
        char v[40];
        hx_set_param(h, "t1_c0_pfx_set", "delay_level 127");
        hx_set_param(h, "t1_c0_pfx_set", "delay_repeats 2");
        hx_set_param(h, "t1_c0_pfx_set", "delay_time 5");
        hx_set_param(h, "t1_c0_pfx_set", "delay_pitch_fb 5");   /* echoes on their own pitch */
        hx_set_param(h, "t1_c0_pfx_set", "delay_retrig 0");
        snprintf(v, sizeof v, "delay_gate_fb %d", fixed);
        hx_set_param(h, "t1_c0_pfx_set", v);
    }
    HX_ASSERT(sv_link_len(h, 0, drum ? 2 : 1, 0, 16) == 0, "the clip linked at 0");
    return h;
}

/* the first on of pitch p at or after `from`, and the off that ends it */
static int len_of(uint8_t p, uint32_t from, uint32_t *on) {
    for (int i = 0; i < g_an; i++) {
        if (g_a[i].kind || g_a[i].a != p || g_a[i].tick < from) continue;
        *on = g_a[i].tick;
        for (int k = i + 1; k < g_an; k++)
            if (g_a[k].a == p && (g_a[k].kind == 3 || g_a[k].kind == 0)) return (int)(g_a[k].tick - g_a[i].tick);
        return -1;
    }
    return -2;
}


/* a melodic clip of one note, fixed echo Gate 1/64, for the review cases */
static hx_t *one(uint32_t at, uint16_t gate, const char *const *set) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "bpm", "120");
    hx_set_param(h, "t1_c0_step_0_toggle", "40 100");
    clip_t *cl = &inst->tracks[1].clips[0];
    cl->note_count = 0; cl->ticks_per_step = 24; cl->length = 16; cl->loop_start = 0;
    clip_insert_note(cl, at, gate, 40, 100);
    clip_build_steps_from_notes(cl);
    hx_set_param(h, "t1_c0_pfx_set", "delay_level 127");
    hx_set_param(h, "t1_c0_pfx_set", "delay_gate_fb 1");
    hx_set_param(h, "t1_c0_pfx_set", "delay_retrig 0");
    /* "!key", "value" sets a global; anything else is a clip effect */
    for (; *set; set++) {
        if ((*set)[0] == '!') { hx_set_param(h, *set + 1, set[1]); set++; }
        else hx_set_param(h, "t1_c0_pfx_set", *set);
    }
    HX_ASSERT(sv_link_len(h, 0, 1, 0, 16) == 0, "the clip linked at 0");
    return h;
}
/* no pitch left sounding, no off before its on */
static int stuck_but(int skip) {
    int cnt[128] = { 0 }, bad = 0;
    for (int i = 0; i < g_an; i++) {
        if (g_a[i].a == skip) continue;
        if (g_a[i].kind == 0) cnt[g_a[i].a]++;
        else if (g_a[i].kind == 3 && cnt[g_a[i].a] > 0) cnt[g_a[i].a]--;
    }
    for (int p = 0; p < 128; p++) bad += cnt[p] != 0;
    return bad;
}
static int stuck(void) { return stuck_but(-1); }

int main(void) {
    /* melodic: echoes at 24 (45) and 48 (50), the note held to 96 */
    for (int fixed = 0; fixed <= 1; fixed++) {
        hx_t *h = rig(0, fixed);
        play(h, 16, g_a, &g_an);
        uint32_t on = 0;
        const int a = len_of(45, 0, &on), b = len_of(50, 0, &on);
        char m[128];
        snprintf(m, sizeof m, "melodic, Gate %s: echoes %d and %d ticks long (want %d)", fixed ? "1/64" : "--", a, b, fixed ? 6 : 96);
        printf("  %s\n", m);
        HX_ASSERT(a >= (fixed ? 5 : 95) && a <= (fixed ? 7 : 97) && b >= (fixed ? 5 : 95) && b <= (fixed ? 7 : 97), m);
        hx_destroy(h);
    }
    /* drum: a hit ringing 96 ticks, echoes of the same note at 24 and 48 —
     * a restrike ends what sounds, so look at the second echo's own length */
    {
        hx_t *h = rig(1, 1);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        const uint8_t p = inst->tracks[2].drum_lane_note[1];
        play(h, 16, g_a, &g_an);
        uint32_t on = 0;
        const int b = len_of(p, 40, &on);
        char m[128];
        snprintf(m, sizeof m, "drum, Gate 1/64: the echo at %u is %d ticks long (want 6)", on, b);
        printf("  %s\n", m);
        HX_ASSERT(on >= 47 && on <= 49 && b >= 5 && b <= 7, m);
        hx_destroy(h);
    }
    /* swing at full: an echo late in an off-beat step with a Gate shorter
     * than the swing delay — its off is timed from its own swung on, so it
     * never goes out first (a held note and a short one) */
    for (int g = 0; g < 2; g++) {
        static const char *const set[] = { "delay_repeats 2", "delay_time 7", "delay_pitch_fb 5",
                                           "!groove_kind", "1", "!groove_amt", "100", NULL };
        hx_t *h = one(58, g ? 6 : 96, set);
        play(h, 16, g_a, &g_an);
        const int n = stuck();
        char m[96]; snprintf(m, sizeof m, "swing, note %s: %d pitches left sounding", g ? "short" : "held", n);
        printf("  %s\n", m);
        HX_ASSERT(n == 0, m);
        hx_destroy(h);
    }
    /* SEQ ARP over a held note whose echoes are on its own pitch: the echo
     * waits for the note's end, so the arp keeps the note and plays on */
    {
        static const char *const set[] = { "delay_repeats 2", "delay_time 5", "delay_pitch_fb 0",
                                           "seq_arp_style 1", "seq_arp_rate 1", NULL };
        hx_t *h = one(0, 192, set);
        play(h, 16, g_a, &g_an);
        uint32_t last = 0;
        for (int i = 0; i < g_an; i++) if (!g_a[i].kind && g_a[i].tick < 192 && g_a[i].tick > last) last = g_a[i].tick;
        char m[96]; snprintf(m, sizeof m, "SEQ ARP over a held note: last arp note at %u (want past 150)", last);
        printf("  %s\n", m);
        HX_ASSERT(last > 150, m);
        hx_destroy(h);
    }
    /* SEQ ARP over a held note, echoes on other pitches with a short fixed
     * Gate: they wait for the note's end too, or each leaves the arp before
     * a step reaches it and the arp plays the note alone */
    {
        static const char *const set[] = { "delay_repeats 3", "delay_time 5", "delay_pitch_fb 3",
                                           "seq_arp_style 1", "seq_arp_rate 1", NULL };
        hx_t *h = one(0, 168, set);
        play(h, 16, g_a, &g_an);
        int echoes = 0;
        for (int i = 0; i < g_an; i++) if (!g_a[i].kind && g_a[i].tick < 192 && g_a[i].a != 40) echoes++;
        char m[96]; snprintf(m, sizeof m, "SEQ ARP, echoes on other pitches, Gate 1/64: the arp played %d of them", echoes);
        printf("  %s\n", m);
        HX_ASSERT(echoes >= 2, m);
        hx_destroy(h);
    }
    /* drum, swing at full: a hit late in an off-beat step, echoes 36 ticks
     * on, Gate 1/64 and the default — every echo ends after it starts (a
     * drum lane has no refcount: an off sent first leaves the echo ringing
     * to the next hit) */
    for (int fixed = 0; fixed <= 1; fixed++) {
        hx_t *h = rig(1, fixed);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        drum_lane_t *ln = dl_w(inst, inst->tracks[2].drum_clips[0], 1);
        clip_t *cl = &ln->clip;
        cl->note_count = 0;
        clip_insert_note(cl, 58, 6, inst->tracks[2].drum_lane_note[1], 100);
        clip_build_steps_from_notes(cl);
        ln->pfx_params.delay_time_idx = 7;
        ln->pfx_params.gate_time = 50;
        hx_set_param(h, "groove_kind", "1");
        hx_set_param(h, "groove_amt", "100");
        /* (linked already: the region plays the Session clip as edited) */
        const uint8_t p = inst->tracks[2].drum_lane_note[1];
        play(h, 16, g_a, &g_an);
        int open = 0, bad = 0, ons = 0;
        for (int i = 0; i < g_an; i++) {
            if (g_a[i].a != p) continue;
            if (g_a[i].kind == 0) { if (open) bad++; open = 1; ons++; }
            else if (g_a[i].kind == 3) open = 0;
        }
        bad += open;
        char m[112]; snprintf(m, sizeof m, "drum, swing, Gate %s: %d of %d hits and echoes never ended on their own", fixed ? "1/64" : "--", bad, ons);
        printf("  %s\n", m);
        HX_ASSERT(ons >= 3 && bad == 0, m);
        hx_destroy(h);
    }
    /* swing at odd tempos: an echo's off at its note's end is clamped to
     * after the on AS IT WAS QUEUED (re-estimating that swing at the note's
     * end could disagree by a step and send the off first) — the default
     * Gate, and a waiting fixed one (pitch feedback 0) */
    {
        static const char *const bpms[] = { "174", "133", "77" };
        for (int b = 0; b < 3; b++) for (int fx = 0; fx <= 1; fx++) {
            const char *set[] = { fx ? "delay_pitch_fb 0" : "delay_pitch_fb 5", "delay_repeats 3", "delay_time 8",
                                  fx ? "delay_gate_fb 1" : "delay_gate_fb 0",
                                  "!groove_kind", "1", "!groove_amt", "80", "!bpm", bpms[b], NULL };
            int bad = 0;
            for (uint32_t at = 0; at < 96; at += 3) {
                hx_t *h = one(at, fx ? 96 : 6, set);
                play(h, 16, g_a, &g_an);
                /* echoes only: a 6-tick note swung across into an unswung
                 * step can end before it starts — the sequencer's own swing,
                 * not the delay's (a matter of its own) */
                if (stuck()) { bad++; if (getenv("EFG_DUMP")) { printf("    at %u:", at); for (int i = 0; i < g_an; i++) if (g_a[i].kind == 0 || g_a[i].kind == 3) printf(" %s%u@%u", g_a[i].kind ? "off" : "ON", g_a[i].a, g_a[i].tick); printf("\n"); } }
                hx_destroy(h);
            }
            char m[112]; snprintf(m, sizeof m, "swing 80%% at %s bpm, Gate %s: %d of 32 placements left a note sounding", bpms[b], fx ? "1/64" : "--", bad);
            printf("  %s\n", m);
            HX_ASSERT(bad == 0, m);
        }
    }
    /* a chord into SEQ ARP: the echo of 40 lands on 45, which the chord still
     * holds — it waits, so the arp keeps 45 */
    {
        static const char *const set[] = { "delay_repeats 1", "delay_time 5", "delay_pitch_fb 5",
                                           "seq_arp_style 1", "seq_arp_rate 1", NULL };
        hx_t *h = one(0, 192, set);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        clip_insert_note(cl, 0, 192, 45, 100);
        clip_build_steps_from_notes(cl);
        /* (linked already: the region plays the Session clip as edited) */
        play(h, 16, g_a, &g_an);
        int late45 = 0;
        for (int i = 0; i < g_an; i++) late45 += !g_a[i].kind && g_a[i].a == 45 && g_a[i].tick > 100 && g_a[i].tick < 192;
        char m[96]; snprintf(m, sizeof m, "chord into SEQ ARP: 45 arped %d times after tick 100 (want some)", late45);
        printf("  %s\n", m);
        HX_ASSERT(late45 > 0, m);
        hx_destroy(h);
    }
    /* a Conductor "Now" retrigger re-pitches a held note (51 -> 55) while
     * its echo waits: the echo's off goes to the pitch it went out on, not
     * the note's new one — no pitch left held (default Gate and fixed, the
     * echo on the note's own pitch) */
    for (int fixed = 0; fixed <= 1; fixed++) {
        hx_t *h = hx_create(NULL);
        HX_NO_LEAD(h);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "scale_aware", "0");
        hx_set_param(h, "key", "9");
        hx_set_param(h, "t3_convert_to_conduct", "1");
        hx_set_param(h, "t3_c0_cond_lock", "1");
        hx_set_param(h, "t3_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t3_c0_step_4_toggle", "64 100");
        hx_set_param(h, "t3_c0_cond_resp", "1 1");
        hx_set_param(h, "t3_c0_cond_when", "1 1");
        hx_set_param(h, "t1_c0_step_1_toggle", "60 100");
        hx_set_param(h, "t1_c0_step_1_gate", "150");
        hx_set_param(h, "t1_c0_pfx_set", "delay_level 127");
        hx_set_param(h, "t1_c0_pfx_set", "delay_repeats 1");
        hx_set_param(h, "t1_c0_pfx_set", "delay_time 5");
        hx_set_param(h, "t1_c0_pfx_set", "delay_retrig 0");
        hx_set_param(h, "t1_c0_pfx_set", "delay_pitch_fb 0");
        hx_set_param(h, "t1_c0_pfx_set", fixed ? "delay_gate_fb 1" : "delay_gate_fb 0");
        hx_set_param(h, "t1_launch_clip", "0");
        hx_set_param(h, "t3_launch_clip", "0");
        hx_set_param(h, "transport", "play");
        for (int g = 0; I->tracks[3].current_step < 14 && g < 4000; g++) hx_render(h, 1);
        int held = 0;
        for (int p = 0; p < 128; p++) held += I->tracks[1].pfx.pitch_refcount[p] != 0;
        char m[96]; snprintf(m, sizeof m, "Conductor retrigger, Gate %s: %d pitches left held", fixed ? "1/64" : "--", held);
        printf("  %s\n", m);
        HX_ASSERT(held == 0, m);
        hx_destroy(h);
    }
    /* a paired echo gets ONE off: 40@0 held 48, its echo 45 at 24 (Gate
     * 1/64, its off queued with it); a later note 45@36 held 96 must not be
     * cut when 40 ends at 48 by a second off for the echo */
    {
        static const char *const set[] = { "delay_repeats 1", "delay_time 5", "delay_pitch_fb 5", NULL };
        hx_t *h = one(0, 48, set);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        clip_insert_note(cl, 36, 96, 45, 100);
        clip_build_steps_from_notes(cl);
        /* (linked already: the region plays the Session clip as edited) */
        play(h, 16, g_a, &g_an);
        uint32_t on = 0;
        const int n = len_of(45, 30, &on);
        char m[96]; snprintf(m, sizeof m, "the note 45 at %u lasts %d ticks (want 96: no second off)", on, n);
        printf("  %s\n", m);
        HX_ASSERT(on == 36 && n >= 95 && n <= 97, m);
        hx_destroy(h);
    }
    /* a full echo queue (6-note chord, 3 harmonies each, 16 repeats, Retrig
     * off): every echo that starts ends — a waiting one starts only with a
     * slot kept for its off, and if that off still finds no room its own
     * queued on is dropped (or it ends at once). Default and fixed Gate,
     * pitch feedback 0 and 5, SEQ ARP off and on: no pitch held, the arp
     * left holding nothing. */
    for (int k = 0; k < 8; k++) {
        const int fixed = k & 1, pf = (k & 2) ? 5 : 0, arp = (k & 4) != 0;
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        hx_set_param(h, "t1_c0_step_0_toggle", "40 100");
        clip_t *cl = &inst->tracks[1].clips[0];
        cl->note_count = 0; cl->ticks_per_step = 24; cl->length = 64; cl->loop_start = 0;
        for (int n = 0; n < 6; n++) clip_insert_note(cl, 0, 96, (uint8_t)(40 + 2 * n), 100);
        clip_build_steps_from_notes(cl);
        char v[40];
        hx_set_param(h, "t1_c0_pfx_set", "harm_octaver 1");
        hx_set_param(h, "t1_c0_pfx_set", "harm_interval1 3");
        hx_set_param(h, "t1_c0_pfx_set", "harm_interval2 7");
        hx_set_param(h, "t1_c0_pfx_set", "delay_level 127");
        hx_set_param(h, "t1_c0_pfx_set", "delay_repeats 16");
        hx_set_param(h, "t1_c0_pfx_set", "delay_time 4");
        hx_set_param(h, "t1_c0_pfx_set", "delay_retrig 0");
        snprintf(v, sizeof v, "delay_pitch_fb %d", pf); hx_set_param(h, "t1_c0_pfx_set", v);
        snprintf(v, sizeof v, "delay_gate_fb %d", fixed); hx_set_param(h, "t1_c0_pfx_set", v);
        if (arp) { hx_set_param(h, "t1_c0_pfx_set", "seq_arp_style 1"); hx_set_param(h, "t1_c0_pfx_set", "seq_arp_rate 1"); }
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 64) == 0, "the clip linked at 0");
        hx_clear_capture(h); g_seen = 0; g_an = 0;
        song_play_from(h, 0);
        for (int g = 0; inst->playing && song_now(h) < 1500 && g < 4000000; g++) {
            hx_render(h, 1);
            drain(g_a, &g_an, song_now(h) ? song_now(h) - 1 : 0);
        }
        int held = 0;
        for (int p = 0; p < 128; p++) held += inst->tracks[1].pfx.pitch_refcount[p] != 0;
        const int arpheld = inst->tracks[1].pfx.arp.held_count;
        char m[128]; snprintf(m, sizeof m, "full queue, Gate %s, pitch fb %d, arp %d: %d pitches held, arp holds %d",
                              fixed ? "1/64" : "--", pf, arp, held, arpheld);
        printf("  %s\n", m);
        HX_ASSERT(held == 0 && arpheld == 0, m);
        hx_destroy(h);
    }
    printf("PASS: echo fixed gate\n");
    return 0;
}
