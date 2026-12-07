/* tests/test_drum_post_gate_at_strike.c — a POST-module drum lane's note-off
 * uses the Gate and tempo fixed at the strike.
 *
 * A drum hit's Gate is fixed when it strikes, tempo included (the lane's
 * record keeps it), but with a POST module the hit goes into the module and
 * its note-off there read the lane's Gate and the tempo as they were when the
 * note ended. So a Gate turned, or the tempo changed, while a hit sounded
 * moved its end. Checked, a short hit on a lane whose Gate is its floor:
 *   - the Gate raised while it sounds: the note-off into the module comes
 *     where the strike's Gate put it
 *   - the tempo halved while it sounds: likewise
 *   - control: with no change, the same place */
#include "harness.h"

#define BPM 120.0
static double blocks_per_tick(double bpm) { return 60.0 / bpm / 4.0 / 24.0 * 44100.0 / 128.0; }

/* track 2 a drum track with a POST module, lane 5 a hit at step 0 (6 ticks
 * long, under the lane's 12-tick Gate). `gate_pct` / `bpm2`: the lane's Gate
 * and the tempo set a block after the strike (0 = unchanged). Returns the
 * blocks from the hit's note-on into the module to its note-off. */
static int hit_len(int gate_pct, double bpm2) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_set_bpm(h, (float)BPM);
    hx_set_param(h, "t2_l5_note_add", "0 100 6");
    seq8_track_t *tr = &inst->tracks[2];
    HX_ASSERT(tr->pad_mode == PAD_MODE_DRUM, "setup: track 3 is a drum track");
    hx_set_param(h, "t2_fxpost", "1");
    HX_ASSERT(post_takes(inst, tr), "setup: the track's POST module takes its notes");
    const uint8_t note = tr->drum_clips[0]->lane_p[5]->midi_note;
    hx_clear_capture(h);
    hx_set_param(h, "t2_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    int on = -1, off = -1;
    for (int b = 0; b < 400 && off < 0; b++) {
        hx_render(h, 1);
        for (int i = 0; i < hx_stub_event_count(); i++) {
            const hx_midi_event *e = hx_stub_event(i);
            const uint8_t ty = e->bytes[1] & 0xF0;
            if (e->kind != HX_MIDI_INTERNAL || e->bytes[2] != note) continue;
            if (ty == 0x90 && e->bytes[3] > 0 && on < 0) on = b;
            else if ((ty == 0x80 || ty == 0x90) && on >= 0 && off < 0) off = b;
        }
        hx_clear_capture(h);
        if (on >= 0 && b == on + 1) {             /* a block after the strike: turn the Gate, change the tempo */
            if (gate_pct) tr->drum_lane_pfx[5].gate_time = gate_pct;
            if (bpm2 > 0) hx_set_bpm(h, (float)bpm2);
        }
    }
    hx_destroy(h);
    HX_ASSERT(on >= 0 && off > on, "setup: the hit went into the module and ended there");
    return off - on;
}

int main(void) {
    const double bpt = blocks_per_tick(BPM);
    char m[160];
    const int base = hit_len(0, 0);
    snprintf(m, sizeof m, "control: the hit ends at the lane's 12-tick Gate (%d blocks, about %.0f)", base, 12 * bpt);
    HX_ASSERT(base > 12 * bpt - 3 && base < 12 * bpt + 3, m);

    const int g = hit_len(400, 0);
    snprintf(m, sizeof m, "the Gate raised while the hit sounded moved its end (%d blocks, the strike's %d)", g, base);
    HX_ASSERT(g >= base - 1 && g <= base + 1, m);

    const int t = hit_len(0, BPM / 2);
    snprintf(m, sizeof m, "the tempo halved while the hit sounded moved its end (%d blocks, the strike's %d)", t, base);
    HX_ASSERT(t >= base - 1 && t <= base + 1, m);

    printf("PASS: drum post gate at strike (a POST lane's note-off keeps the Gate and tempo of its strike)\n");
    return 0;
}
