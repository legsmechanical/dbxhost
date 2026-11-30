/* tests/test_flatten_fuzz.c — Flatten, random songs (fixed seeds): a track of
 * two to four regions (two Session clips sharing their play effects and step
 * size: notes, length, loop start, direction and Audio style each their own;
 * regions looping or playing once, offsets, gaps between them) plays, is
 * flattened, plays again, and must sound the same — note-ons exact. */
#include "unroll_fuzz.h"

static long g_total, g_restrike, g_jitter;
static int g_fx, g_stuck;   /* g_stuck: songs whose live play left a note sounding (sn_stuck) */
static uint32_t g_w0, g_w1 = UINT32_MAX;
/* Live, a pitch already sounding is not struck again (pfx_emit's count); a
 * note written in is its own note, so it is — as Bake writes it. A note-on
 * only in the flattened play, of a pitch the live play had sounding then, is
 * that and nothing else: counted, not failed. Returns the other differences. */
static int sounding(const ev_t *e, int n, uint8_t p, uint32_t t) {
    int c = 0;
    for (int i = 0; i < n && e[i].tick <= t; i++) {
        if (e[i].a != p) continue;
        if (e[i].kind == 0 && e[i].tick < t) c++;
        else if (e[i].kind == 3 && e[i].tick < t && c > 0) c--;
    }
    return c > 0;
}
static int cmp_live(int verbose) {
    static ev_t A[EV_MAX], B[EV_MAX]; int an = 0, bn = 0, bad = 0;
    for (int i = 0; i < g_an; i++) if (!g_a[i].kind) A[an++] = g_a[i];
    for (int i = 0; i < g_bn; i++) if (!g_b[i].kind) B[bn++] = g_b[i];
    qsort(A, an, sizeof *A, evcmp); qsort(B, bn, sizeof *B, evcmp);
    int i = 0, j = 0;
    while (i < an || j < bn) {
        int c = i >= an ? 1 : j >= bn ? -1 : evcmp(&A[i], &B[j]);
        if (c == 0) { i++; j++; continue; }
        if (c > 0 && sounding(g_a, g_an, B[j].a, B[j].tick)) { g_restrike++; j++; continue; }
        /* an echo: playback times it in samples, so it lands within a tick of its tick */
        if (g_fx && c > 0) {
            int k = -1;
            for (int q = i; q < an && A[q].tick <= B[j].tick + 1; q++)
                if (A[q].a == B[j].a && A[q].b == B[j].b && A[q].tick + 1 >= B[j].tick && !A[q].kind) { k = q; break; }
            if (k >= 0) { A[k].kind = 9; g_jitter++; j++; continue; }
        }
        if (c < 0 && A[i].kind == 9) { i++; continue; }
        bad++;
        if (verbose && bad <= 6) {
            if (c < 0) printf("    only looping: pitch %u @%u\n", A[i].a, A[i].tick);
            else       printf("    only flattened: pitch %u @%u\n", B[j].a, B[j].tick);
        }
        if (c < 0) i++; else j++;
    }
    return bad;
}
static int g_full_at;
static void dump(seq8_instance_t *inst, const char *what) {
    printf("  -- %s\n", what);
    for (int i = 0; i < inst->song.rg_n[1]; i++) {
        const song_rg_t *r = &inst->song.rg[1][i];
        const int c = CLIP_HID0 + r->row;
        printf("   rg %d: start %u len %u off %u loop %u row %u\n", i, r->start, r->len, r->off, r->loop, r->row);
        {
            const clip_t *cl = &inst->tracks[1].clips[c];
            printf("     clip L%u ls%u tps%u dir%u q%d gt%d arp%d/r%d/g%d sync%d rt%d:", cl->length, cl->loop_start, cl->ticks_per_step, cl->playback_dir,
                   cl->pfx_params.quantize, cl->pfx_params.gate_time, cl->pfx_params.seq_arp_style, cl->pfx_params.seq_arp_rate,
                   cl->pfx_params.seq_arp_gate, cl->pfx_params.seq_arp_sync, cl->pfx_params.seq_arp_retrigger);
            for (int q = 0; q < cl->note_count; q++) printf(" %u/g%u/p%u", cl->notes[q].tick, cl->notes[q].gate, cl->notes[q].pitch);
            printf("\n");
        }
        for (int k = 0; k < PA_MAX_ENTRIES; k++) {
            const pa_entry_t *e = &inst->pa_entries[k];
            if (!e->used || e->track != 1 || e->clip != c) continue;
            printf("     %s f%02x ll%u lo%u rs%u:", inst->pa_targets[e->target], e->flags, e->loop_len, e->loop_off, e->resolution);
            for (int q = 0; q < e->count; q++) printf(" %u:%u", e->points[q].tick, e->points[q].val);
            printf("\n");
        }
        const at_auto_t *a = at_r(&inst->tracks[1], c);
        for (int l = 0; l < AT_MAX_LANES; l++) if (a->pitch[l] != AT_LANE_FREE && a->count[l]) {
            printf("     at p%u ll%u:", a->pitch[l], a->loop_len);
            for (int q = 0; q < a->count[l]; q++) printf(" %u:%u", a->ticks[l][q], a->vals[l][q]);
            printf("\n");
        }
    }
}
static int flatten(hx_t *h, int t) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char v[16];
    snprintf(v, sizeof v, "%d", t);
    hx_set_param(h, "song_flatten", v);
    int k;
    for (k = 0; k < 40000 && (inst->song.fl.busy || inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    return k;
}

static int fuzz(int s0, int s1, int verbose) {
    static const int TPS[] = { 12, 24, 48, 96 };
    int fails = 0, skipped = 0;
    for (int seed = s0; seed <= s1; seed++) {
        rs = (uint32_t)seed * 2654435761u;
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        const int tps0 = TPS[rnd(4)], differ = rnd(2);   /* differ: the second clip its own effects and step */
        const int qq = (int)rnd(4), q = qq == 0 ? 0 : qq == 1 ? 100 : (int)rnd(99) + 1;
        char desc[1024]; int dn = snprintf(desc, sizeof desc, "tps%d q%d%s", tps0, q, differ ? " differ" : "");
        for (int c = 0; c < 2; c++) {
            char k[48];
            snprintf(k, sizeof k, "t1_c%d_step_0_toggle", c);
            hx_set_param(h, k, "60 100");
            clip_t *cl = &inst->tracks[1].clips[c];
            const int tps = c && differ && rnd(2) ? TPS[rnd(4)] : tps0;
            const int L = 1 + rnd(tps >= 96 ? 6 : 14), ls = rnd(3) ? 0 : rnd(6);
            const int dir = rnd(3) ? 0 : rnd(4), aud = rnd(2);
            cl->note_count = 0;
            cl->ticks_per_step = tps; cl->length = L; cl->loop_start = ls;
            cl->playback_dir = dir; cl->playback_audio_reverse = aud;
            cl->pp_dir_state = initial_pp_dir(dir);
            cl->pfx_params.quantize = q;
            if (c && differ) {                    /* effects that play the same every time */
                clip_pfx_params_t *p = &cl->pfx_params;
                p->quantize = rnd(2) ? q : (int)rnd(101);
                p->octave_shift = (int)rnd(3) - 1; p->note_offset = (int)rnd(9) - 4;
                p->velocity_offset = (int)rnd(61) - 30; p->gate_time = 20 + (int)rnd(200);
                p->note_length_mode = rnd(3) ? 0 : (uint8_t)(1 + rnd(8));
                if (rnd(2)) { p->harmonize_1 = (int)rnd(13) - 6; p->octaver = (int)rnd(3) - 1; }
                if (g_fx & 1 && rnd(2)) {         /* echoes */
                    p->repeat_times = 1 + (int)rnd(4); p->delay_level = 40 + (int)rnd(80);
                    p->delay_time_idx = (int)rnd(10); p->fb_note = (int)rnd(5) - 2; p->fb_velocity = (int)rnd(21) - 10;
                    p->delay_retrig = (int)rnd(2);
                    if (getenv("FLFG") && rnd(2)) p->fb_gate_time = 1 + (int)rnd(5);   /* FLFG: a fixed echo Gate too */
                    dn += snprintf(desc + dn, sizeof desc - dn, " dly%d/%d/t%d rt%d fg%d", p->repeat_times, p->delay_level, p->delay_time_idx, p->delay_retrig, p->fb_gate_time);
                }
                if (g_fx & 2 && rnd(2)) {         /* an arpeggio (not the random styles) */
                    p->seq_arp_style = 1 + (int)rnd(7); p->seq_arp_rate = (int)rnd(6); p->seq_arp_gate = 20 + (int)rnd(120);
                    dn += snprintf(desc + dn, sizeof desc - dn, " arp%d/r%d/g%d", p->seq_arp_style, p->seq_arp_rate, p->seq_arp_gate);
                }
                dn += snprintf(desc + dn, sizeof desc - dn, " | fx q%d o%d n%d v%d g%d len%d h%d", p->quantize, p->octave_shift,
                               p->note_offset, p->velocity_offset, p->gate_time, p->note_length_mode, p->harmonize_1);
            }
            const int nn = 1 + rnd(5);
            for (int i = 0; i < nn; i++) {
                const int st = ls + rnd(L), mi = (int)rnd(tps) - tps / 2;
                int tk = st * tps + mi; if (tk < 0) tk = 0;
                clip_insert_note(cl, tk, 1 + rnd(tps * 3), 40 + c * 10 + i, 100);
            }
            clip_build_steps_from_notes(cl);
            for (int i = 0; i < 2; i++) if (rnd(3) == 0) {
                const int st = ls + rnd(L), len = 1 + rnd(4), idx = 1 + rnd(len);
                cl->step_iter[st] = len << 4 | idx;
            }
            if (rnd(3) == 0) cl->step_ratchet[ls + rnd(L)] = (uint8_t)(2 + rnd(3));   /* a ratchet */
            dn += snprintf(desc + dn, sizeof desc - dn, " | c%d L%d ls%d dir%d aud%d n%d", c, L, ls, dir, aud, nn);
            /* an automation lane: cc 20 on both clips (joined), or cc 21 on one (gaps) */
            if (rnd(2)) {
                const int cc = rnd(2) ? 20 : 21 + c, np = 2 + rnd(3);
                for (int i = 0; i < np; i++) {
                    char v[64];
                    snprintf(v, sizeof v, "%d cc:%d %d %d", c, cc, i ? (int)rnd((uint32_t)(L * tps)) : 0, (int)rnd(16000));
                    hx_set_param(h, "t1_pa_set", v);
                }
                char tg[16]; snprintf(tg, sizeof tg, "cc:%d", cc);
                pa_entry_t *pe = lane(inst, 1, c, tg);
                if (pe && rnd(2)) {                   /* a Scale: kept, or written into the values */
                    pe->scale_off = (int8_t)((int)rnd(150) - 75);
                    if (rnd(2)) pe->scale_ctr1 = (uint16_t)(1 + rnd(16000));   /* bipolar, about a centre */
                }
                dn += snprintf(desc + dn, sizeof desc - dn, " cc%d s%d", cc, pe ? pe->scale_off : 0);
            }
            /* pad pressure */
            if (rnd(3) == 0) {
                for (int i = 0; i < 20; i++) hx_render(h, 1);
                at_auto_t *a = at_w(inst, &inst->tracks[1], c);
                if (a) {
                    a->pitch[0] = AT_LANE_CHAN; a->count[0] = 3;
                    a->ticks[0][0] = rnd(tps); a->vals[0][0] = 10 + rnd(100);
                    a->ticks[0][1] = a->ticks[0][0] + 1 + rnd(L * tps); a->vals[0][1] = rnd(127);
                    a->ticks[0][2] = a->ticks[0][1] + 1 + rnd(L * tps); a->vals[0][2] = rnd(127);
                    dn += snprintf(desc + dn, sizeof desc - dn, " at");
                }
            }
        }
        /* the regions: starts on the clips' grid, gaps between some */
        const int nr = 2 + rnd(3), grid = tps0 > 24 ? tps0 / 24 : 1;
        int at = rnd(3) * grid * (int)rnd(4), last_end = 0;
        for (int i = 0; i < nr; i++) {
            const int len = (1 + rnd(24)) * grid, src = rnd(2), loop = rnd(3) != 0;
            song_put_live(h, 1, src, at, len, loop);
            const int ri = inst->song.rg_n[1] - 1;
            const int off = rnd(3) ? 0 : (int)rnd(20);
            if (off) { char v[32]; snprintf(v, sizeof v, "1 %d %d", ri, off); hx_set_param(h, "song_rgoff", v); }
            dn += snprintf(desc + dn, sizeof desc - dn, " | r%d@%d+%d c%d loop%d off%d", i, at, len, src, loop, off);
            last_end = at + len;
            at = last_end + (rnd(2) ? 0 : (int)rnd(10) * grid);
        }
        hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
        song_put(h, 7, 1, last_end, 1, 1);
        play(h, (uint32_t)last_end, g_a, &g_an);
        if (sn_stuck(NULL)) {               /* the live play left a note sounding */
            g_stuck++;
            if (verbose) { printf("  seed %d: the live play left notes sounding —%s\n", seed, desc); sn_stuck("live"); }
        }
        int ons = 0;
        for (int i = 0; i < g_an; i++) ons += !g_a[i].kind;
        g_total += ons;
        if (getenv("FLDBG")) dump(inst, "before");
        flatten(h, 1);
        if (getenv("FLDBG")) dump(inst, "after");
        const int err = inst->song.job_err;
        if (err == SONG_JOB_DIFFERS) { skipped++; hx_destroy(h); continue; }
        if (err == SONG_JOB_NOTES && strstr(desc, " at")) { g_full_at++; hx_destroy(h); continue; }   /* pressure past its 512 points: refused, said */
        int bad = err != SONG_JOB_OK || inst->song.rg_n[1] != 1;
        if (!bad) {
            play(h, (uint32_t)last_end, g_b, &g_bn);
            bad = cmp_live(0) != 0;
            for (int cc = 20; cc <= 22 && !bad; cc++) bad = cmp_cc((uint8_t)cc, ST(last_end), 0) != 0;
            if (!bad) bad = cmp_cc(255, ST(last_end), 0) != 0;
        }
        if (bad) {
            fails++;
            if (verbose) {
                printf("  seed %d: err %d regions %d — %s\n", seed, err, inst->song.rg_n[1], desc);
                if (err == SONG_JOB_OK) {
                    if (getenv("FLONS")) {
                        printf("   looping:"); for (int i = 0, k = 0; i < g_an && k < 400; i++) if (g_a[i].tick >= g_w0 && g_a[i].tick <= g_w1) if (g_a[i].kind == 0 || g_a[i].kind == 3) { printf(g_a[i].kind ? " -%u@%u" : " %u/%u@%u", g_a[i].a, g_a[i].kind ? g_a[i].tick : g_a[i].b, g_a[i].tick); k++; }
                        printf("\n   flat:   "); for (int i = 0, k = 0; i < g_bn && k < 400; i++) if (g_b[i].tick >= g_w0 && g_b[i].tick <= g_w1) if (g_b[i].kind == 0 || g_b[i].kind == 3) { printf(g_b[i].kind ? " -%u@%u" : " %u/%u@%u", g_b[i].a, g_b[i].kind ? g_b[i].tick : g_b[i].b, g_b[i].tick); k++; }
                        printf("\n");
                    }
                    cmp_live(1);
                    for (int cc = 20; cc <= 22; cc++) cmp_cc((uint8_t)cc, ST(last_end), 1);
                    cmp_cc(255, ST(last_end), 1);
                }
            }
        }
        hx_destroy(h);
    }
    printf("  flatten fuzz %d..%d (fx %d): %d live plays left a note sounding\n", s0, s1, g_fx, g_stuck);
    printf("  flatten fuzz %d..%d: %d failed, %d skipped (regions written in: not built), %ld note-ons compared, %d refused (pressure past 512 points), %ld re-strikes of a sounding pitch, %ld echoes a tick off\n", s0, s1, fails, skipped, g_total, g_full_at, g_restrike, g_jitter);
    return fails;
}

int main(int argc, char **argv) {
    const int s0 = argc > 1 ? atoi(argv[1]) : 1, s1 = argc > 2 ? atoi(argv[2]) : 150;
    g_cc_unsent_ok = 1;
#ifndef FLATTEN_FX
#define FLATTEN_FX 0
#endif
    g_fx = getenv("FLFX") ? atoi(getenv("FLFX")) : FLATTEN_FX;
    if (getenv("FLWIN")) sscanf(getenv("FLWIN"), "%u,%u", &g_w0, &g_w1);
    const int fails = fuzz(s0, s1, 1);
    HX_ASSERT(g_stuck == 0, "flatten fuzz: no live play leaves a note sounding");
    HX_ASSERT(fails == 0, "flatten fuzz: every song sounds the same flattened");
    printf("PASS: flatten fuzz (seeds %d..%d%s)\n", s0, s1, g_fx == 3 ? ", echoes and arpeggios" : g_fx == 1 ? ", echoes" : g_fx == 2 ? ", arpeggios" : "");
    return 0;
}
