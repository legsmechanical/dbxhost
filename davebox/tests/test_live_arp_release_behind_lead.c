/* tests/test_live_arp_release_behind_lead.c — letting go of the pads ends the
 * LIVE ARP's last note, however soon after it fired.
 *
 * THE BUG THIS PINS (2026-12-10, a fast LIVE ARP on a Schwung-slot track left
 * notes hanging): the arp fires inside the render, so its note-on is HELD by
 * the output lead (lead_hold, LEAD_BLOCKS). A pad release arrives between
 * renders, and the off it sends for the arp's note is NOT held: it went out
 * first, while the note-on still waited in the lead's queue. The off found
 * nothing sounding, the on then sounded with nothing left to end it, and the
 * output refcount stayed up, so later hits of that pitch were dropped too. The
 * faster the arp, the more often a release lands inside those three blocks.
 *
 * Released at every block across an arp step, for several rates, stopped and
 * playing: afterwards nothing sounds on the track's output and its refcount
 * is clear. Controls: the arp sent notes, and some releases came while the lead still
 * held an arp note-on. */
#include "harness.h"

static int run(int rate, int play, int wait_blocks, int *ons_out, int *held_seen) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    seq8_track_t *tr = &inst->tracks[1];
    inst->active_track = 1;
    /* a Schwung slot, as track 5 was: only notes for a slot are held (a
     * Move-routed note sounds the lead later by itself) */
    hx_set_param(h, "t1_route", "schwung");
    HX_ASSERT(tr->pfx.route == ROUTE_SCHWUNG, "control: Schwung route");
    hx_set_param(h, "bpm", "166");
    hx_set_bpm(h, 166.0f);
    hx_set_param(h, "t1_padmap",
        "60 61 62 63 64 65 66 67 68 69 70 71 72 73 74 75 "
        "76 77 78 79 80 81 82 83 84 85 86 87 88 89 90 91");
    hx_set_param(h, "t1_tarp_style", "1");                 /* Up; turns LIVE ARP on */
    HX_ASSERT(tr->tarp_on, "control: LIVE ARP on");
    char v[8]; snprintf(v, sizeof v, "%d", rate);
    hx_set_param(h, "t1_tarp_rate", v);
    if (play) hx_set_param(h, "transport", "play");
    hx_render(h, 50);
    hx_clear_capture(h);

    const uint8_t on1[3] = { 0x90, 72, 100 }, on2[3] = { 0x90, 75, 100 };
    const uint8_t off1[3] = { 0x80, 72, 0 },  off2[3] = { 0x80, 75, 0 };
    hx_send_midi(h, on1, 3, MOVE_MIDI_SOURCE_INTERNAL);
    hx_send_midi(h, on2, 3, MOVE_MIDI_SOURCE_INTERNAL);
    /* a few steps, then to the block just after a fire, then wait_blocks more */
    hx_render(h, 40);
    int g = 0;
    uint32_t fires = tr->tarp.fire_count;
    while (tr->tarp.fire_count == fires && g++ < 2000) hx_render(h, 1);
    hx_render(h, wait_blocks);
    for (uint32_t q = inst->lead_tail; q != inst->lead_head; q++) {   /* an arp note still held? */
        const lead_ev_t *e = &inst->lead_q[q & (LEAD_RING - 1)];
        if (e->kind == LEAD_MELODIC && e->track == 1 && (e->st & 0xF0) == 0x90 && e->d2) { (*held_seen)++; break; }
    }
    hx_send_midi(h, off1, 3, MOVE_MIDI_SOURCE_INTERNAL);
    hx_send_midi(h, off2, 3, MOVE_MIDI_SOURCE_INTERNAL);
    hx_render(h, 400);

    int sounding[128] = { 0 }, ons = 0;
    for (int i = 0; i < hx_stub_event_count(); i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind == HX_PARAM_SET || (e->bytes[1] & 0x0F) != tr->channel) continue;
        uint8_t st = e->bytes[1] & 0xF0, p = e->bytes[2] & 0x7F;
        if (st == 0x90 && e->bytes[3] > 0) { sounding[p]++; ons++; }
        else if ((st == 0x80 || st == 0x90) && sounding[p] > 0) sounding[p]--;
    }
    int left = 0;
    for (int p = 0; p < 128; p++) left += sounding[p] + tr->pfx.pitch_refcount[p];
    *ons_out = ons;
    hx_set_param(h, "transport", "stop");
    hx_destroy(h);
    return left;
}

int main(void) {
    static const int rates[] = { 0, 2, 1, 4, 3 };   /* 1/32, 1/16T, 1/16, 1/8T, 1/8 */
    int cases = 0, stuck = 0, held_seen = 0, shown = 0;
    for (int play = 0; play < 2; play++)
        for (int r = 0; r < 5; r++)
            for (int w = 0; w < 8; w++) {
                int ons = 0;
                int left = run(rates[r], play, w, &ons, &held_seen);
                HX_ASSERT(ons > 0, "control: the arp sent no notes");
                cases++;
                if (left) {
                    stuck++;
                    if (shown++ < 4)
                        printf("  stuck: rate %d, %s, released %d block(s) after a fire: %d left\n",
                               rates[r], play ? "playing" : "stopped", w, left);
                }
            }
    HX_ASSERT(held_seen > 0, "control: no release came while the lead held an arp note-on");
    char m[96];
    snprintf(m, sizeof m, "%d of %d releases left a LIVE ARP note sounding", stuck, cases);
    HX_ASSERT(stuck == 0, m);
    printf("PASS: test_live_arp_release_behind_lead (%d releases)\n", cases);
    return 0;
}
