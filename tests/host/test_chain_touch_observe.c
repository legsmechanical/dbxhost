/*
 * capabilities.touch_observe, the chain half, run for real: what does
 * v2_on_midi do with a MOVE_MIDI_SOURCE_TOUCH message?
 *
 *   - It reaches the SYNTH, once, unchanged, with its source still TOUCH --
 *     the source is how a generator tells a knob/jog touch from a note 0-9.
 *   - It reaches NOTHING else in the slot: not the MIDI FX, not the LFO
 *     retrigger, not Pre-mode injection into Move, not the audio FX.
 *   - A synth that did not opt in gets nothing at all.
 *
 * And the fork's own DIRECT source, which used to be 5 (now upstream's TOUCH),
 * still behaves as DIRECT: past the MIDI FX, delivered as EXTERNAL.
 *
 * Runs the real chain_midi.c with in-process fakes for every receiver.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chain_internal.h"

/* ------------------------------------------------------------------ stubs */
/* chain_midi.c pulls these from the other chain units; none decide routing. */
CHAIN_INTERNAL void v2_chain_log(chain_instance_t *inst, const char *msg) {
    (void)inst; (void)msg;
}
CHAIN_INTERNAL int parse_chain_params(const char *module_path,
                                      chain_param_info_t *params, int *count) {
    (void)module_path; (void)params;
    if (count) *count = 0;
    return 0;
}
CHAIN_INTERNAL void chain_child_keys_load(chain_child_keys_t *ck, const char *module_path) {
    (void)module_path;
    if (ck) { ck->ntmpl = 0; ck->nalias = 0; }
}
CHAIN_INTERNAL int parse_ui_hierarchy_cache(const char *module_path, char *out, int out_len) {
    (void)module_path;
    if (out && out_len > 0) out[0] = '\0';
    return 0;
}
CHAIN_INTERNAL int json_get_int_in_section(const char *json, const char *section_key,
                                           const char *key, int *out) {
    (void)json; (void)section_key; (void)key; (void)out;
    return -1;
}
CHAIN_INTERNAL int json_get_flag_in_section(const char *json, const char *section_key,
                                            const char *key) {
    (void)json; (void)section_key; (void)key;
    return 0;
}
CHAIN_INTERNAL void chain_mod_clear_target_entries(chain_instance_t *inst,
                                                   const char *target, int restore_base) {
    (void)inst; (void)target; (void)restore_base;
}
CHAIN_INTERNAL chain_param_info_t *knob_find_param(chain_instance_t *inst,
                                                   const char *target, const char *param) {
    (void)inst; (void)target; (void)param;
    return NULL;
}
CHAIN_INTERNAL void knob_forward_value(chain_instance_t *inst, const char *target,
                                       const char *param, const char *val_str) {
    (void)inst; (void)target; (void)param; (void)val_str;
}

/* ------------------------------------------------------------------ fakes */
static int failures = 0;
#define OK(cond, what) do { if (!(cond)) { fprintf(stderr, "FAIL: %s\n", what); failures++; } } while (0)

static int synth_n, synth_src, synth_len;
static uint8_t synth_msg[3];
static void fake_synth_on_midi(void *instance, const uint8_t *msg, int len, int source) {
    (void)instance;
    synth_n++; synth_src = source; synth_len = len;
    memcpy(synth_msg, msg, (size_t)(len > 3 ? 3 : len));
}

static int mfx_n;
static int fake_mfx_process(void *instance, const uint8_t *in_msg, int in_len,
                            uint8_t out_msgs[][3], int out_lens[], int max_out) {
    (void)instance; (void)max_out;
    mfx_n++;
    out_msgs[0][0] = in_msg[0];
    out_msgs[0][1] = in_len > 1 ? in_msg[1] : 0;
    out_msgs[0][2] = in_len > 2 ? in_msg[2] : 0;
    out_lens[0] = in_len;
    return 1;
}

static int afx_n, afx_src;
static void fake_afx_on_midi(void *instance, const uint8_t *msg, int len, int source) {
    (void)instance; (void)msg; (void)len;
    afx_n++; afx_src = source;
}

static int injected;
static int stub_inject(const uint8_t *msg, int len) { (void)msg; injected++; return len; }
static int stub_recv(void *instance) { (void)instance; return 0; }

static void reset_counts(void) {
    synth_n = 0; synth_src = -1; synth_len = 0; memset(synth_msg, 0, sizeof(synth_msg));
    mfx_n = 0; afx_n = 0; afx_src = -1; injected = 0;
}

int main(void) {
    /* ---- the values: TOUCH is upstream's 5; DIRECT is clear of every
     *      upstream source (0, 2, 3, 4, 5) so a module built against
     *      upstream's header never meets a 5 that means something else. ---- */
    OK(MOVE_MIDI_SOURCE_TOUCH == 5, "MOVE_MIDI_SOURCE_TOUCH is not 5, the value upstream modules test for");
    OK(MOVE_MIDI_SOURCE_DIRECT != MOVE_MIDI_SOURCE_TOUCH &&
       MOVE_MIDI_SOURCE_DIRECT != MOVE_MIDI_SOURCE_INTERNAL &&
       MOVE_MIDI_SOURCE_DIRECT != MOVE_MIDI_SOURCE_EXTERNAL &&
       MOVE_MIDI_SOURCE_DIRECT != MOVE_MIDI_SOURCE_HOST &&
       MOVE_MIDI_SOURCE_DIRECT != MOVE_MIDI_SOURCE_FX_BROADCAST &&
       MOVE_MIDI_SOURCE_DIRECT != 1,
       "MOVE_MIDI_SOURCE_DIRECT collides with a source value upstream uses or may take next");

    chain_instance_t *inst = calloc(1, sizeof(*inst));
    if (!inst) { fprintf(stderr, "FAIL: out of memory\n"); return 1; }
    chain_alloc_position_storage(inst);

    static host_api_v1_t host;
    memset(&host, 0, sizeof(host));
    host.midi_inject_to_move = stub_inject;
    host.slot_recv_channel = stub_recv;
    inst->host = &host;

    static plugin_api_v2_t synth;
    memset(&synth, 0, sizeof(synth));
    synth.on_midi = fake_synth_on_midi;
    inst->synth_plugin_v2 = &synth;
    inst->synth_instance = (void *)&synth;

    static midi_fx_api_v1_t mfx;
    memset(&mfx, 0, sizeof(mfx));
    mfx.process_midi = fake_mfx_process;
    inst->midi_fx_plugins[0] = &mfx;
    inst->midi_fx_instances[0] = (void *)&mfx;
    inst->midi_fx_count = 1;

    inst->fx_on_midi[0] = fake_afx_on_midi;
    inst->fx_instances[0] = (void *)&host;
    inst->fx_count = 1;

    inst->midi_fx_pre_mode = 1;            /* Pre mode would inject a played note into Move */
    inst->lfos[0].retrigger = 1;
    inst->lfos[0].phase = 0.5;

    /* ---- control: a played note 3 reaches every receiver, so a zero below
     *      means "not sent", never "the fake is not wired". ---- */
    {
        const uint8_t on[3] = { 0x90, 3, 100 }, off[3] = { 0x80, 3, 0 };
        reset_counts();
        v2_on_midi(inst, on, 3, MOVE_MIDI_SOURCE_INTERNAL);
        OK(synth_n == 1 && mfx_n == 1 && afx_n == 1, "control: a played note did not reach synth, MIDI FX and audio FX");
        OK(inst->lfos[0].phase == 0.0 && inst->lfos[0].held_count == 1, "control: a played note did not retrigger the LFO");
        v2_on_midi(inst, off, 3, MOVE_MIDI_SOURCE_INTERNAL);
        inst->lfos[0].phase = 0.5;
    }

    /* ---- TOUCH, synth opted in: the synth alone, unchanged, source TOUCH ---- */
    inst->synth_touch_observe = 1;
    for (int n = 0; n <= 9; n++) {
        if (n == 8) continue;                   /* volume touch is the host's; never sent */
        const uint8_t on[3] = { 0x90, (uint8_t)n, 127 }, off[3] = { 0x80, (uint8_t)n, 0 };
        reset_counts();
        v2_on_midi(inst, on, 3, MOVE_MIDI_SOURCE_TOUCH);
        OK(synth_n == 1, "a touch-on did not reach the opted-in synth exactly once");
        OK(synth_src == MOVE_MIDI_SOURCE_TOUCH, "the synth got a touch with its source rewritten (it cannot tell it from a note)");
        OK(synth_len == 3 && memcmp(synth_msg, on, 3) == 0, "the touch reached the synth altered");
        OK(mfx_n == 0, "a touch went through the slot's MIDI FX");
        OK(afx_n == 0, "a touch reached the slot's audio FX");
        OK(injected == 0, "a touch was injected into Move's track (Pre mode)");
        OK(inst->lfos[0].phase == 0.5 && inst->lfos[0].held_count == 0, "a touch retriggered / held the LFO");

        reset_counts();
        v2_on_midi(inst, off, 3, MOVE_MIDI_SOURCE_TOUCH);
        OK(synth_n == 1 && synth_src == MOVE_MIDI_SOURCE_TOUCH && memcmp(synth_msg, off, 3) == 0,
           "a touch-off did not reach the synth unchanged as TOUCH");
        OK(mfx_n == 0 && afx_n == 0 && injected == 0, "a touch-off leaked past the synth");
    }

    /* ---- TOUCH, synth did not opt in: nothing, anywhere ---- */
    inst->synth_touch_observe = 0;
    {
        const uint8_t on[3] = { 0x90, 9, 127 };
        reset_counts();
        v2_on_midi(inst, on, 3, MOVE_MIDI_SOURCE_TOUCH);
        OK(synth_n == 0 && mfx_n == 0 && afx_n == 0 && injected == 0,
           "a touch reached a slot whose synth never asked for it");
        OK(inst->lfos[0].held_count == 0, "an unwanted touch still counted as a held note");
    }

    /* ---- DIRECT keeps its meaning at its new value ---- */
    inst->midi_fx_pre_mode = 0;
    {
        const uint8_t on[3] = { 0x90, 60, 100 };
        reset_counts();
        v2_on_midi(inst, on, 3, MOVE_MIDI_SOURCE_DIRECT);
        OK(synth_n == 1 && synth_src == MOVE_MIDI_SOURCE_EXTERNAL, "DIRECT did not reach the synth as EXTERNAL");
        OK(mfx_n == 0, "DIRECT went through the MIDI FX");
        OK(afx_n == 1 && afx_src == MOVE_MIDI_SOURCE_EXTERNAL, "DIRECT did not reach the audio FX as EXTERNAL");
    }

    if (failures) { fprintf(stderr, "test_chain_touch_observe: %d failure(s)\n", failures); return 1; }
    printf("PASS: test_chain_touch_observe\n");
    return 0;
}
