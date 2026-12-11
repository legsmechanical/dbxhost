/* tests/test_live_arp_last_note_keeps_its_gate.c — letting go of the last pad
 * leaves the LIVE ARP's sounding note to end at its gate, like every other
 * note the arp plays.
 *
 * Ruled 2026-12-11: every arp note lasts its step x the gate %. Before, the
 * release that emptied the held buffer cut the sounding note on the spot
 * (live_note_off -> tarp_silence), so moving from one chord to the next
 * shortened the note before the move and lengthened the gap.
 *
 * Checked: the note's length at the output, for gate 50 / 100 / 150, two
 * rates, released at several points inside a step. And what still ends it
 * early: the next chord's first note, and the arp being switched off.
 * Controls: no note is left sounding and the refcount is clear. */
#include "harness.h"

#define BPM 166.0
/* render blocks a span of ticks takes at BPM (128-frame blocks, 44.1 kHz) */
static double ticks_to_blocks(double ticks) {
    return ticks * (60.0 / (BPM * 96.0)) / (128.0 / 44100.0);
}

typedef struct { hx_t *h; seq8_instance_t *inst; seq8_track_t *tr; } rig_t;

static rig_t rig(int rate, int gate) {
    rig_t r;
    r.h = hx_create(NULL);
    HX_ASSERT(r.h, "create failed");
    r.inst = (seq8_instance_t *)r.h->inst;
    r.tr = &r.inst->tracks[1];
    r.inst->active_track = 1;
    hx_set_param(r.h, "t1_route", "schwung");
    hx_set_param(r.h, "bpm", "166");
    hx_set_bpm(r.h, (float)BPM);
    hx_set_param(r.h, "t1_padmap",
        "60 61 62 63 64 65 66 67 68 69 70 71 72 73 74 75 "
        "76 77 78 79 80 81 82 83 84 85 86 87 88 89 90 91");
    hx_set_param(r.h, "t1_tarp_style", "1");
    HX_ASSERT(r.tr->tarp_on, "control: LIVE ARP on");
    char v[8];
    snprintf(v, sizeof v, "%d", rate);  hx_set_param(r.h, "t1_tarp_rate", v);
    snprintf(v, sizeof v, "%d", gate);  hx_set_param(r.h, "t1_tarp_gate", v);
    hx_set_param(r.h, "t1_tarp_sync", "0");
    HX_ASSERT(r.tr->tarp.gate_pct == gate, "control: gate set");
    hx_render(r.h, 50);
    hx_clear_capture(r.h);
    return r;
}

static void send(rig_t *r, uint8_t st, uint8_t p) {
    const uint8_t m[3] = { st, p, st == 0x90 ? 100 : 0 };
    hx_send_midi(r->h, m, 3, MOVE_MIDI_SOURCE_INTERNAL);
}

static void to_block_after_fire(rig_t *r) {
    uint32_t f = r->tr->tarp.fire_count;
    int g = 0;
    while (r->tr->tarp.fire_count == f && g++ < 4000) hx_render(r->h, 1);
}

/* the last on of pitch p, its matching off (block numbers), stuck count */
static int scan(rig_t *r, int p, int *on_blk, int *off_blk) {
    int sounding[128] = { 0 };
    *on_blk = *off_blk = -1;
    for (int i = 0; i < hx_stub_event_count(); i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind == HX_PARAM_SET || (e->bytes[1] & 0x0F) != r->tr->channel) continue;
        uint8_t st = e->bytes[1] & 0xF0, q = e->bytes[2] & 0x7F;
        if (st == 0x90 && e->bytes[3] > 0) {
            sounding[q]++;
            if (q == p) { *on_blk = e->block; *off_blk = -1; }
        } else if ((st == 0x80 || st == 0x90) && sounding[q] > 0) {
            sounding[q]--;
            if (q == p) *off_blk = e->block;
        }
    }
    int left = 0;
    for (int q = 0; q < 128; q++) left += sounding[q] + r->tr->pfx.pitch_refcount[q];
    return left;
}

static void done(rig_t *r) { hx_destroy(r->h); }

int main(void) {
    static const int rates[] = { 1, 3 };          /* 1/16, 1/8 */
    static const int gates[] = { 50, 100, 150 };
    int cases = 0, short_cut = 0, shown = 0;
    for (int ri = 0; ri < 2; ri++)
        for (int gi = 0; gi < 3; gi++)
            for (int w = 0; w < 12; w += 3) {
                int rate = rates[ri], gate = gates[gi];
                rig_t r = rig(rate, gate);
                send(&r, 0x90, 72);
                to_block_after_fire(&r);
                hx_render(r.h, w);
                HX_ASSERT(r.tr->tarp.sounding_active, "control: a note sounds at the release");
                int pitch = r.tr->tarp.sounding_pitch;   /* pad 72 plays the pad map's pitch */
                send(&r, 0x80, 72);
                hx_render(r.h, 600);
                int on = 0, off = 0;
                int left = scan(&r, pitch, &on, &off);
                HX_ASSERT(on >= 0 && off >= 0, "control: the last note has an on and an off");
                HX_ASSERT(left == 0, "a LIVE ARP note was left sounding");
                uint32_t rt = ARP_RATE_TICKS[rate];
                uint32_t gt = rt * (uint32_t)gate / 100U;
                if (gate <= 100 && gt >= rt) gt = rt - 1;
                double want = ticks_to_blocks((double)gt);
                double got = (double)(off - on);
                cases++;
                if (got < want - 2.0 || got > want + 2.0) {
                    short_cut++;
                    if (shown++ < 4)
                        printf("  rate %d gate %d, released %d block(s) after a fire: "
                               "note lasted %.0f blocks, its gate is %.1f\n",
                               rate, gate, w, got, want);
                }
                done(&r);
            }
    char m[112];
    snprintf(m, sizeof m, "%d of %d last notes did not last their gate", short_cut, cases);
    HX_ASSERT(short_cut == 0, m);

    /* The next chord's first note still ends it (gate <= 100 never overlaps). */
    {
        rig_t r = rig(3, 100);
        send(&r, 0x90, 72);
        to_block_after_fire(&r);
        hx_render(r.h, 2);
        int pa = r.tr->tarp.sounding_pitch;
        send(&r, 0x80, 72);
        hx_render(r.h, 4);
        HX_ASSERT(r.tr->tarp.sounding_active, "the released note still rings");
        send(&r, 0x90, 75);
        hx_render(r.h, 6);
        int pb = r.tr->tarp.sounding_pitch;
        HX_ASSERT(pb != pa, "control: the next chord plays another pitch");
        int on = 0, off = 0;
        scan(&r, pa, &on, &off);
        HX_ASSERT(off >= 0, "the next chord's first note ends the ringing one");
        int on2 = 0, off2 = 0;
        scan(&r, pb, &on2, &off2);
        HX_ASSERT(on2 >= 0 && off <= on2, "the ringing note ends before the next one starts");
        send(&r, 0x80, 75);
        hx_render(r.h, 600);
        HX_ASSERT(scan(&r, pb, &on2, &off2) == 0, "nothing left sounding after the move");
        done(&r);
    }

    /* Inside a held chord: lifting the pad whose pitch the arp is playing
     * leaves that note to its gate too (the pad's own off used to end it). */
    {
        rig_t r = rig(3, 100);
        send(&r, 0x90, 72);
        send(&r, 0x90, 75);
        hx_render(r.h, 80);
        to_block_after_fire(&r);
        int pa = r.tr->tarp.sounding_pitch;
        const int pad = pa == r.inst->pad_note_map[1][72 - 68] ? 72 : 75;
        HX_ASSERT(r.inst->pad_note_map[1][pad - 68] == pa, "control: the lifted pad plays the sounding pitch");
        send(&r, 0x80, (uint8_t)pad);
        hx_render(r.h, 4);
        int on = 0, off = 0;
        scan(&r, pa, &on, &off);
        HX_ASSERT(off < 0, "lifting a chord pad cut the arp's note of its pitch");
        send(&r, 0x80, (uint8_t)(pad == 72 ? 75 : 72));
        hx_render(r.h, 600);
        HX_ASSERT(scan(&r, pa, &on, &off) == 0, "nothing left sounding after the chord");
        done(&r);
    }

    /* Switching the arp off still cuts a ringing note at once. */
    {
        rig_t r = rig(3, 100);
        send(&r, 0x90, 72);
        to_block_after_fire(&r);
        int pa = r.tr->tarp.sounding_pitch;
        send(&r, 0x80, 72);
        hx_render(r.h, 2);
        HX_ASSERT(r.tr->tarp.sounding_active, "control: the released note rings");
        hx_set_param(r.h, "t1_tarp_style", "0");
        hx_render(r.h, 6);
        int on = 0, off = 0;
        HX_ASSERT(scan(&r, pa, &on, &off) == 0 && off >= 0 && off - on < 12,
                  "arp off ends the ringing note at once");
        done(&r);
    }

    printf("PASS: test_live_arp_last_note_keeps_its_gate (%d releases)\n", cases);
    return 0;
}
