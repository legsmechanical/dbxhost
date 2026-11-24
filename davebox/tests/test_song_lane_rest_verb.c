/* tests/test_song_lane_rest_verb.c — song_pa_rest: a first value only, unless
 * the turn says it moves the rest (stopped). */
#include "harness.h"
int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "song_pa_rest", "0:master_fx:fx1:cutoff 4096");
    const int id = pa_target_lookup(I, "0:master_fx:fx1:cutoff");
    HX_ASSERT(id >= 0 && ((I->pa_knob_valid >> id) & 1) && I->pa_knob[id] == 4096, "the first rest was not kept");
    hx_set_param(h, "song_pa_rest", "0:master_fx:fx1:cutoff 9000");
    HX_ASSERT(I->pa_knob[id] == 4096, "a second plain rest moved it");
    hx_set_param(h, "song_pa_rest", "0:master_fx:fx1:cutoff 9000 1");
    HX_ASSERT(I->pa_knob[id] == 9000, "a moving rest did not move it");
    hx_destroy(h);
    printf("PASS: song lane rest\n");
    return 0;
}
