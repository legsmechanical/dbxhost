/*
 * Host-side unit test for fx_bus_key.h — which effect block on a shared bus a
 * parameter key names (the bulk read path), and which bus files a bulk SET
 * reaches (the autosave marks).
 *
 * ⚠ The two failures that matter: a key resolved to the WRONG block reads
 * another effect's value as this one's, and a host-answered key (module, name,
 * bypassed...) handed to the effect's own get_param comes back as whatever the
 * module says to a key it does not know.
 */
#include <stdio.h>
#include <string.h>
#include "fx_bus_key.h"

static int checks = 0;
#define OK(cond, msg) do { if (cond) { printf("  ok   %s\n", msg); checks++; } \
                           else { printf("  FAIL %s\n", msg); return 1; } } while (0)

static int is(const char *key, int family, int bus, int block, const char *param) {
    fx_bus_key_t k;
    return fx_bus_key_parse(key, &k) && k.family == family && k.bus == bus &&
           k.block == block && strcmp(k.param, param) == 0;
}
static int no(const char *key) { fx_bus_key_t k; return !fx_bus_key_parse(key, &k); }

int main(void) {
    OK(is("master_fx:fx1:mix", FX_BUS_MASTER, 0, 0, "mix"), "master, first block");
    OK(is("master_fx:fx4:mix", FX_BUS_MASTER, 0, 3, "mix"), "master, fourth block");
    OK(is("send_fx:a:fx2:decay", FX_BUS_SEND, 0, 1, "decay"), "send A");
    OK(is("send_fx:b:fx3:decay", FX_BUS_SEND, 1, 2, "decay"), "send B");
    OK(is("move_fx:1:fx1:drive", FX_BUS_MOVE, 0, 0, "drive"), "Move bus 1");
    OK(is("move_fx:4:fx4:drive", FX_BUS_MOVE, 3, 3, "drive"), "Move bus 4");
    OK(is("master_fx:fx1:a:b", FX_BUS_MASTER, 0, 0, "a:b"), "a parameter may hold a colon");
    OK(is("master_fx:fx1:module_x", FX_BUS_MASTER, 0, 0, "module_x"), "only the exact host key is refused");

    OK(no("master_fx:fx0:mix") && no("master_fx:fx5:mix"), "block out of range");
    OK(no("move_fx:0:fx1:mix") && no("move_fx:5:fx1:mix"), "Move bus out of range");
    OK(no("send_fx:c:fx1:mix") && no("send_fx:a"), "send bus out of range, and a short key");
    OK(no("master_fx:fx1:") && no("master_fx:fx1") && no("master_fx:fx"), "no parameter named");
    OK(no("move_fx:1:volume") && no("send_fx:a:return_level") && no("master_fx:lfo1:depth"), "a bus's own keys are not an effect's");
    OK(no("master_fx:fx:move") && no("fx1:mix") && no("synth:mix") && no(""), "other families");
    static const char *host_keys[] = { "module", "name", "bypassed", "chain_params", "ui_hierarchy", "load_error" };
    for (size_t i = 0; i < sizeof(host_keys) / sizeof(host_keys[0]); i++) {
        char m[64]; snprintf(m, sizeof(m), "send_fx:b:fx2:%s", host_keys[i]);
        OK(no(m), m);
    }

    const char *bulk = "4\n17\nmaster_fx:fx1:mix\n4\n0.50\n9\nsynth:mix\n1\n1\n";
    OK(fx_bus_in_bulk(bulk, "master_fx:"), "a bulk that writes Master");
    OK(!fx_bus_in_bulk(bulk, "send_fx:a:") && !fx_bus_in_bulk(bulk, "move_fx:1:"), "...and no other bus");
    OK(fx_bus_in_bulk("2\n9\nsynth:mix\n1\n1\n19\nmove_fx:2:fx1:mix\n1\n1\n", "move_fx:2:"), "a bus key past the first item");
    OK(!fx_bus_in_bulk("2\n3\nfoo\n10\nxmaster_fx:\n", "master_fx:"), "a prefix inside an item is not a key");
    OK(!fx_bus_in_bulk("", "master_fx:") && !fx_bus_in_bulk("0\n", "master_fx:"), "an empty bulk");

    printf("PASS: fx_bus_key (%d checks)\n", checks);
    return 0;
}
