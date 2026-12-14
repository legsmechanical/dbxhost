/* tests/bake_fuzz.h — what the bake fuzzers share (a region's copy:
 * test_song_region_bake_fuzz.c; a Session clip: test_bake_automation.c): notes
 * as they are heard, the same-tick ties, and a clip's effects automated at
 * random. */
#ifndef BAKE_FUZZ_H
#define BAKE_FUZZ_H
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
#endif
