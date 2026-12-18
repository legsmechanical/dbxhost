/*
 * Signal Chain — MIDI clock state, MIDI FX hosting, v2 MIDI input path.
 * Split from chain_host.c (2026-06 cleanup step 10); pure relocation,
 * no behavior change. Shared types/decls live in chain_internal.h.
 */

#include "chain_internal.h"
#include "chain_pre_inject.h"

/* Clock availability state for sync-aware MIDI FX (arp, etc.) — host-wide by
 * nature (one Move transport) and ATOMIC since 2026-09-05: written from every
 * slot's on_midi, read from any sub-plugin's render; see chain_clock_state.h. */
#include "chain_clock_state.h"
#include "chain_fx_to_host.h"
#include "host/midi_fx_clone.h"
static chain_clock_state_t g_clock = CHAIN_CLOCK_STATE_INIT;

/* The host api handed to init lives in chain_host.c; a fixture that compiles
 * this file alone (tests/host) gets this WEAK stand-in, which reads as "no
 * host" → clock output enabled, the old unreadable-file default. */
__attribute__((weak)) const host_api_v1_t *chain_host_api(void) { return NULL; }

/* ⚠ NO FILE I/O HERE (2026-09-05). This used to fopen Settings.json every
 * second — from whichever thread asked the clock status, i.e. the SPI
 * callback (REALTIME_SAFETY.md §1). The HOST's worker reads the file now and
 * publishes a word; we take it through host_api_v1.clock_output_enabled. A
 * host without the callback (an older shim, the test harness) means
 * "enabled", exactly what an unreadable file meant before. */
static void chain_refresh_clock_output_enabled(uint64_t now_ms) {
    if (now_ms < atomic_load_explicit(&g_clock.next_refresh_ms, memory_order_acquire)) return;
    const host_api_v1_t *h = chain_host_api();
    int en = (h && h->clock_output_enabled) ? h->clock_output_enabled() : 1;
    atomic_store_explicit(&g_clock.output_enabled, en, memory_order_release);
    atomic_store_explicit(&g_clock.next_refresh_ms, now_ms + CLOCK_SETTINGS_REFRESH_MS, memory_order_release);
}

int chain_get_clock_status(void) {
    uint64_t now_ms = get_time_ms();
    chain_refresh_clock_output_enabled(now_ms);

    /* Move's internal sequencer clock now reaches us on cable 0 regardless of
     * the MIDI Clock Out setting (the shim broadcasts cable-0 realtime to all
     * slots). Derive transport state from actual clock activity, not from the
     * Clock Out preference — otherwise, with Clock Out off, we'd always report
     * UNAVAILABLE and clock-driven plugins (e.g. breakbeat treats UNAVAILABLE
     * as "keep running") would never see transport STOP. */
    /* The whole decision lives in chain_clock_state.h (pure, unit-tested);
     * the comments that used to sit here moved with it. */
    return chain_clock_status(&g_clock, now_ms, CLOCK_TICK_STALE_MS);
}

static void chain_update_clock_runtime(const uint8_t *msg, int len) {
    if (!msg || len < 1) return;

    chain_clock_on_realtime(&g_clock, msg[0], get_time_ms());
}


/* Forward decls — definitions live further down with the v2 on_midi helpers. */
static inline void pre_mode_track_inject(chain_instance_t *inst,
                                         const uint8_t *out_msg, int out_len);

/*
 * Load a MIDI FX plugin into the slot it is addressed to.
 *
 * `midi_fx_count` is a HIGH-WATER MARK, not a compacted length:
 * "midi_fx2:module" on an empty chain gives count 2 with slot 0 NULL, and
 * both loops that walk the list (v2_process_midi_fx, v2_tick_midi_fx) already
 * skip a NULL plugin rather than stopping at it. Compacting on the DSP side
 * would silently renumber slots out from under whoever holds an index — the
 * modulation matrix, the UI, the patch file.
 *
 * SLOT 1 IS NOT SPECIAL. It used to be: "midi_fx1:module" called
 * v2_unload_all_midi_fx first, on the rule that slot 1 owned the whole list,
 * which destroyed slot 2 as a side effect. It also made a whole-chain rewrite
 * depend on write ORDER — writing midi_fx1: then midi_fx2: happened to work
 * only because the first write cleared the list and the second appended; the
 * same two keys in the other order put midi_fx2's module in slot 0. Per-slot
 * replace is order-free.
 *
 * What a caller must now do that it did not before: a rewrite that SHORTENS
 * the chain has to clear the tail explicitly ("midi_fx<N>:module=none" for
 * each dropped slot). The old nuke covered that by accident. The audio FX
 * side has always had this contract; this makes the two agree.
 */
int v2_load_midi_fx_slot(chain_instance_t *inst, int slot, const char *fx_name) {
    char msg[256];

    if (!inst || slot < 0 || slot >= MAX_MIDI_FX) return -1;

    /* Whatever was here goes first — including on the failure paths below, so
     * a bad name leaves a clean slot rather than a half-loaded one. */
    v2_unload_midi_fx_slot(inst, slot);

    /* Empty or "none" means just clear. Trailing empties shrink the mark so a
     * cleared tail does not leave the list reporting a length it no longer
     * has; an interior hole leaves it alone. */
    if (!fx_name || !fx_name[0] || strcmp(fx_name, "none") == 0) {
        while (inst->midi_fx_count > 0 &&
               inst->midi_fx_handles[inst->midi_fx_count - 1] == NULL) {
            inst->midi_fx_count--;
        }
        snprintf(msg, sizeof(msg), "MIDI FX slot %d cleared", slot);
        v2_chain_log(inst, msg);
        return 0;
    }

    /* A name, never a path: the loader appends it to modules/midi_fx/, so a
     * '/' or '..' would walk out of that tree and dlopen() any dsp.so on the
     * disk. The synth and audio FX loaders (chain_host.c valid_module_name)
     * and the bus loader (chain_bus.c) refuse the same shapes. */
    if (strstr(fx_name, "..") || strchr(fx_name, '/') || strchr(fx_name, '\\')) {
        v2_chain_log(inst, "Invalid MIDI FX name");
        return -1;
    }

    /* Build path to MIDI FX - in modules/midi_fx/ */
    char fx_path[MAX_PATH_LEN];
    char fx_dir[MAX_PATH_LEN];
    snprintf(fx_path, sizeof(fx_path), "%s/../midi_fx/%s/dsp.so",
             inst->module_dir, fx_name);
    snprintf(fx_dir, sizeof(fx_dir), "%s/../midi_fx/%s", inst->module_dir, fx_name);

    snprintf(msg, sizeof(msg), "Loading MIDI FX: %s", fx_path);
    v2_chain_log(inst, msg);

    /* Open the shared library */
    void *handle = dlopen(fx_path, MODULE_DLOPEN_FLAGS);
    if (!handle) {
        snprintf(msg, sizeof(msg), "dlopen failed: %s", dlerror());
        v2_chain_log(inst, msg);
        return -1;
    }

    /* Look for init function */
    midi_fx_init_fn init_fn = (midi_fx_init_fn)dlsym(handle, MIDI_FX_INIT_SYMBOL);
    if (!init_fn) {
        snprintf(msg, sizeof(msg), "MIDI FX %s missing init symbol", fx_name);
        v2_chain_log(inst, msg);
        dlclose(handle);
        return -1;
    }

    midi_fx_api_v1_t *api = init_fn(&inst->subplugin_host_api);
    if (!api || api->api_version != MIDI_FX_API_VERSION) {
        snprintf(msg, sizeof(msg), "MIDI FX %s API version mismatch", fx_name);
        v2_chain_log(inst, msg);
        dlclose(handle);
        return -1;
    }

    void *instance = api->create_instance(fx_dir, NULL);
    if (!instance) {
        snprintf(msg, sizeof(msg), "MIDI FX %s create_instance failed", fx_name);
        v2_chain_log(inst, msg);
        dlclose(handle);
        return -1;
    }

    inst->midi_fx_handles[slot] = handle;
    inst->midi_fx_plugins[slot] = api;
    inst->midi_fx_instances[slot] = instance;
    inst->mod_param_refresh_ms_midi_fx[slot] = 0;
    strncpy(inst->current_midi_fx_modules[slot], fx_name, MAX_NAME_LEN - 1);
    inst->current_midi_fx_modules[slot][MAX_NAME_LEN - 1] = '\0';

    /* Parse chain_params from module.json for type info */
    if (parse_chain_params(fx_dir, inst->midi_fx_params[slot], &inst->midi_fx_param_counts[slot]) < 0) {
        v2_chain_log(inst, "ERROR: Failed to parse MIDI FX parameters");
        api->destroy_instance(instance);
        dlclose(handle);
        inst->midi_fx_handles[slot] = NULL;
        inst->midi_fx_plugins[slot] = NULL;
        inst->midi_fx_instances[slot] = NULL;
        inst->current_midi_fx_modules[slot][0] = '\0';
        return -1;
    }
    chain_child_keys_load(&inst->midi_fx_child_keys[slot], fx_dir);

    parse_ui_hierarchy_cache(fx_dir, inst->midi_fx_ui_hierarchy[slot], sizeof(inst->midi_fx_ui_hierarchy[slot]));

    /* Read optional "pre_capable" hint from module.json capabilities.
     * This informs the Shadow UI default on first placement; does not gate
     * the per-slot Pre/Post toggle (the user can still flip it manually). */
    inst->midi_fx_pre_capable[slot] = 0;
    char mj_path[MAX_PATH_LEN];
    snprintf(mj_path, sizeof(mj_path), "%s/module.json", fx_dir);
    FILE *mj = fopen(mj_path, "r");
    if (mj) {
        fseek(mj, 0, SEEK_END);
        long mj_size = ftell(mj);
        fseek(mj, 0, SEEK_SET);
        if (mj_size > 0 && mj_size < 65536) {
            char *mj_buf = malloc(mj_size + 1);
            if (mj_buf) {
                size_t nr = fread(mj_buf, 1, mj_size, mj);
                mj_buf[nr] = '\0';
                if (json_get_flag_in_section(mj_buf, "capabilities", "pre_capable")) {
                    inst->midi_fx_pre_capable[slot] = 1;
                }
                free(mj_buf);
            }
        }
        fclose(mj);
    }

    if (slot >= inst->midi_fx_count) {
        inst->midi_fx_count = slot + 1;
    }

    snprintf(msg, sizeof(msg), "MIDI FX loaded: %s (slot %d)", fx_name, slot);
    v2_chain_log(inst, msg);
    return 0;
}

/*
 * Append at the end of the list. The patch loader wants this — it walks a
 * saved chain in order and relies on `midi_fx_count - 1` naming what it just
 * loaded — and so does anything that does not care where an FX lands.
 * Addressed writes go through v2_load_midi_fx_slot.
 */
int v2_load_midi_fx(chain_instance_t *inst, const char *fx_name) {
    if (!inst || !fx_name || !fx_name[0]) return -1;
    if (inst->midi_fx_count >= MAX_MIDI_FX) {
        v2_chain_log(inst, "Max MIDI FX reached");
        return -1;
    }
    return v2_load_midi_fx_slot(inst, inst->midi_fx_count, fx_name);
}

/*
 * Tear down one slot. Does NOT touch midi_fx_count: the caller decides whether
 * the mark moves, because clearing an interior slot must not shorten the list
 * (see v2_load_midi_fx_slot).
 */
void v2_unload_midi_fx_slot(chain_instance_t *inst, int slot) {
    if (!inst || slot < 0 || slot >= MAX_MIDI_FX) return;

    char target[16];
    snprintf(target, sizeof(target), "midi_fx%d", slot + 1);
    chain_mod_clear_target_entries(inst, target, 0);

    if (inst->midi_fx_plugins[slot] && inst->midi_fx_instances[slot] &&
        inst->midi_fx_plugins[slot]->destroy_instance) {
        inst->midi_fx_plugins[slot]->destroy_instance(inst->midi_fx_instances[slot]);
    }
    if (inst->midi_fx_handles[slot]) {
        dlclose(inst->midi_fx_handles[slot]);
    }
    inst->midi_fx_handles[slot] = NULL;
    inst->midi_fx_plugins[slot] = NULL;
    inst->midi_fx_instances[slot] = NULL;
    inst->current_midi_fx_modules[slot][0] = '\0';
    inst->midi_fx_param_counts[slot] = 0;
    inst->mod_param_refresh_ms_midi_fx[slot] = 0;
    inst->midi_fx_ui_hierarchy[slot][0] = '\0';
    inst->midi_fx_pre_capable[slot] = 0;
    inst->midi_fx_bypassed[slot] = 0;
    /* "Hand this effect's notes to the host" goes with the effect. */
    inst->midi_fx_to_host = 0;
    inst->midi_fx_host_route = 0;

    /* Stale refcount entries from a now-unloaded MIDI FX would orphan future
     * note-ons. Reset with the FX, along with the pad-held tracker — whichever
     * FX replaces this one starts clean. Drop any buffered clock-driven inject
     * batch too, so the next clock doesn't flush the old FX's orphaned
     * note-ons into Move.
     *
     * This is chain-wide state, cleared on a per-slot unload. That is the
     * behaviour "midi_fx1:module" already had (it went through the unload-all
     * path), kept rather than narrowed: the tracker is not keyed by slot, so
     * there is nothing to clear selectively. The cost is that unloading one FX
     * can orphan a note the other FX in the chain is still holding down.
     * Keying pre_injected_notes by slot would fix it properly. */
    memset(inst->pre_injected_notes, 0, sizeof(inst->pre_injected_notes));
    memset(inst->pre_pad_held, 0, sizeof(inst->pre_pad_held));
    inst->pre_delay_count = 0;
}

/* Unload all MIDI FX from an instance */
void v2_unload_all_midi_fx(chain_instance_t *inst) {
    if (!inst) return;

    /* Every slot, not just the ones below the high-water mark. The mark is
     * bookkeeping and a failed load can leave it out of step with what is
     * actually held; sweeping the array cannot leak a dlopen handle. */
    for (int i = 0; i < MAX_MIDI_FX; i++) {
        v2_unload_midi_fx_slot(inst, i);
    }
    inst->midi_fx_count = 0;
}

/* Process MIDI through all loaded MIDI FX modules */
static int v2_process_midi_fx(chain_instance_t *inst,
                              const uint8_t *in_msg, int in_len,
                              uint8_t out_msgs[][3], int out_lens[],
                              int max_out) {
    if (!inst || inst->midi_fx_count == 0) {
        /* No MIDI FX - copy input to output */
        if (max_out > 0) {
            out_msgs[0][0] = in_msg[0];
            out_msgs[0][1] = in_len > 1 ? in_msg[1] : 0;
            out_msgs[0][2] = in_len > 2 ? in_msg[2] : 0;
            out_lens[0] = in_len;
            return 1;
        }
        return 0;
    }

    /* Process through chain of MIDI FX */
    uint8_t current[MIDI_FX_MAX_OUT_MSGS][3];
    int current_lens[MIDI_FX_MAX_OUT_MSGS];
    int current_count = 1;

    current[0][0] = in_msg[0];
    current[0][1] = in_len > 1 ? in_msg[1] : 0;
    current[0][2] = in_len > 2 ? in_msg[2] : 0;
    current_lens[0] = in_len;

    for (int fx = 0; fx < inst->midi_fx_count; fx++) {
        if (fx < MAX_MIDI_FX && inst->midi_fx_bypassed[fx]) continue;
        midi_fx_api_v1_t *api = inst->midi_fx_plugins[fx];
        void *fx_inst = inst->midi_fx_instances[fx];
        if (!api || !fx_inst || !api->process_midi) continue;

        uint8_t next[MIDI_FX_MAX_OUT_MSGS][3];
        int next_lens[MIDI_FX_MAX_OUT_MSGS];
        int next_count = 0;

        /* Process each message from previous stage */
        for (int m = 0; m < current_count && next_count < MIDI_FX_MAX_OUT_MSGS; m++) {
            int out_count = api->process_midi(fx_inst,
                                              current[m], current_lens[m],
                                              &next[next_count], &next_lens[next_count],
                                              MIDI_FX_MAX_OUT_MSGS - next_count);
            next_count += out_count;
        }

        /* Copy to current for next iteration */
        current_count = next_count;
        for (int i = 0; i < next_count; i++) {
            current[i][0] = next[i][0];
            current[i][1] = next[i][1];
            current[i][2] = next[i][2];
            current_lens[i] = next_lens[i];
        }
    }

    /* Copy final output */
    int out_count = 0;
    for (int i = 0; i < current_count && out_count < max_out; i++) {
        out_msgs[out_count][0] = current[i][0];
        out_msgs[out_count][1] = current[i][1];
        out_msgs[out_count][2] = current[i][2];
        out_lens[out_count] = current_lens[i];
        out_count++;
    }
    return out_count;
}

/* The host's sink for generated MIDI FX output (chain_set_midi_fx_sink). One
 * word, written once by the host at load, read from any render thread. */
static chain_midi_fx_sink_fn g_midi_fx_sink = NULL;

void chain_set_midi_fx_sink(chain_midi_fx_sink_fn sink) { g_midi_fx_sink = sink; }

/* Hand one generated MIDI FX message to the host, if this slot asks for it.
 * No allocation, no logging: the tick path calls this from a render lane. */
static inline void midi_fx_to_host_emit(chain_instance_t *inst, const uint8_t *msg, int len) {
    chain_midi_fx_sink_fn sink = g_midi_fx_sink;
    if (sink && chain_fx_to_host_should_emit(inst->midi_fx_to_host || inst->midi_fx_host_route, msg, len))
        sink((void *)inst, msg, len);
}

/* Exported: run a message through THIS slot's MIDI FX and hand the result back
 * to the caller, sending it nowhere.
 *
 * WHY THIS IS POSSIBLE AT ALL: the transform above takes messages and returns
 * messages, and knows nothing about a synth, a bus or a destination. Its usual
 * caller (v2_on_midi) is what forwards the result to the slot's synth, and
 * `midi_fx_pre_mode` is a second, ADDITIVE copy into Move's MIDI_IN — a different
 * axis that happens to share the word "pre". So a sequencer can place a slot's
 * MIDI FX at a chosen point in its OWN chain with no route for MIDI to leave this
 * chain and no second plugin host: "nothing leaves a chain as MIDI" is a statement
 * about ROUTING, while what a caller needs is a function CALL.
 *
 * ⚠⚠⚠ IT IS **NOT** A PURE FUNCTION, AND AN EARLIER VERSION OF THIS COMMENT SAID
 * IT WAS. Each plugin's `process_midi` is documented as STATEFUL —
 * midi_fx_api_v1.h: "Maintain state between calls (held notes, sequence
 * position)", and an arp is told to "Store the note internally". The shipped arp
 * mutates held_count / step / direction on every call. So this does not preview a
 * transformation: **it advances the live FX state and gives you the output.**
 *
 * WHAT THAT MEANS FOR A CALLER, concretely: run a note-on through a slot's arp and
 * `arp_add_note` registers a note nobody played. `v2_tick_midi_fx` then
 * arpeggiates it into the synth — and in Pre mode into Move's MIDI_IN — with no
 * note-off ever arriving on that path. The inverse is as bad: your note-off
 * consumes the arp's real held note and cuts one the pads are still holding.
 *
 * ⭑ SO THE RULE IS OWNERSHIP, not purity: a caller may drive only FX instances
 * whose stream it OWNS. Sharing a slot's blocks with the chain's own MIDI path
 * corrupts both. A stateless FX (velocity scale) is safe either way, and nothing
 * in this signature distinguishes them — that is the caller's problem to solve,
 * and it is why the MIDI FX bank will likely need its own instances rather than
 * borrowing a loaded slot's.
 *
 * Returns the number of messages written; refuses len > 3 (see below). With no
 * MIDI FX loaded the input is copied through, exactly as the internal path does.
 *
 * ⚠ THE CALLER OWNS THE DESTINATION. This sends nothing and injects nothing.
 * ⚠ Thread: the transform has TWO existing entry points, not one —
 *   `v2_on_midi` (MIDI delivery) and `v2_tick_midi_fx` (called from render_block,
 *   i.e. the audio thread). They already share the plugins' instance state with no
 *   lock, so a third caller adds a third racer to something already unsynchronised.
 *   ⓘ No caller yet, deliberately: this is the enabler slice, and the reachability
 *   gate lives in tests/host/test_chain_midi_fx_apply.sh. */
int chain_midi_fx_apply(void *instance, const uint8_t *msg, int len,
                        uint8_t out_msgs[][3], int *out_lens, int max_out) {
    chain_instance_t *inst = (chain_instance_t *)instance;
    if (!inst || !msg || len < 1 || !out_msgs || !out_lens || max_out < 1) return 0;
    /* ⚠⚠ THE ROWS ARE THREE BYTES WIDE. The transform copies at most 3 bytes but
     * passes `in_len` straight through to `out_lens[0]`, so a longer message would
     * hand the caller a length its row cannot back: it would read 3 bytes of
     * whatever follows, and a plugin looping to `in_len` would over-read too. The
     * API documents in_msg as 1-3 bytes (midi_fx_api_v1.h) and the internal caller
     * never exceeds it; an EXPORTED entry point cannot assume that of its callers.
     * Refuse rather than truncate — a silently shortened MIDI message is worse
     * than a rejected one. */
    if (len > 3) return 0;
    return v2_process_midi_fx(inst, msg, len, out_msgs, out_lens, max_out);
}

/* Exported (midi_fx_clone.h): where this slot's ACTIVE MIDI FX live and what
 * they are set to, for the host to run copies of them offline. Audio thread:
 * the same get_param calls the bulk param read makes. A parameter whose value
 * does not fit is left out (the copy keeps its default); a state blob that
 * does not fit refuses the whole read, since a copy without its state would
 * not be the module the user hears. */
int chain_midi_fx_clone_source(void *instance, mfo_fx_src_t *out, int max) {
    chain_instance_t *inst = (chain_instance_t *)instance;
    int fx, n = 0;
    if (!inst || !out || max < 1) return 0;
    for (fx = 0; fx < inst->midi_fx_count && fx < MAX_MIDI_FX && n < max; fx++) {
        midi_fx_api_v1_t *api = inst->midi_fx_plugins[fx];
        void *fi = inst->midi_fx_instances[fx];
        mfo_fx_src_t *o = &out[n];
        int j, k = 0, len;
        if (inst->midi_fx_bypassed[fx] || !api || !fi || !inst->current_midi_fx_modules[fx][0]) continue;
        snprintf(o->so_path, sizeof o->so_path, "%s/../midi_fx/%s/dsp.so", inst->module_dir, inst->current_midi_fx_modules[fx]);
        snprintf(o->dir, sizeof o->dir, "%s/../midi_fx/%s", inst->module_dir, inst->current_midi_fx_modules[fx]);
        for (j = 0; api->get_param && j < inst->midi_fx_param_counts[fx] && k < MFO_MAX_PARAMS; j++) {
            const char *key = inst->midi_fx_params[fx][j].key;
            if (!key[0] || !strcmp(key, "state") || strlen(key) >= sizeof o->key[0]) continue;
            len = api->get_param(fi, key, o->val[k], (int)sizeof o->val[k]);
            if (len < 0 || len >= (int)sizeof o->val[k]) continue;
            o->val[k][len] = '\0';
            snprintf(o->key[k], sizeof o->key[k], "%s", key);
            k++;
        }
        o->nparams = k;
        o->state_len = 0;
        if (api->get_param) {
            len = api->get_param(fi, "state", o->state, MFO_STATE_MAX);
            if (len >= MFO_STATE_MAX) return -1;
            if (len > 0) { o->state[len] = '\0'; o->state_len = len; }
        }
        n++;
    }
    return n;
}

/* Call tick on all MIDI FX modules and send generated messages to synth.
 *
 * Returns 1 if a generated message was DELIVERED to the synth this tick — the
 * shim's idle gate uses it to un-park a silent slot for this same block.
 * Deliberately not "a MIDI FX emitted": a slot carrying MIDI FX with no synth
 * loaded (Pre mode driving Move's native instrument) is silent by
 * construction, so counting its output would wake it on every emitting frame
 * to render a synth that isn't there — the idle gate switched off for exactly
 * the slot that can never need it. */
int v2_tick_midi_fx(chain_instance_t *inst, int frames) {
    if (!inst) return 0;
    int delivered = 0;

    for (int fx = 0; fx < inst->midi_fx_count; fx++) {
        if (fx < MAX_MIDI_FX && inst->midi_fx_bypassed[fx]) continue;
        midi_fx_api_v1_t *api = inst->midi_fx_plugins[fx];
        void *fx_inst = inst->midi_fx_instances[fx];
        if (!api || !fx_inst || !api->tick) continue;

        uint8_t out_msgs[MIDI_FX_MAX_OUT_MSGS][3];
        int out_lens[MIDI_FX_MAX_OUT_MSGS];
        int count = api->tick(fx_inst, frames, SAMPLE_RATE,
                              out_msgs, out_lens, MIDI_FX_MAX_OUT_MSGS);

        /* Send generated messages to synth -- unless the whole output is
         * routed to the host (midi_fx_host_route), which then sends it on. */
        for (int i = 0; i < count && !inst->midi_fx_host_route; i++) {
            if (inst->synth_plugin_v2 && inst->synth_instance && inst->synth_plugin_v2->on_midi) {
                inst->synth_plugin_v2->on_midi(inst->synth_instance, out_msgs[i], out_lens[i], 0);
                /* INSIDE the delivery guard, not outside it on `count` — see
                 * the header comment. */
                delivered = 1;
            }
        }

        /* midi_fx_to_host: tick output is the FX's own — also to the host.
         * (midi_fx_host_route: all of it, and only there.) */
        for (int i = 0; i < count; i++) midi_fx_to_host_emit(inst, out_msgs[i], out_lens[i]);

        /* Pre mode: also inject into Move's MIDI_IN so Move's native
         * instrument on the slot's recv channel plays it additively. We
         * override the channel byte with the slot's live recv channel —
         * forward_channel is the synth-internal routing hint and must
         * never reach Move. */
        if (inst->midi_fx_pre_mode && !inst->midi_fx_host_route && inst->host && inst->host->midi_inject_to_move) {
            int recv_ch = -2;
            if (inst->host->slot_recv_channel) {
                recv_ch = inst->host->slot_recv_channel((void *)inst);
            }
            for (int i = 0; i < count; i++) {
                if (out_lens[i] < 1) continue;
                uint8_t type = out_msgs[i][0] & 0xF0;
                uint8_t cin;
                switch (type) {
                    case 0x80: cin = 0x08; break;  /* Note-off */
                    case 0x90: cin = 0x09; break;  /* Note-on */
                    case 0xA0: cin = 0x0A; break;  /* Poly AT */
                    case 0xB0: cin = 0x0B; break;  /* CC */
                    case 0xC0: cin = 0x0C; break;  /* Program */
                    case 0xD0: cin = 0x0D; break;  /* Channel AT */
                    case 0xE0: cin = 0x0E; break;  /* Pitch bend */
                    default:   continue;           /* Skip sysex/realtime */
                }
                /* Decide whether this FX-output message reaches Move: skip
                 * note-ONs on held-pad pitches (Move plays them natively) and
                 * skip note-OFFs for pitches we never injected (an arp
                 * retriggering a held pad would otherwise silence Move's pad
                 * note AND echo the off back un-refcounted, draining the arp).
                 * Pure + unit-tested: chain_pre_inject.h, tests/host/
                 * test_chain_pre_inject.c. */
                if (!chain_pre_tick_should_inject(inst->pre_pad_held,
                                                  inst->pre_injected_notes,
                                                  out_msgs[i], out_lens[i])) {
                    continue;
                }
                uint8_t inject_status = out_msgs[i][0];
                if (recv_ch >= 0 && recv_ch <= 15) {
                    inject_status = (inject_status & 0xF0) | (uint8_t)recv_ch;
                }
                uint8_t pkt[4] = { (2 << 4) | cin, inject_status, out_msgs[i][1], out_msgs[i][2] };
                if (inst->host->midi_inject_to_move(pkt, 4) > 0) {
                    pre_mode_track_inject(inst, out_msgs[i], out_lens[i]);
                }
            }
        }
    }
    return delivered;
}

/* ==========================================================================
 * Per-instance MIDI FX helpers (for V2 API)
 * ========================================================================== */

/* Check whether an incoming note event is an echo of one we just injected
 * into Move's MIDI_IN (Pre mode). On match, note-off echoes decrement the
 * refcount so future note-ons on the same pitch are processed normally.
 * Returns 1 if the event should be dropped entirely (do not run MIDI FX,
 * do not dispatch to synth), 0 otherwise. */
static int pre_mode_is_echo(chain_instance_t *inst, const uint8_t *msg, int len) {
    if (!inst || !inst->midi_fx_pre_mode || len < 3) return 0;
    uint8_t type = msg[0] & 0xF0;
    if (type != 0x80 && type != 0x90) return 0;
    uint8_t note = msg[1];
    if (note >= 128) return 0;
    if (inst->pre_injected_notes[note] == 0) return 0;

    int is_note_off = (type == 0x80) || (type == 0x90 && msg[2] == 0);
    if (is_note_off) inst->pre_injected_notes[note]--;
    return 1;
}

/* Track one injected note-on so we can recognize its cable-2 echo and drop
 * it in pre_mode_is_echo. Called for every packet we write to the inject
 * SHM; note-off injections don't touch the refcount (the decrement happens
 * when the echo arrives). */
static inline void pre_mode_track_inject(chain_instance_t *inst,
                                         const uint8_t *out_msg, int out_len) {
    if (!inst || out_len < 3) return;
    uint8_t type = out_msg[0] & 0xF0;
    if (type != 0x90 || out_msg[2] == 0) return;  /* only real note-ons */
    uint8_t note = out_msg[1];
    if (note < 128 && inst->pre_injected_notes[note] < 255) {
        inst->pre_injected_notes[note]++;
    }
}

/* Inject one MIDI FX output message into Move's MIDI_IN (cable 2): rewrite the
 * channel byte to the slot's recv channel and bump the echo refcount so Move's
 * loopback is filtered. Shared by the immediate (note-driven) and delayed
 * (clock-driven) Pre-mode inject paths. */
static void pre_inject_one(chain_instance_t *inst, const uint8_t *m, int mlen, int recv_ch) {
    if (!inst || !inst->host || !inst->host->midi_inject_to_move || mlen < 1) return;
    uint8_t type = m[0] & 0xF0;
    uint8_t cin;
    switch (type) {
        case 0x80: cin = 0x08; break;
        case 0x90: cin = 0x09; break;
        case 0xA0: cin = 0x0A; break;
        case 0xB0: cin = 0x0B; break;
        case 0xC0: cin = 0x0C; break;
        case 0xD0: cin = 0x0D; break;
        case 0xE0: cin = 0x0E; break;
        default:   return;
    }
    uint8_t inject_status = m[0];
    if (recv_ch >= 0 && recv_ch <= 15) {
        inject_status = (uint8_t)((inject_status & 0xF0) | (uint8_t)recv_ch);
    }
    uint8_t pkt[4] = { (uint8_t)((2 << 4) | cin), inject_status, m[1], m[2] };
    if (inst->host->midi_inject_to_move(pkt, 4) > 0) {
        pre_mode_track_inject(inst, m, mlen);
    }
}

/* Flush the Pre-mode inject-delay buffer (the previous clock's clock-driven
 * output) into Move. Called at the start of each clock and on Stop. */
static void pre_delay_flush(chain_instance_t *inst) {
    for (int i = 0; i < inst->pre_delay_count; i++) {
        pre_inject_one(inst, inst->pre_delay_msg[i], inst->pre_delay_len[i],
                       inst->pre_delay_recv_ch);
    }
    inst->pre_delay_count = 0;
}

/* Send a note to synth with optional transposition (for chords) */
static void inst_send_note_to_synth(chain_instance_t *inst, const uint8_t *msg, int len, int source, int interval) {
    if (!inst || len < 3) return;

    uint8_t out_msg[3] = { msg[0], msg[1], msg[2] };

    if (interval != 0) {
        int transposed = (int)msg[1] + interval;
        if (transposed < 0 || transposed > 127) return;  /* Out of range */
        out_msg[1] = (uint8_t)transposed;
    }

    if (inst->synth_plugin_v2 && inst->synth_instance && inst->synth_plugin_v2->on_midi) {
        inst->synth_plugin_v2->on_midi(inst->synth_instance, out_msg, len, source);
    }
}

/* V2 on_midi handler */
void v2_on_midi(void *instance, const uint8_t *msg, int len, int source) {
    chain_instance_t *inst = (chain_instance_t *)instance;
    if (!inst || len < 1) return;

    /* Touch edge (capabilities.touch_observe): the synth asked for it and
     * nothing else in the slot did. Delivered before the clock, LFO, Pre-mode,
     * knob-mapping, MIDI FX and audio FX paths below, every one of which would
     * otherwise read it as a played note 0-9 -- and with its source unchanged,
     * which is how the synth tells a touch from a note. */
    if (source == MOVE_MIDI_SOURCE_TOUCH) {
        if (inst->synth_touch_observe && inst->synth_plugin_v2 &&
            inst->synth_instance && inst->synth_plugin_v2->on_midi)
            inst->synth_plugin_v2->on_midi(inst->synth_instance, msg, len, source);
        return;
    }

    chain_update_clock_runtime(msg, len);

    /* Reset synced LFO phases on MIDI Start (0xFA) */
    if (len >= 1 && msg[0] == 0xFA) {
        for (int i = 0; i < LFO_COUNT; i++) {
            if (inst->lfos[i].sync) {
                inst->lfos[i].phase = 0.0;
            }
        }
    }

    /* LFO retrigger: reset phase on first note-on of new phrase */
    lfo_process_midi(inst->lfos, msg, len);

    /* FX broadcast: forward only to audio FX with on_midi (e.g. ducker).
     * Skip synth, MIDI FX, and knob handling - this MIDI is from a
     * different channel than the slot's target. */
    if (source == MOVE_MIDI_SOURCE_FX_BROADCAST) {
        for (int f = 0; f < inst->fx_count; f++) {
            if (inst->fx_on_midi[f] && inst->fx_instances[f]) {
                inst->fx_on_midi[f](inst->fx_instances[f], msg, len, source);
            }
        }
        return;
    }

    /* Pre-mode echo filter: drop cable-2 MIDI_OUT echoes of notes we just
     * injected into Move's MIDI_IN. Must run before MIDI FX processing or
     * chord/arp would transform and re-inject the echo → feedback loop.
     * The pad-originated event (what the user played) is not tracked, so
     * it passes through normally. */
    if (pre_mode_is_echo(inst, msg, len)) return;

    /* Pre-mode pad-held tracker: only real (non-echo) pad notes reach here.
     * Track so the tick-path can avoid injecting notes the user is
     * currently holding — otherwise the injection refcount for that pitch
     * would stay > 0 and the pad's note-off would be falsely filtered as
     * an echo. Updated after the echo filter so our own injections don't
     * pollute the set. */
    if (inst->midi_fx_pre_mode && len >= 3) {
        uint8_t type = msg[0] & 0xF0;
        uint8_t note = msg[1];
        if (note < 128) {
            if (type == 0x90 && msg[2] > 0) {
                if (inst->pre_pad_held[note] < 255) inst->pre_pad_held[note]++;
            } else if (type == 0x80 || (type == 0x90 && msg[2] == 0)) {
                if (inst->pre_pad_held[note] > 0) inst->pre_pad_held[note]--;
            }
        }
    }

    /* Handle knob CC mappings -- on what is sent INTO the slot, in front of
     * its MIDI FX. Not on DIRECT: that is past the MIDI FX (below), usually
     * an effect's own output handed back, and an effect's output never meets
     * this intercept when the chain plays it itself. A MIDI effect that
     * speaks to its instrument in CCs 71-78 / 102-109 would lose them here. */
    if (source != MOVE_MIDI_SOURCE_DIRECT && len >= 3 && (msg[0] & 0xF0) == 0xB0) {
        uint8_t cc = msg[1];
        if (cc >= KNOB_CC_START && cc <= KNOB_CC_END) {
            for (int i = 0; i < inst->knob_mapping_count; i++) {
                if (inst->knob_mappings[i].cc == cc) {
                    const char *target = inst->knob_mappings[i].target;
                    const char *param = inst->knob_mappings[i].param;
                    chain_param_info_t *pinfo = knob_find_param(inst, target, param);
                    if (!pinfo) continue;

                    /* Calculate acceleration based on time between events */
                    uint64_t now = get_time_ms();
                    uint64_t last = inst->knob_last_time_ms[i];
                    inst->knob_last_time_ms[i] = now;
                    int accel = KNOB_ACCEL_MIN_MULT;
                    if (last > 0) {
                        uint64_t elapsed = now - last;
                        if (elapsed < KNOB_ACCEL_SLOW_MS) {
                            if (elapsed <= KNOB_ACCEL_FAST_MS) {
                                accel = KNOB_ACCEL_MAX_MULT;
                            } else {
                                float ratio = (float)(KNOB_ACCEL_SLOW_MS - elapsed) /
                                              (float)(KNOB_ACCEL_SLOW_MS - KNOB_ACCEL_FAST_MS);
                                accel = KNOB_ACCEL_MIN_MULT + (int)(ratio * (KNOB_ACCEL_MAX_MULT - KNOB_ACCEL_MIN_MULT));
                            }
                        }
                    }

                    /* Cap acceleration: enums never accelerate, ints limited */
                    int is_int = (pinfo->type == KNOB_TYPE_INT || pinfo->type == KNOB_TYPE_ENUM);
                    if (pinfo->type == KNOB_TYPE_ENUM) {
                        accel = KNOB_ACCEL_ENUM_MULT;
                    } else if (is_int && accel > KNOB_ACCEL_MAX_MULT_INT) {
                        accel = KNOB_ACCEL_MAX_MULT_INT;
                    }

                    /* Relative encoder: apply acceleration to base step */
                    float base_step = (pinfo->step > 0) ? pinfo->step
                        : (is_int ? (float)KNOB_STEP_INT : KNOB_STEP_FLOAT);

                    /* Relative, two's complement 7-bit: 1..63 is +1..+63
                     * detents, 127..65 is -1..-63. Move's own knobs only ever
                     * send +/-1, so decoding only those was sufficient for Move
                     * and silently wrong for everything else: an accelerated
                     * encoder (OXI E16, and most endless controllers) reports
                     * how many detents passed since the last message, so every
                     * fast turn fell into the else and was dropped. The control
                     * worked when crept and died when played. 0 is not a
                     * movement, and 64 is the unusable midpoint. */
                    if (msg[2] == 0 || msg[2] == 64) return;
                    int ticks = (msg[2] < 64) ? (int)msg[2] : (int)msg[2] - 128;
                    int mag = (ticks < 0) ? -ticks : ticks;

                    /* An encoder reporting more than one detent has already
                     * done the accelerating; applying the time-based multiplier
                     * on top would compound them. Enums never accelerate (see
                     * the cap above), so they advance one option per message. */
                    if (pinfo->type == KNOB_TYPE_ENUM) mag = 1;
                    else if (mag > 1) accel = KNOB_ACCEL_MIN_MULT;

                    float delta = base_step * (float)accel * (float)mag;
                    if (ticks < 0) delta = -delta;

                    float new_val = inst->knob_mappings[i].current_value + delta;
                    if (new_val < pinfo->min_val) new_val = pinfo->min_val;
                    if (new_val > pinfo->max_val) new_val = pinfo->max_val;
                    if (is_int) new_val = (float)((int)new_val);  /* Round to int */
                    inst->knob_mappings[i].current_value = new_val;

                    /* Format as int or float */
                    char val_str[16];
                    if (is_int) {
                        snprintf(val_str, sizeof(val_str), "%d", (int)new_val);
                    } else {
                        snprintf(val_str, sizeof(val_str), "%.3f", new_val);
                    }

                    knob_forward_value(inst, target, param, val_str);
                    return;
                }
            }
        }
        /* Absolute knob automation: CC 102-109 → knob 1-8 (0-127 scaled to param range).
         * Same knob mappings as CC 71-78, but interprets the value as an absolute
         * position rather than a relative encoder delta. Consumed here; not forwarded
         * to synth/FX. */
        if (cc >= KNOB_ABS_CC_START && cc <= KNOB_ABS_CC_END) {
            int target_cc = KNOB_CC_START + (cc - KNOB_ABS_CC_START);
            for (int i = 0; i < inst->knob_mapping_count; i++) {
                if (inst->knob_mappings[i].cc == target_cc) {
                    const char *target = inst->knob_mappings[i].target;
                    const char *param = inst->knob_mappings[i].param;
                    chain_param_info_t *pinfo = knob_find_param(inst, target, param);
                    if (!pinfo) return;

                    float abs_val = pinfo->min_val + ((float)msg[2] / 127.0f) * (pinfo->max_val - pinfo->min_val);
                    int is_int = (pinfo->type == KNOB_TYPE_INT || pinfo->type == KNOB_TYPE_ENUM);
                    if (is_int) abs_val = (float)((int)(abs_val + 0.5f));
                    if (abs_val < pinfo->min_val) abs_val = pinfo->min_val;
                    if (abs_val > pinfo->max_val) abs_val = pinfo->max_val;
                    inst->knob_mappings[i].current_value = abs_val;

                    char val_str[16];
                    if (is_int) snprintf(val_str, sizeof(val_str), "%d", (int)abs_val);
                    else        snprintf(val_str, sizeof(val_str), "%.3f", abs_val);

                    knob_forward_value(inst, target, param, val_str);
                    return;
                }
            }
            return;  /* CC 102-109 consumed even if unmapped — don't forward to synth */
        }
    }

    /* DIRECT (move_host_ext_v1_t.midi_send_slot_direct): straight to the
     * instrument and the audio FX, past the MIDI FX — and past
     * midi_fx_host_route, which is about what the MIDI FX make. The sender
     * already ran this slot's MIDI FX on it, or chose not to. */
    if (source == MOVE_MIDI_SOURCE_DIRECT) {
        if (len > 3) len = 3;
        if (inst->synth_plugin_v2 && inst->synth_instance && inst->synth_plugin_v2->on_midi)
            inst->synth_plugin_v2->on_midi(inst->synth_instance, msg, len, MOVE_MIDI_SOURCE_EXTERNAL);
        for (int f = 0; f < inst->fx_count; f++)
            if (inst->fx_on_midi[f] && inst->fx_instances[f])
                inst->fx_on_midi[f](inst->fx_instances[f], msg, len, MOVE_MIDI_SOURCE_EXTERNAL);
        return;
    }

    /* Process through MIDI FX modules (if any loaded) */
    uint8_t out_msgs[MIDI_FX_MAX_OUT_MSGS][3];
    int out_lens[MIDI_FX_MAX_OUT_MSGS];
    int out_count = v2_process_midi_fx(inst, msg, len, out_msgs, out_lens, MIDI_FX_MAX_OUT_MSGS);

    /* midi_fx_host_route: the WHOLE output -- transforms of notes as well as
     * what a generator made -- goes to the host and nothing to the synth. The
     * host sent these notes here only to borrow this slot's MIDI FX; the
     * instrument they are for is not this slot's. Nothing else below applies
     * (no Pre inject: the host sends the result on itself). */
    if (inst->midi_fx_host_route) {
        for (int i = 0; i < out_count; i++) midi_fx_to_host_emit(inst, out_msgs[i], out_lens[i]);
        return;
    }

    /* Send processed messages to synth */
    for (int i = 0; i < out_count; i++) {
        if (inst->synth_plugin_v2 && inst->synth_instance && inst->synth_plugin_v2->on_midi) {
            inst->synth_plugin_v2->on_midi(inst->synth_instance, out_msgs[i], out_lens[i], source);
        }
    }

    /* Pre mode: also inject into Move's MIDI_IN (cable 2) so Move's native
     * instrument on the slot's recv channel plays the transformed stream
     * additively. The channel byte must be the slot's RECV channel — not
     * the FX output's channel (which carries forward_channel from the
     * synth-side remap). forward_channel is purely a synth-internal hint
     * (e.g. minijv part 6); Move tracks listen on recv.
     *
     * Root-match skip: if an output note matches the input note exactly
     * (same status + data1), Move's pad already triggered it via the
     * cable-0 pad path. Injecting would double-trigger the same note on
     * the track instrument. Chord-style FX emit root+intervals; only the
     * intervals need injecting. */
    /* Clock/transport-driven generators (e.g. Beat Bank, breakbeat) emit their
     * notes in response to a 1-byte realtime message — Clock/Start/Continue/Stop
     * (len < 2) — not a pad. The tick path already injects such generator output
     * in Pre mode; mirror that here so on-clock chain generators reach Move's
     * track too. Stop (0xFC) must be included: it flushes note-offs, and
     * skipping them would strand held notes on Move's track. There is no pad
     * involved, so the root-match echo skip below stays note-input-only, and
     * pre_mode_track_inject still guards the cable-2 loopback. */
    int clock_gen = (len == 1 && (msg[0] == 0xF8u || msg[0] == 0xFAu ||
                                  msg[0] == 0xFBu || msg[0] == 0xFCu));

    /* midi_fx_to_host: what the FX generated from the CLOCK also goes to the
     * host. Never the output of a note it was sent (len >= 2): that is a
     * transform of someone's playing — and when a host-side sequencer plays
     * its own clip into this slot, an echo of what it already holds. Not tied
     * to Pre mode, and nothing here reaches Move. */
    if (chain_fx_input_is_clock(msg, len)) {
        for (int i = 0; i < out_count; i++) midi_fx_to_host_emit(inst, out_msgs[i], out_lens[i]);
    }
    if (inst->midi_fx_pre_mode && inst->host && inst->host->midi_inject_to_move
        && (len >= 2 || clock_gen)) {
        int recv_ch = -2;
        if (inst->host->slot_recv_channel) {
            recv_ch = inst->host->slot_recv_channel(instance);
        }
        if (clock_gen) {
            /* Record-align (inject-only): a clock-driven step fires on the same
             * 0xF8 that advances Move's step, so injecting it immediately makes
             * Move record it against the PREVIOUS step (one 16th early). Delay
             * the inject one clock so it lands after the advance — while the
             * synth send above stayed immediate, keeping local timing tight.
             *   Start (0xFA): downbeat injects now (Move is at step 0, no
             *                 advance yet); drop any stale buffer first.
             *   Clock/Continue (0xF8/0xFB): flush the prior clock, buffer this.
             *   Stop (0xFC): flush prior AND inject now — note-offs must not
             *                strand a held note on Move's track. */
            int is_start = (msg[0] == 0xFAu);
            int is_stop  = (msg[0] == 0xFCu);
            if (is_start) inst->pre_delay_count = 0;   /* fresh bar: no stale inject */
            else          pre_delay_flush(inst);        /* the prior clock's output */
            int immediate = is_start || is_stop;
            inst->pre_delay_recv_ch = recv_ch;
            for (int i = 0; i < out_count; i++) {
                if (out_lens[i] < 1) continue;
                if (immediate) {
                    pre_inject_one(inst, out_msgs[i], out_lens[i], recv_ch);
                } else if (inst->pre_delay_count < CHAIN_PRE_DELAY_MAX) {
                    int k = inst->pre_delay_count++;
                    inst->pre_delay_msg[k][0] = out_msgs[i][0];
                    inst->pre_delay_msg[k][1] = out_msgs[i][1];
                    inst->pre_delay_msg[k][2] = out_msgs[i][2];
                    inst->pre_delay_len[k]    = out_lens[i];
                }
            }
        } else {
            /* Note-driven (pad) Pre-mode inject: immediate. Skip events
             * identical to the input pad event — Move already triggered them
             * via the cable-0 pad path (injecting would double-trigger). */
            for (int i = 0; i < out_count; i++) {
                if (out_lens[i] < 1) continue;
                if (out_lens[i] >= 2 &&
                    out_msgs[i][0] == msg[0] && out_msgs[i][1] == msg[1]) {
                    continue;
                }
                pre_inject_one(inst, out_msgs[i], out_lens[i], recv_ch);
            }
        }
    }

    /* Forward MIDI to audio FX that have on_midi (e.g. ducker) */
    for (int f = 0; f < inst->fx_count; f++) {
        if (inst->fx_on_midi[f] && inst->fx_instances[f]) {
            for (int j = 0; j < out_count; j++) {
                inst->fx_on_midi[f](inst->fx_instances[f], out_msgs[j], out_lens[j], source);
            }
        }
    }
}

/* V2 set_param handler */

