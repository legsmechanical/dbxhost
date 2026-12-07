/* tests/test_save_refuses_over_keys.c — a project with more keys than the load
 * index holds is refused with its own reason, and saves again once it fits. */
#include "song_test_util.h"
#include <sys/stat.h>

int main(void) {
    static char part[65536];
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char b[16];

    /* the counter, at its boundary */
    save_key_limit = 2;
    HX_ASSERT(!save_keys_over("{\"a\":1,\"b\":2}"), "exactly the limit is allowed");
    HX_ASSERT(save_keys_over("{\"a\":1,\"b\":2,\"c\":3}"), "one over is refused");
    save_key_limit = JIDX_MAX_KEYS;

    /* control: this project saves */
    inst->state_dirty = 1;
    HX_ASSERT(hx_get_param(h, "state_chunk_0", part, 32769) > 0, "control: it saves");
    HX_ASSERT(!inst->save_refused, "control: not refused");

    /* over the limit, through the real path */
    save_key_limit = 50;
    inst->state_dirty = 1;
    HX_ASSERT(hx_get_param(h, "state_chunk_0", part, 32769) == 0, "served a file the loader could not index");
    HX_ASSERT(inst->save_refused == 1 && inst->state_dirty == 1, "refused and still dirty");
    hx_get_param(h, "save_why", b, sizeof b);
    HX_ASSERT(!strcmp(b, "1"), "the reason says keys");

    /* fits again */
    save_key_limit = JIDX_MAX_KEYS;
    HX_ASSERT(hx_get_param(h, "state_chunk_0", part, 32769) > 0, "saves again");
    HX_ASSERT(!inst->save_refused, "the flag cleared");
    hx_get_param(h, "save_why", b, sizeof b);
    HX_ASSERT(!strcmp(b, "0"), "the reason cleared");

    /* the synchronous save (Quit, Suspend) keeps to the same limit: the file
     * keeps its last good version */
    {
        const char *path = "/tmp/davebox-tests/save-over-keys-sync.json";
        char got[64] = "";
        mkdir("/tmp/davebox-tests", 0755);
        FILE *f = fopen(path, "w"); fputs("LAST GOOD", f); fclose(f);
        inst->awaiting_select = 0;
        hx_set_param(h, "state_path", path);
        save_key_limit = 50;
        inst->state_dirty = 1;
        hx_set_param(h, "save", "1");
        f = fopen(path, "r"); fgets(got, sizeof got, f); fclose(f);
        HX_ASSERT(!strcmp(got, "LAST GOOD"), "the Quit save over the key limit leaves the file as it was");
        HX_ASSERT(inst->save_refused == 1, "...refused, and says so");
        hx_get_param(h, "save_why", b, sizeof b);
        HX_ASSERT(!strcmp(b, "1"), "...for its keys");
        save_key_limit = JIDX_MAX_KEYS;
        hx_set_param(h, "save", "1");
        f = fopen(path, "r"); fgets(got, sizeof got, f); fclose(f);
        HX_ASSERT(got[0] == '{', "control: under the limit it writes the project");
        HX_ASSERT(!inst->save_refused, "...and the flag clears");
        remove(path);
    }

    hx_destroy(h);
    printf("PASS: over the key limit is refused (the deferred save and the Quit save)\n");
    return 0;
}
