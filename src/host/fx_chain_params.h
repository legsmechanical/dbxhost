/* fx_chain_params.h — a bus effect's parameter list, read from its module.json.
 * Used by the Master, Send and Move FX loaders (shadow_chain_mgmt.c). */
#ifndef FX_CHAIN_PARAMS_H
#define FX_CHAIN_PARAMS_H

#include <string.h>
#include "shadow_chain_mgmt.h"

/* The bracketed array after `from`, copied into the slot's chain_params cache.
 * 1 when it landed. */
static inline int fx_slot_cache_array(master_fx_slot_t *s, const char *from) {
    const char *arr_start = strchr(from, '[');
    if (!arr_start) return 0;
    int depth = 1;
    const char *arr_end = arr_start + 1;
    while (*arr_end && depth > 0) {
        if (*arr_end == '[') depth++;
        else if (*arr_end == ']') depth--;
        arr_end++;
    }
    int len = (int)(arr_end - arr_start);
    if (len <= 0 || len >= MFX_CHAIN_PARAMS_CACHE_LEN - 1) return 0;
    memcpy(s->chain_params_cache, arr_start, len);
    s->chain_params_cache[len] = '\0';
    s->chain_params_cached = 1;
    return 1;
}

/* Cache the parameter list a module.json declares, for a module whose DSP does
 * not answer `chain_params`: the explicit list, else the first params array of
 * its ui_hierarchy. ⚠ One function for all three buses (Master, Send, Move):
 * with the fallback on Master alone, the same effect on a Send or a Move bus
 * answered [] and its parameters had no range. */
static inline void fx_slot_cache_chain_params(master_fx_slot_t *s, const char *json) {
    const char *chain_params = strstr(json, "\"chain_params\"");
    if (chain_params && fx_slot_cache_array(s, chain_params)) return;
    const char *hier = strstr(json, "\"ui_hierarchy\"");
    const char *params = hier ? strstr(hier, "\"params\"") : NULL;
    if (params) fx_slot_cache_array(s, params);
}

#endif /* FX_CHAIN_PARAMS_H */
