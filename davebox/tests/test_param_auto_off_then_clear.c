/* tests/test_param_auto_off_then_clear.c — a lane switched off (Mute + touch)
 * and then cleared (Delete + touch) starts over: what is written there next
 * PLAYS.
 *
 * Delete empties the entry but holds on to it for the resting value, and it
 * held on to "off" too: the next recording was written into a lane that never
 * played. An EMPTY lane that is still listed (+ Add lane, or the AUTOMATION
 * bank's Clear: PA_FLAG_KEEP) keeps its off, which is the user's. */
#include "harness.h"
#include <string.h>
#include <stdio.h>

static int ok_count = 0;
#define OK(msg) do { printf("  ok   — %s\n", msg); ok_count++; } while (0)
#define TGT "1:fx1:cutoff"

static pa_entry_t *lane(hx_t *h) {
    seq8_instance_t *in = (seq8_instance_t *)h->inst;
    for (int i = 0; i < PA_MAX_ENTRIES; i++) if (in->pa_entries[i].used) return &in->pa_entries[i];
    return NULL;
}
static hx_t *off_and_cleared(void) {
    hx_t *h = hx_create(NULL); HX_NO_LEAD(h);
    hx_set_param(h, "t0_pad_mode", "0");
    hx_set_param(h, "t0_pa_set", "0 " TGT " 24 5000");
    HX_ASSERT(lane(h) && lane(h)->count && (lane(h)->flags & PA_FLAG_ACTIVE), "precondition: a lane that plays");
    hx_set_param(h, "t0_pa_active", "0 " TGT " 0");
    HX_ASSERT(!(lane(h)->flags & PA_FLAG_ACTIVE), "precondition: switched off");
    hx_set_param(h, "t0_pa_set", "0 " TGT " 48 6000");
    HX_ASSERT(!(lane(h)->flags & PA_FLAG_ACTIVE), "CONTROL: writing into an off lane that HAS points leaves it off");
    hx_set_param(h, "t0_pa_clear_key", "0 " TGT);
    HX_ASSERT(lane(h) && !lane(h)->count, "precondition: emptied, and kept");
    return h;
}

int main(void) {
    printf("off, cleared, written again:\n");
    {
        hx_t *h = off_and_cleared();
        seq8_instance_t *in = (seq8_instance_t *)h->inst;
        in->playing = 1; in->tracks[0].recording = 1;
        hx_set_param(h, "t0_pa_live", TGT " 9000");
        pa_record_tick(in, &in->tracks[0], 0, 0, 0, 24, 384);
        HX_ASSERT(lane(h)->count && (lane(h)->flags & PA_FLAG_ACTIVE), "a recording into it plays");
        OK("recorded: on");
        hx_destroy(h);
    }
    {
        hx_t *h = off_and_cleared();
        hx_set_param(h, "t0_pa_set", "0 " TGT " 24 7000");
        HX_ASSERT(lane(h)->count && (lane(h)->flags & PA_FLAG_ACTIVE), "a point set in it plays");
        OK("written: on");
        hx_destroy(h);
    }
    {
        hx_t *h = hx_create(NULL); HX_NO_LEAD(h);
        hx_set_param(h, "t0_pad_mode", "0");
        hx_set_param(h, "t0_pa_add", "0 " TGT);
        HX_ASSERT(lane(h) && (lane(h)->flags & PA_FLAG_KEEP), "precondition: an added empty lane");
        hx_set_param(h, "t0_pa_active", "0 " TGT " 0");
        hx_set_param(h, "t0_pa_set", "0 " TGT " 24 7000");
        HX_ASSERT(!(lane(h)->flags & PA_FLAG_ACTIVE), "an added empty lane switched off stays off");
        OK("added by hand and switched off: still off");
        hx_destroy(h);
    }
    printf("%d ok\n", ok_count);
    return 0;
}
