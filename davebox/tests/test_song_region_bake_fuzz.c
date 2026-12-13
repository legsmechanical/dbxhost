/* tests/test_song_region_bake_fuzz.c — Bake of a unique region's own copy
 * sounds as the copy did (fixed seeds). A random clip — notes of their own
 * lengths, Iter, ratchets, a length shorter than its region now and then —
 * made unique, given effects of its own (NOTE FX, HARMONY, MIDI delay, SEQ
 * ARP; a drum lane's Velocity, Gate and delay), sometimes split so it starts
 * inside its copy, with a gap or a plain linked region after it. The song is
 * played, the copy baked (the bake key on its hidden row), and played again:
 * every note must start and end as it did, echoes ringing on past the
 * region's end into what comes next included. Melodic seeds: an even one has
 * a clip of any kind, an odd one is a drum lane's.
 * Seeds: argv[1]..argv[2], default 1..400; two in four have automation. */
#include "unroll_fuzz.h"

typedef struct { uint32_t on, off; uint8_t p, v, cut; } nt_t;
static int to_notes(const ev_t *e, int n, nt_t *out, uint32_t end) {
    int open[128], k = 0;
    for (int p = 0; p < 128; p++) open[p] = -1;
    for (int i = 0; i < n; i++) {
        const uint8_t p = e[i].a & 0x7F;
        if (e[i].kind == 0) {
            if (open[p] >= 0) { out[open[p]].off = e[i].tick; out[open[p]].cut = 1; }
            out[k] = (nt_t){ e[i].tick, UINT32_MAX, p, e[i].b, 0 }; open[p] = k++;
        } else if (e[i].kind == 3 && open[p] >= 0) { out[open[p]].off = e[i].tick; open[p] = -1; }
    }
    for (int i = 0; i < k; i++) if (out[i].off == UINT32_MAX) out[i].off = end;
    return k;
}
/* Ties, counted, never a fault of the bake:
 * - one echo ending on the very tick the next of its pitch starts: playback
 *   restrikes there or holds, by which comes first by a sample; baked they are
 *   one note (as any bake has it: tests/test_bake_echo_live.c);
 * - an echo starting or cut on the very tick of a strike (Retrig): the strike
 *   drops it or it sounds first, by a sample;
 * - what sounds over the region's end with a region after it: live that
 *   region's first note may cut an echo (its own Retrig); baked it is a note
 *   like any other and ends at its length (compared up to the edge: cap_at);
 * - a note the region BEFORE left sounding, ended live by its key struck in
 *   the copy: baked, the copy's notes are the pitches they sounded. */
static long g_ties;
/* the pitch's unbroken sound x is part of, in list o: pieces edge to edge */
static int run_of(const nt_t *x, const nt_t *o, int n, uint32_t *a, uint32_t *b) {
    int f = -1;
    for (int i = 0; i < n && f < 0; i++) if (o[i].p == x->p && o[i].on <= x->on + 1 && o[i].off + 1 >= x->off) f = i;
    for (int i = 0; i < n && f < 0; i++) if (o[i].p == x->p && o[i].on < x->off && o[i].off > x->on) f = i;
    if (f < 0) return 0;
    *a = o[f].on; *b = o[f].off;
    for (int more = 1; more; ) {
        more = 0;
        for (int i = 0; i < n; i++) {
            if (o[i].p != x->p || o[i].off + 1 < *a || o[i].on > *b + 1) continue;
            if (o[i].on < *a) { *a = o[i].on; more = 1; }
            if (o[i].off > *b) { *b = o[i].off; more = 1; }
        }
    }
    return 1;
}
static int joined(const nt_t *x, const nt_t *self, int sn, const nt_t *o, int on_) {
    uint32_t a, b, c, d;
    if (!run_of(x, self, sn, &a, &b) || !run_of(x, o, on_, &c, &d) || a + 1 < c || c + 1 < a || b + 1 < d || d + 1 < b) return 0;
    g_ties++;
    return 1;
}
static uint32_t g_str[4096]; static int g_strn;       /* the copy's own strikes, ratchet hits too (ticks from the song's top) */
static int on_strike(const nt_t *x) {
    for (int i = 0; i < g_strn; i++)
        if ((x->on + 1 >= g_str[i] && x->on <= g_str[i] + 1) || (x->off + 1 >= g_str[i] && x->off <= g_str[i] + 1)) { g_ties++; return 1; }
    return 0;
}
static void cap_at(nt_t *x, int n, uint32_t end) {
    for (int i = 0; i < n; i++) if (x[i].on < end && x[i].off > end) x[i].off = end;
}
static unsigned g_seq = 1;
static int bake_wait(hx_t *h, int t, int c, int m, int lane) {
    char v[64], want[32];
    snprintf(v, sizeof v, "%d %d %d 3 %d 1 %u", t, c, m, lane, ++g_seq);   /* (3 loops, wrapped: not read for a region) */
    hx_set_param(h, "bake", v);
    snprintf(want, sizeof want, "%u ", g_seq);
    for (int k = 0; k < 2000; k++) {
        hx_get_param(h, "bake_ready", v, sizeof v);
        HX_ASSERT(!strncmp(v, want, strlen(want)), "bake_ready answers another bake");
        if (atoi(v + strlen(want))) return atoi(v + strlen(want));
        hx_render(h, 1);
    }
    return 0;
}

static void dump(const clip_t *x, uint32_t off) {           /* SRB_DUMP=1: the copy's notes, before and after */
    printf("    copy: len %u tps %u from step %u:", x->length, x->ticks_per_step, (unsigned)off);
    for (int i = 0; i < x->note_count; i++) {
        const uint16_t sx = note_step(x->notes[i].tick, x->cap, x->ticks_per_step);
        printf(" %u@%u+%u/%02x%s%s", x->notes[i].pitch, (unsigned)x->notes[i].tick, x->notes[i].gate, x->notes[i].pad[1],
               x->step_iter[sx] ? "i" : "", x->step_ratchet[sx] > 1 ? "r" : "");
    }
    printf("\n");
}

/* The copy's effects (and Direction) automated, as a Combine's copy carries
 * its regions' or by hand: steps at random ticks, a glide now and then.
 * SRB_KEYS: a comma list of the settings to take. */
static const struct { const char *key; int16_t lo, hi; uint8_t arp; } AKEY[] = {      /* arp: 1 only with SEQ ARP on, 2 never */
    { "noteFX_octave", -1, 1, 0 }, { "noteFX_offset", -7, 7, 0 }, { "noteFX_velocity", -30, 30, 0 }, { "quantize", 0, 100, 2 },
    { "noteFX_gate", 40, 200, 2 }, { "harm_octaver", -1, 1, 0 }, { "harm_interval1", 0, 7, 0 }, { "harm_interval2", 0, 7, 0 },
    { "delay_time", 1, 8, 2 }, { "delay_level", 60, 127, 0 }, { "delay_repeats", 0, 3, 0 }, { "delay_vel_fb", -30, 30, 0 },
    { "delay_pitch_fb", 0, 4, 0 }, { "delay_gate_fb", 0, 10, 2 }, { "delay_retrig", 0, 1, 0 }, { "delay_clock_fb", -30, 30, 2 },
    { "seq_arp_style", 0, 4, 1 }, { "seq_arp_rate", 1, 5, 1 }, { "seq_arp_octaves", -1, 1, 1 }, { "seq_arp_gate", 30, 160, 1 },
    { "seq_arp_retrigger", 0, 1, 1 }, { "seq_arp_sync", 0, 1, 1 }, { "clip_playback_dir", 0, 3, 2 },
};
static uint16_t raw_of(int v, int lo, int hi) { return (uint16_t)(((long)(v - lo) * PA_VAL_MAX + (hi - lo) / 2) / (hi - lo)); }
static int automate(seq8_instance_t *I, int t, int c, uint32_t span, int arpd, int drum, int reps, char *desc, size_t dn) {
    const int want = 1 + (int)rnd(4);
    int made = 0, nosync = 0; size_t w = strlen(desc);
    for (int a = 0; a < want; a++) {
        const int q = (int)rnd(sizeof AKEY / sizeof AKEY[0]);
        const char *key = drum ? "all_lanes_playback_dir" : AKEY[q].key;
        char tg[64]; int idx = -1, tk;
        const char *only = getenv("SRB_KEYS");
        const int lo = drum ? 0 : AKEY[q].lo, hi = drum ? 3 : AKEY[q].hi;
        if (!drum && (AKEY[q].arp == 1 ? !arpd : AKEY[q].arp == 2 && arpd)) continue;
        if (only && !strstr(only, key)) continue;
        /* (Sync off: the steps start on a note, where its echoes fall too) */
        if (!strcmp(key, "seq_arp_sync")) { if (reps) continue; nosync = 1; }
        if (!strcmp(key, "delay_repeats") && nosync) continue;
        snprintf(tg, sizeof tg, "seq:%d:%s", t, key);
        HX_ASSERT(pa_target_is_seq(tg, &tk, &idx) && idx >= 0, "a setting");
        const pa_seq_def_t *d = &pa_seq_defs[idx];
        const int id = pa_target_id(I, tg);
        pa_entry_t *e = pa_get(I, t, c, id);
        HX_ASSERT(e, "its lane");
        if (e->count) continue;
        /* (a triplet Rate's steps fall on the notes' own ticks: the straight ones) */
        static const int RT[] = { 0, 1, 3, 5 };
        const int rate = !drum && !strcmp(key, "seq_arp_rate");
        int v = rate ? RT[rnd(4)] : lo + (int)rnd((uint32_t)(hi - lo + 1));
        const int glide = !d->stepped && !arpd && rnd(3) == 0, steps = 1 + (int)rnd(3);
        pa_set_point(e, 0, raw_of(v, d->min, d->max));
        w += (size_t)snprintf(desc + w, w < dn ? dn - w : 0, " | %s%s %d", key, glide ? "~" : "", v);
        for (int i = 0; i < steps; i++) {
            const uint32_t x = span * (uint32_t)(i + 1) / (uint32_t)(steps + 1) / 12u * 12u + 8u;
            const int nv = rate ? RT[rnd(4)] : lo + (int)rnd((uint32_t)(hi - lo + 1));
            if (glide) pa_set_point(e, x, raw_of(nv, d->min, d->max));
            else pa_set_pair(e, x, raw_of(v, d->min, d->max), raw_of(nv, d->min, d->max));
            w += (size_t)snprintf(desc + w, w < dn ? dn - w : 0, " @%u:%d", x, nv);
            v = nv;
        }
        made++;
    }
    return made;
}
static int settings_left(const seq8_instance_t *I, int t, int c) {
    int n = 0;
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &I->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && e->count && pa_target_is_seq(I->pa_targets[e->target], NULL, NULL)) n++;
    }
    return n;
}

/* a note of x's pitch starts with it (a tick either way) in the others: two on one tick, which a lane plays as one */
static int near_on(const nt_t *x, const nt_t *o, int n) {
    for (int i = 0; i < n; i++) if (o[i].p == x->p && o[i].on + 1 >= x->on && o[i].on <= x->on + 1) return 1;
    return 0;
}

int main(int argc, char **argv) {
    const int s0 = argc > 1 ? atoi(argv[1]) : 1, s1 = argc > 2 ? atoi(argv[2]) : 400;
    int fails = 0, efails = 0; long edits = 0, autos = 0, cmp = 0, tails = 0, slack = 0;
    for (int seed = s0; seed <= s1; seed++) {
        rs = (uint32_t)seed * 2654435761u;
        const int drum = seed & 1, t = drum ? 2 : 1;
        char desc[1024] = "", v[64], k[48];
        int w = 0;
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        static const int TPS[] = { 12, 24, 48 };
        const int tps = TPS[rnd(3)], R = 16 * (1 + (int)rnd(3));       /* the region, song steps */
        clip_t *cl;
        if (drum) { hx_set_param(h, "t2_l0_note_add", "0 100 6"); cl = &dl_w(I, I->tracks[2].drum_clips[0], 1)->clip; }
        else { hx_set_param(h, "t1_c0_step_0_toggle", "40 100"); cl = &I->tracks[1].clips[0]; }
        cl->note_count = 0; cl->ticks_per_step = (uint16_t)tps;
        cl->length = (uint16_t)(rnd(2) ? R * 24 / tps : 4 + (int)rnd(12)); cl->loop_start = 0;
        int nn = 1 + (int)rnd(5), ratch = 0;
        const int span = cl->length * tps;
        /* SEQ ARP: nothing starts or ends on one of its steps or beside one,
         * and no echo starts on another note's strike: each note keeps to a
         * place of its own in the 12 ticks every echo moves by (which of two
         * comes first is a matter of a sample) */
        const int arpd = !drum && rnd(4) == 0;
        if (arpd && nn > 4) nn = 4;
        int at = 0;
        for (int i = 0; i < nn; i++) {
            const uint8_t p = drum ? I->tracks[2].drum_lane_note[1] : (uint8_t)(36 + 11 * i);
            int tk = at + (int)rnd((uint32_t)(span / nn)), g = 1 + (int)rnd(drum ? 40 : 90);
            if (arpd) { tk = tk / 12 * 12 + 3 + 2 * i; g = (g / 12 + 1) * 12 + 1; }
            clip_insert_note(cl, (uint32_t)tk, (uint16_t)g, p, (uint8_t)(60 + rnd(60)));
            at += span / nn;
            w += snprintf(desc + w, sizeof desc - (size_t)w, " n%u@%d+%d", p, tk, g);
            const uint16_t sx = note_step((uint32_t)tk, cl->cap, (uint16_t)tps);
            if (rnd(5) == 0) { cl->step_iter[sx] = (uint8_t)(0x20 | (1u << rnd(2)) ) ; }
            if (!arpd && rnd(6) == 0) { cl->step_ratchet[sx] = (uint8_t)(2 + rnd(3)); ratch = 1; }
        }
        clip_build_steps_from_notes(cl);
        if (drum) { hx_set_param(h, "t2_c1_step_0_toggle", "1 1"); }
        else { hx_set_param(h, "t1_c1_step_0_toggle", "20 100"); hx_set_param(h, "t1_c1_step_5_toggle", "21 100"); }
        HX_ASSERT(sv_link_len(h, 0, t, 0, R) == 0, "linked");
        hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
        HX_ASSERT(sv_link_len(h, R + 32, 7, 1, 1) == 0, "the end");
        const int next = !drum && rnd(3) == 0;
        if (next) HX_ASSERT(sv_link_len(h, R, t, 1, 16) == 0, "a region after it");
        HX_ASSERT(sv_unique(h, 0) == 0, "made unique");
        const int split = rnd(4) == 0 ? 8 * (1 + (int)rnd((uint32_t)(R / 8 - 1))) : 0;
        if (split) HX_ASSERT(sv_split(h, split) == 0, "split");
        song_rb_entry_t e;
        HX_ASSERT(song_entry_at(h, t, (uint32_t)split, &e) >= 0 && e.slot < 0, "the copy");
        const int c = CLIP_HID0 + e.row;
        const int shortl = rnd(5) == 0;
        static const int DT12[] = { 2, 5, 7, 8 };
        const int dt = arpd ? DT12[rnd(4)] : (int)rnd(8), rep = rnd(5) ? 1 + (int)rnd(3) : 0, rt = (int)rnd(2);
        const int vel = rnd(3) ? 0 : (int)rnd(40) - 20;
        int off = 0, h1 = 0, pfb = 0, arp = 0, gate = 100;
        if (drum) {
            drum_lane_t *ln = dl_w(I, I->tracks[2].drum_clips[c], 1);
            HX_ASSERT(ln, "the copy's lane");
            if (shortl && ln->clip.length > 5) ln->clip.length = (uint16_t)(5 + rnd(4));
            ln->pfx_params.delay_level = 127; ln->pfx_params.repeat_times = rep; ln->pfx_params.delay_time_idx = dt;
            ln->pfx_params.delay_retrig = rt; ln->pfx_params.velocity_offset = vel;
            if (rnd(3) == 0) ln->pfx_params.gate_time = gate = 30 + (int)rnd(150);
        } else {
            if (shortl) { snprintf(k, sizeof k, "t1_c%d_length", c); snprintf(v, sizeof v, "%d", 5 + (int)rnd(6)); hx_set_param(h, k, v); }
            if (rnd(3) == 0) off = (int)rnd(14) - 7;
            if (rnd(4) == 0) h1 = 3 + (int)rnd(5);
            if (rnd(3) == 0) pfb = 1 + (int)rnd(4);
            if (arpd) arp = 1 + (int)rnd(4);
            if (!arpd && rnd(3) == 0) gate = 40 + (int)rnd(120);
            snprintf(k, sizeof k, "t1_c%d_pfx_set", c);
#define FX(name, val) do { snprintf(v, sizeof v, name " %d", val); hx_set_param(h, k, v); } while (0)
            FX("delay_level", 127); FX("delay_repeats", rep); FX("delay_time", dt); FX("delay_pitch_fb", pfb);
            FX("delay_retrig", rt); FX("noteFX_velocity", vel); FX("noteFX_offset", off); FX("noteFX_gate", gate);
            if (h1) FX("harm_interval1", h1);
            if (arp) FX("seq_arp_style", arp);
        }
        snprintf(desc + w, sizeof desc - (size_t)w, " | %s tps%d L%u R%d split%d short%d next%d dt%d rep%d rt%d vel%d off%d h%d pfb%d arp%d gate%d",
                 drum ? "drum" : "mel", tps, cl->length, R, split, shortl, next, dt, rep, rt, vel, off, h1, pfb, arp, gate);
        /* half of them: automation too (a lane baked alone leaves Direction's be) */
        const int aut = (seed >> 1) & 1 ? automate(I, t, c, ST(R), arpd, drum, rep, desc, sizeof desc) : 0;
        const int cut_ties = (rt && rep) || aut;
        autos += aut;
        hx_render(h, 4);
        const uint32_t end = ST(R + 32);
        play(h, (uint32_t)R + 32, g_a, &g_an);
        if (getenv("SRB_DUMP")) dump(drum ? &dl_r(I->tracks[2].drum_clips[c], 1)->clip : &I->tracks[1].clips[c], e.off);
        g_strn = 0;
        if (strstr(desc, "playback_dir")) {
            /* Direction is automated: where the notes fall with no echo made */
            drum_lane_t *ln = drum ? dl_w(I, I->tracks[2].drum_clips[c], 1) : NULL;
            int *rp = drum ? &ln->pfx_params.repeat_times : &I->tracks[1].clips[c].pfx_params.repeat_times;
            const int was = *rp;
            pa_entry_t *le = drum ? NULL : pa_find(I, 1, c, pa_target_id(I, "seq:1:delay_repeats"));
            const uint8_t fl = le ? le->flags : 0;
            *rp = 0;
            if (le) le->flags &= (uint8_t)~PA_FLAG_ACTIVE;
            play(h, (uint32_t)R + 32, g_b, &g_bn);
            for (int i = 0; i < g_bn && g_strn < 4096; i++) if (g_b[i].kind == 0) g_str[g_strn++] = g_b[i].tick;
            *rp = was;
            if (le) le->flags = fl;
        } else {
            const clip_t *x = drum ? &dl_r(I->tracks[2].drum_clips[c], 1)->clip : &I->tracks[1].clips[c];
            const uint32_t cyc = (uint32_t)x->length * x->ticks_per_step;
            for (int i = 0; i < x->note_count; i++) {
                const int rr = x->step_ratchet[note_step(x->notes[i].tick, x->cap, x->ticks_per_step)];
                for (uint32_t at0 = 0; at0 < ST(R); at0 += cyc)
                    for (int q = 0; q < (rr > 1 ? rr : 1) && g_strn < 4096; q++)
                        g_str[g_strn++] = ST(split) - ST(e.off) + at0 + x->notes[i].tick + (uint32_t)(q * (rr > 1 ? x->ticks_per_step / rr : 0));
            }
        }
        if (getenv("SRB_DUMP")) for (int i = 0; i < g_an; i++) printf(" %s%u@%u", g_a[i].kind ? "-" : "+", g_a[i].a, g_a[i].tick);
        const int r = bake_wait(h, t, c, drum ? (!aut && rnd(2) ? 1 : 2) : 0, 1);
        if (r != 1) { printf("  seed %d: the bake answered %d:%s\n", seed, r, desc); fails++; hx_destroy(h); continue; }
        {
            if (drum) HX_ASSERT(dl_r(I->tracks[2].drum_clips[c], 1)->pfx_params.repeat_times == 0, "the lane's effects reset");
            else {
                const clip_pfx_params_t *x = &I->tracks[1].clips[c].pfx_params;
                HX_ASSERT(x->repeat_times == 0 && x->velocity_offset == 0 && x->note_offset == 0 && x->gate_time == 100
                          && x->harmonize_1 == 0 && x->seq_arp_style == 0, "the copy's effects reset");
            }
        }
        HX_ASSERT(!settings_left(I, t, c), "the automation written in is gone");
        if (getenv("SRB_DUMP")) dump(drum ? &dl_r(I->tracks[2].drum_clips[c], 1)->clip : &I->tracks[1].clips[c], e.off);
        play(h, (uint32_t)R + 32, g_b, &g_bn);
        HX_ASSERT(!sn_stuck("baked"), "no note left sounding");
        static nt_t A[EV_MAX], B[EV_MAX];
        static char used[EV_MAX];
        const int an = to_notes(g_a, g_an, A, end), bn = to_notes(g_b, g_bn, B, end);
        if (next) { cap_at(A, an, ST(R)); cap_at(B, bn, ST(R)); }
        if (split) { cap_at(A, an, ST(split)); cap_at(B, bn, ST(split)); }
        int bad = 0;
        memset(used, 0, sizeof used);
        for (int pass = 0; pass < 2 && (pass == 0 || bad); pass++) {
            memset(used, 0, sizeof used); int nb = 0;
            if (pass) printf("  seed %d (clip %d):%s\n", seed, c, desc);
            for (int j = 0; j < bn; j++) {
                int q = -1;
                for (int i = 0; i < an && q < 0; i++)
                    if (!used[i] && A[i].p == B[j].p && A[i].v == B[j].v && A[i].on + 1 >= B[j].on && A[i].on <= B[j].on + 1
                        && (drum || (A[i].off + 1 >= B[j].off && A[i].off <= B[j].off + 1))) q = i;   /* (a lane's echo lengths: as a Session bake's) */
                if (q < 0 && (B[j].on == B[j].off || joined(&B[j], B, bn, A, an) || (cut_ties && on_strike(&B[j])))) continue;
                if (q < 0) { nb++; if (pass && nb <= 12) printf("    only baked: %u v%u @%u-%u\n", B[j].p, B[j].v, B[j].on, B[j].off); }
                else { used[q] = 1; if (!pass) { slack += A[q].on != B[j].on || (!drum && A[q].off != B[j].off); tails += B[j].on >= ST(R); } }
            }
            for (int i = 0; i < an; i++) if (!used[i] && A[i].on != A[i].off && !joined(&A[i], A, an, B, bn) && !(cut_ties && on_strike(&A[i]))) { nb++; if (pass && nb <= 24) printf("    only live:  %u v%u @%u-%u\n", A[i].p, A[i].v, A[i].on, A[i].off); }
            bad = nb;
        }
        cmp += an;
        fails += bad != 0;
        if (!bad) {
            /* the baked copy cut in two, or merged with the region after it (or
             * with one put there): it plays on as it did, its tail too. (A
             * ratchet cut where an unbaked region ends is Merge's: not here) */
            const int op = (int)rnd(3);
            int cut = 0, ok = 1;
            if (op == 0) {
                cut = 1 + (int)rnd((uint32_t)R - 1);
                if (cut == split || (ratch && cut < split)) cut = -1;   /* (a ratchet cut by an edge stops there, baked or not) */
                else ok = sv_split(h, cut) == 0;
            } else if (op == 1 && (next || (split && !ratch))) ok = sv_combine(h, 0, next ? R : split) == 0;
            else if (op == 2) {                     /* one that leaves its echoes be (no Retrig), or drops or takes them */
                char fx[64];
                const int other = (int)rnd(3);
                snprintf(fx, sizeof fx, "delay_retrig %d", other == 1);
                if (!next) {
                    ok = sv_link_len(h, R, t, drum ? 0 : 1, 16) == 0 && sv_unique(h, R) == 0 && song_entry_at(h, t, (uint32_t)R, &e) >= 0;
                    if (drum) dl_w(I, I->tracks[2].drum_clips[CLIP_HID0 + e.row], 1)->pfx_params.delay_retrig = other == 1;
                    else { snprintf(k, sizeof k, "t1_c%d_pfx_set", CLIP_HID0 + e.row); hx_set_param(h, k, fx); if (other == 2) hx_set_param(h, k, "seq_arp_style 1"); }
                }
                play(h, (uint32_t)R + 32, g_b, &g_bn);
                ok = ok && sv_combine(h, 0, R) == 0;
            } else cut = -1;
            if (!ok) printf("  seed %d op %d: refused (R %d split %d next %d cut %d job %d):%s\n", seed, op, R, split, next, cut, I->song.job_err, desc);
            HX_ASSERT(ok, "the baked copy split, or merged");
            if (cut >= 0) {
                static nt_t D[EV_MAX];
                int nb = 0;
                hx_render(h, 400);
                play(h, (uint32_t)R + 32, g_a, &g_an);
                HX_ASSERT(!sn_stuck("edited"), "no note left sounding");
                if (getenv("SRB_DUMP")) {
                    printf("\n  before:"); for (int i = 0; i < g_bn; i++) printf(" %s%u@%u", g_b[i].kind ? "-" : "+", g_b[i].a, g_b[i].tick);
                    printf("\n  after:"); for (int i = 0; i < g_an; i++) printf(" %s%u@%u", g_a[i].kind ? "-" : "+", g_a[i].a, g_a[i].tick);
                    song_entry_at(h, t, 0, &e); printf("\n"); if (!drum) dump(&I->tracks[1].clips[CLIP_HID0 + e.row], e.off); printf("\n");
                }
                const int b2 = to_notes(g_b, g_bn, B, end), dn = to_notes(g_a, g_an, D, end);
                memset(used, 0, sizeof used);
                for (int j = 0; j < dn; j++) {
                    int q = -1;
                    for (int i = 0; i < b2 && q < 0; i++)
                        if (!used[i] && B[i].p == D[j].p && B[i].v == D[j].v && B[i].on + 1 >= D[j].on && B[i].on <= D[j].on + 1
                            && (drum || (B[i].off + 1 >= D[j].off && B[i].off <= D[j].off + 1))) q = i;
                    if (q >= 0 || D[j].on == D[j].off) { if (q >= 0) used[q] = 1; }
                    else { if (!nb++) printf("  seed %d, then %s %d (R %d split %d next %d):%s\n", seed, op ? op == 1 ? "merged" : "merged, put there" : "split at", cut, R, split, next, desc);
                           if (nb < 8) printf("    only after:  %u v%u @%u-%u\n", D[j].p, D[j].v, D[j].on, D[j].off); }
                }
                for (int i = 0; i < b2; i++) if (!used[i] && B[i].on != B[i].off && !(drum && near_on(&B[i], D, dn))) { if (!nb++) printf("  seed %d, then %s %d (R %d split %d next %d):%s\n", seed, op ? op == 1 ? "merged" : "merged, put there" : "split at", cut, R, split, next, desc);
                    if (nb < 16) printf("    only before: %u v%u @%u-%u\n", B[i].p, B[i].v, B[i].on, B[i].off); }
                if (nb) efails++;
                edits++;
            }
        }
        hx_destroy(h);
    }
    printf("  region bake, seeds %d..%d: %d failed, %ld notes compared (%ld past the region), %ld a tick apart, %ld ties\n", s0, s1, fails, cmp, tails, slack, g_ties);
    printf("  then split or merged: %ld, %d failed\n", edits, efails);
    HX_ASSERT(autos > 0 || s1 - s0 < 4 || getenv("SRB_KEYS"), "control: some were automated");
    HX_ASSERT(g_ties * 10 < cmp, "control: the ties stay the exception");
    HX_ASSERT(cmp > 0 && (tails > 0 || argc > 1), "control: notes compared, some past the region's end");
    HX_ASSERT(fails == 0, "a baked copy starts and ends every note as it did");
    HX_ASSERT(efails == 0, "split or merged after, it plays on as it did");
    printf("PASS: song region bake fuzz\n");
    return 0;
}
