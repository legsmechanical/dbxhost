/* fx_bus_key.h — which effect block on a shared bus a parameter key names.
 *
 *   master_fx:fx<1-4>:<param>
 *   send_fx:<a|b>:fx<1-4>:<param>
 *   move_fx:<1-4>:fx<1-4>:<param>
 *
 * Used by the bulk read path (shadow_direct_get_param), so one request can
 * read an effect's whole parameter list from any bus. */
#ifndef FX_BUS_KEY_H
#define FX_BUS_KEY_H

#include <string.h>

enum { FX_BUS_NONE = 0, FX_BUS_MASTER, FX_BUS_SEND, FX_BUS_MOVE };

typedef struct {
    int family;          /* FX_BUS_* */
    int bus;             /* send: 0 = A, 1 = B; move: 0..3; master: 0 */
    int block;           /* 0..3 */
    const char *param;   /* into the key */
} fx_bus_key_t;

/* 1 when `key` names an effect's OWN parameter on a bus. The keys the host
 * answers for the effect (its module, name, bypass, descriptions, load error)
 * are refused: they resolve in the single-request handler alone, and a bulk
 * reader asks again there for a key that came back unresolved. */
static inline int fx_bus_key_parse(const char *key, fx_bus_key_t *out) {
    static const char *const host_keys[] = {
        "module", "name", "bypassed", "chain_params", "ui_hierarchy", "load_error"
    };
    const char *r;
    out->family = FX_BUS_NONE; out->bus = 0; out->block = -1; out->param = "";
    if (strncmp(key, "master_fx:", 10) == 0) {
        out->family = FX_BUS_MASTER; r = key + 10;
    } else if (strncmp(key, "send_fx:", 8) == 0 && (key[8] == 'a' || key[8] == 'b') && key[9] == ':') {
        out->family = FX_BUS_SEND; out->bus = key[8] - 'a'; r = key + 10;
    } else if (strncmp(key, "move_fx:", 8) == 0 && key[8] >= '1' && key[8] <= '4' && key[9] == ':') {
        out->family = FX_BUS_MOVE; out->bus = key[8] - '1'; r = key + 10;
    } else {
        return 0;
    }
    if (r[0] != 'f' || r[1] != 'x' || r[2] < '1' || r[2] > '4' || r[3] != ':' || !r[4]) return 0;
    out->block = r[2] - '1';
    out->param = r + 4;
    for (size_t i = 0; i < sizeof(host_keys) / sizeof(host_keys[0]); i++)
        if (strcmp(out->param, host_keys[i]) == 0) return 0;
    return 1;
}

/* 1 when a bulk SET's payload ("<n>\n" then "<len>\n<bytes>" per item) carries
 * a key starting with `prefix`. Every key follows a newline, so the search needs
 * no walk of the items (a value whose own second line reads like a key would
 * also match: one file saved that did not need to be). */
static inline int fx_bus_in_bulk(const char *payload, const char *prefix) {
    const size_t n = strlen(prefix);
    for (const char *p = payload; (p = strchr(p, '\n')) != NULL; ) {
        p++;
        if (strncmp(p, prefix, n) == 0) return 1;
    }
    return 0;
}

#endif /* FX_BUS_KEY_H */
