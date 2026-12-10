/* tests/test_offline_take_offthread.c — an OFFLINE take's state is made OFF
 * the SPI thread (seq8_resample.c, rs_off_*; the save worker's stable
 * snapshot, seq8_state.c snap_stable).
 *
 * The host's copy of the engine loads this project's state. Serializing it in
 * the set_param that asks for the take cost the SPI thread 1.25-1.8 ms per
 * Export stem on the device (more as a project grows). Where there is a feeder
 * thread it is snapshotted there instead:
 *   - the ask serializes nothing: the take reads RECORDING at 0 frames, and
 *     nothing reaches the host until the snapshot is in;
 *   - the render then begins it at the host with that state — the project as
 *     it is (an edit made during the snapshot is in it);
 *   - Stop while it waits: never begun; the next take gets its own state;
 *   - the feeder starved by edits: the state is made inline, as a save's is;
 *   - too big, or the host refusing at the begin: recorded in real time, and
 *     the reason said;
 *   - with no feeder (the copies themselves): inline, as before.
 * The worker is pumped by hand (g_save_test_async), so every order is
 * deterministic. */
#include "harness.h"

static void note_at(hx_t *h, int t, int c, int step, int pitch) {
    char k[48], v[16];
    snprintf(k, sizeof k, "t%d_c%d_step_%d_toggle", t, c, step);
    snprintf(v, sizeof v, "%d 100", pitch);
    hx_set_param(h, k, v);
}

static hx_t *rig(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst;
    HX_ASSERT(h, "create failed");
    inst = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t1_route", "schwung");
    note_at(h, 1, 0, 0, 60);  note_at(h, 1, 0, 8, 64);
    inst->tracks[1].clips[0].length = 16;                /* 1 bar */
    return h;
}

static char g_ref[1u << 20];
static const char *serialize_now(seq8_instance_t *inst) {
    FILE *f = fmemopen(g_ref, sizeof g_ref - 1, "w");
    long n;
    seq8_do_serialize(inst, f);
    n = ftell(f);
    fclose(f);
    g_ref[n] = '\0';
    return g_ref;
}

/* an edit (a note) made between the snapshot's two passes, once */
static hx_t *g_h;
static int g_edit_left;
static void hook_edit(seq8_instance_t *inst, int stage) {
    (void)inst;
    if (stage == 1 && g_edit_left > 0) { g_edit_left--; note_at(g_h, 1, 0, 4, 67); }
}
/* an edit at every pass: the worker never gets two that agree */
static void hook_always(seq8_instance_t *inst, int stage) {
    if (stage == 1) __atomic_add_fetch(&inst->save_gen, 2, __ATOMIC_ACQ_REL);
}

#define ASK "1 0 1 0 0 2 |/x/pre.wav"

int main(void) {
    hx_t *h;
    seq8_instance_t *inst;
    const char *state;
    uint32_t inl;
    int b;

    hx_stub_ot_enable(1);
    g_save_test_async = 1;

    /* ---- the ask serializes nothing; the render begins it once the state is in ---- */
    h = rig(); inst = (seq8_instance_t *)h->inst; g_h = h;
    inl = g_take_test_inline;
    b = hx_stub_ot_begins();
    hx_set_param(h, "resample_clip", ASK);
    HX_ASSERT(g_take_test_inline == inl, "the ask serialized the project on the SPI thread");
    HX_ASSERT(inst->resample_offline && inst->resample_snap && inst->resample_state == RS_RECORDING &&
              inst->resample_done == 0 && !inst->playing, "the take does not wait, offline, at 0 frames");
    HX_ASSERT(inst->resample_rt_why == RS_RT_NONE, "a waiting take says it records in real time");
    hx_render(h, 3);
    HX_ASSERT(hx_stub_ot_begins() == b, "begun at the host before its state was made");
    HX_ASSERT(hx_count_midi(h, HX_MIDI_INTERNAL) == 0, "the live engine played the clip while it waited");
    g_save_test_hook = hook_edit; g_edit_left = 1;
    take_worker_poll(inst);
    g_save_test_hook = NULL;
    HX_ASSERT(g_edit_left == 0, "rig: the edit was never made");
    HX_ASSERT(inst->take_phase == SAVE_READY, "the feeder did not make the state");
    hx_render(h, 1);
    HX_ASSERT(hx_stub_ot_begins() == b + 1 && !inst->resample_snap, "not begun once the state was in");
    HX_ASSERT(g_take_test_inline == inl, "serialized on the SPI thread after all");
    hx_stub_ot_take(&state, NULL);
    HX_ASSERT(!strcmp(state, serialize_now(inst)), "the state handed over is not the project as it is");
    HX_ASSERT(strstr(state, ":67:"), "an edit made during the snapshot is not in it");
    HX_ASSERT(!strcmp(hx_stub_ot_take(NULL, NULL)->val, ASK) && hx_stub_ot_take(NULL, NULL)->slot == 1 &&
              hx_stub_ot_take(NULL, NULL)->kind == MOVE_CAPTURE_SLOT_PRE, "not the take that was asked for");
    hx_stub_ot_set(MOVE_OFFLINE_DONE, 88200, 88200);
    hx_render(h, 1);
    HX_ASSERT(inst->resample_state == RS_DONE, "the take did not finish");
    hx_set_param(h, "resample_clear", "1");

    /* ---- Stop while it waits: never begun; the next take its own state ---- */
    b = hx_stub_ot_begins();
    hx_set_param(h, "resample_clip", ASK);
    HX_ASSERT(inst->resample_snap, "rig: waiting");
    hx_set_param(h, "transport", "stop");
    HX_ASSERT(inst->resample_state == RS_CANCELLED && !inst->resample_offline && !inst->resample_snap,
              "Stop did not cancel a take waiting for its state");
    take_worker_poll(inst);
    hx_render(h, 2);
    HX_ASSERT(hx_stub_ot_begins() == b, "a cancelled take was begun at the host");
    hx_set_param(h, "resample_clear", "1");
    note_at(h, 1, 0, 12, 71);                            /* after the stale snapshot */
    hx_set_param(h, "resample_clip", ASK);
    hx_render(h, 1);                                     /* (the stale answer: asked again) */
    HX_ASSERT(hx_stub_ot_begins() == b, "begun with an earlier take's state");
    take_worker_poll(inst);
    hx_render(h, 1);
    HX_ASSERT(hx_stub_ot_begins() == b + 1, "the next take was not begun");
    hx_stub_ot_take(&state, NULL);
    HX_ASSERT(strstr(state, ":71:") && !strcmp(state, serialize_now(inst)), "the next take got a stale state");
    hx_set_param(h, "transport", "stop");
    hx_set_param(h, "resample_clear", "1");

    /* ---- the feeder starved by edits: made inline, as a save is ---- */
    b = hx_stub_ot_begins();
    hx_set_param(h, "resample_clip", ASK);
    g_save_test_hook = hook_always;
    take_worker_poll(inst);
    g_save_test_hook = NULL;
    HX_ASSERT(inst->take_phase == SAVE_GAVE_UP, "rig: the worker did not give up");
    inl = g_take_test_inline;
    hx_render(h, 1);
    HX_ASSERT(hx_stub_ot_begins() == b + 1 && g_take_test_inline == inl + 1,
              "a starved snapshot was not made inline and begun");
    hx_stub_ot_take(&state, NULL);
    HX_ASSERT(!strcmp(state, serialize_now(inst)), "the inline state is not the project's");
    hx_set_param(h, "transport", "stop");
    hx_set_param(h, "resample_clear", "1");

    /* ---- the host refusing at the begin: real time, and why ---- */
    hx_set_param(h, "resample_clip", ASK);
    take_worker_poll(inst);
    hx_stub_ot_refuse(MOVE_OFFLINE_ERR_SPLIT);
    hx_render(h, 1);
    HX_ASSERT(!inst->resample_offline && inst->playing && inst->resample_state == RS_ARMED,
              "a take the host refused was not recorded in real time");
    HX_ASSERT(inst->resample_rt_why == RS_RT_SPLIT, "the host's reason is not said");
    hx_stub_ot_refuse(0);
    hx_set_param(h, "transport", "stop");
    hx_set_param(h, "resample_clear", "1");

    /* ---- too big: real time, TOO BIG ---- */
    hx_set_param(h, "resample_clip", ASK);
    inst->take_ready_seq = inst->take_seq;               /* the worker's verdict */
    inst->take_phase = SAVE_TOOBIG;
    hx_render(h, 1);
    HX_ASSERT(!inst->resample_offline && inst->playing && inst->resample_rt_why == RS_RT_BIG,
              "a state too big to copy was not recorded in real time, saying so");
    hx_set_param(h, "transport", "stop");
    hx_set_param(h, "resample_clear", "1");
    hx_destroy(h);

    /* ---- no feeder: inline, begun by the ask, as before ---- */
    g_save_test_async = 0;
    h = rig(); inst = (seq8_instance_t *)h->inst;
    inl = g_take_test_inline;
    b = hx_stub_ot_begins();
    hx_set_param(h, "resample_clip", ASK);
    HX_ASSERT(hx_stub_ot_begins() == b + 1 && !inst->resample_snap && g_take_test_inline == inl + 1,
              "with no feeder the take did not begin at once");
    hx_destroy(h);

    printf("PASS: an offline take's state is made off the SPI thread, and begun once it is in\n");
    return 0;
}
