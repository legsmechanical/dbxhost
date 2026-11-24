/* tests/test_state_buf_on_demand.c — the 4 MB save buffer is reserved, and a
 * save locks only the pages it reached, before the SPI thread reads them. */
#include "harness.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_ASSERT(I->state_buf && I->state_buf_mapped, "the buffer is not a reserved mapping");

    {   /* A real save pass locks what it wrote, before anyone reads it. */
        uint64_t hash = 0;
        long n = save_pass(I, &hash);
        HX_ASSERT(n > 0, "rig: the save pass failed");
        HX_ASSERT(I->state_buf_locked > (size_t)n, "a save pass left its pages unlocked");
        HX_ASSERT(I->state_buf_locked < 1024u * 1024u, "a small project locked far more than it used");
    }

    state_buf_lock(I, 10);
    HX_ASSERT(I->state_buf_locked > 0 && I->state_buf_locked < 1024u * 1024u,
              "a small save locked far more than it used");
    {
        size_t small = I->state_buf_locked;
        state_buf_lock(I, 5);
        HX_ASSERT(I->state_buf_locked == small, "a smaller save changed the lock");
        state_buf_lock(I, small + 1);
        HX_ASSERT(I->state_buf_locked > small, "a larger save did not lock its last page");
        state_buf_lock(I, SEQ8_STATE_MAX * 2);
        HX_ASSERT(I->state_buf_locked == SEQ8_STATE_MAX, "the lock ran past the buffer");
    }
    I->state_buf[SEQ8_STATE_MAX - 1] = 7;
    HX_ASSERT(I->state_buf[SEQ8_STATE_MAX - 1] == 7, "the whole buffer is not writable");
    hx_destroy(h);
    printf("PASS: the save buffer is on demand\n");
    return 0;
}
