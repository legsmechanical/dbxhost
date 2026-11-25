/* tests/test_flatten_fuzz.c — Flatten, random songs (fixed seeds): a track of
 * two to four regions (two Session clips sharing their play effects and step
 * size: notes, length, loop start, direction and Audio style each their own;
 * regions looping or playing once, offsets, gaps between them) plays, is
 * flattened, plays again, and must sound the same — note-ons exact. */
#include "unroll_fuzz.h"

static long g_total;
static int g_full_at;
static void dump(seq8_instance_t *inst, const char *what) {
    printf("  -- %s\n", what);
    for (int i = 0; i < inst->song.rg_n[1]; i++) {
        const song_rg_t *r = &inst->song.rg[1][i];
        const int c = CLIP_HID0 + r->row;
        printf("   rg %d: start %u len %u off %u loop %u row %u\n", i, r->start, r->len, r->off, r->loop, r->row);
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
        const int tps = TPS[rnd(4)];
        const int qq = (int)rnd(4), q = qq == 0 ? 0 : qq == 1 ? 100 : (int)rnd(99) + 1;
        char desc[1024]; int dn = snprintf(desc, sizeof desc, "tps%d q%d", tps, q);
        for (int c = 0; c < 2; c++) {
            char k[48];
            snprintf(k, sizeof k, "t1_c%d_step_0_toggle", c);
            hx_set_param(h, k, "60 100");
            clip_t *cl = &inst->tracks[1].clips[c];
            const int L = 1 + rnd(tps >= 96 ? 6 : 14), ls = rnd(3) ? 0 : rnd(6);
            const int dir = rnd(3) ? 0 : rnd(4), aud = rnd(2);
            cl->note_count = 0;
            cl->ticks_per_step = tps; cl->length = L; cl->loop_start = ls;
            cl->playback_dir = dir; cl->playback_audio_reverse = aud;
            cl->pp_dir_state = initial_pp_dir(dir);
            cl->pfx_params.quantize = q;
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
        const int nr = 2 + rnd(3), grid = tps > 24 ? tps / 24 : 1;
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
            bad = cmp_notes(0) != 0;
            for (int cc = 20; cc <= 22 && !bad; cc++) bad = cmp_cc((uint8_t)cc, ST(last_end), 0) != 0;
            if (!bad) bad = cmp_cc(255, ST(last_end), 0) != 0;
        }
        if (bad) {
            fails++;
            if (verbose) {
                printf("  seed %d: err %d regions %d — %s\n", seed, err, inst->song.rg_n[1], desc);
                if (err == SONG_JOB_OK) {
                    cmp_notes(1);
                    for (int cc = 20; cc <= 22; cc++) cmp_cc((uint8_t)cc, ST(last_end), 1);
                    cmp_cc(255, ST(last_end), 1);
                }
            }
        }
        hx_destroy(h);
    }
    printf("  flatten fuzz %d..%d: %d failed, %d skipped (regions written in: not built), %ld note-ons compared, %d refused (pressure past 512 points)\n", s0, s1, fails, skipped, g_total, g_full_at);
    return fails;
}

int main(int argc, char **argv) {
    const int s0 = argc > 1 ? atoi(argv[1]) : 1, s1 = argc > 2 ? atoi(argv[2]) : 150;
    g_cc_unsent_ok = 1;
    const int fails = fuzz(s0, s1, 1);
    HX_ASSERT(fails == 0, "flatten fuzz: every song sounds the same flattened");
    printf("PASS: flatten fuzz (seeds %d..%d)\n", s0, s1);
    return 0;
}
