/* tests/test_state_save_offthread.c — the deferred save serializes OFF the SPI
 * thread.
 *
 * Chunk 0 used to run the whole serializer inside get_param, on the SPI thread:
 * 4 ms at 122 KB against a 2.9 ms frame. A non-RT worker does it now, reading
 * live structures the SPI thread keeps changing, so what must hold is:
 *   - chunk 0 never serializes on the caller's thread while the worker can;
 *   - the blob is byte-identical to the inline serializer's, song or no song;
 *   - an edit during a pass is discarded and redone, whichever way it is seen
 *     (the generation, or the two passes disagreeing);
 *   - edits that never stop still end in a save (the inline fallback);
 *   - one project's blob is never served after a switch to another;
 *   - refusals, dirty tracking and teardown keep their old guarantees.
 *
 * The worker is driven by hand here (save_worker_poll) so every interleaving is
 * exact. tests/test_state_save_stress.c runs the real thread. */
#include "harness.h"
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <pthread.h>

static int ok_count = 0;
#define OK(msg) do { printf("  ok   — %s\n", msg); ok_count++; } while (0)

static char g_ref[1u << 20], g_got[(1u << 20) + 65536];

static long ref_serialize(seq8_instance_t *inst) {
    FILE *f = fmemopen(g_ref, sizeof(g_ref) - 1, "w");
    seq8_do_serialize(inst, f);
    long n = ftell(f);
    fclose(f);
    g_ref[n] = '\0';
    return n;
}

static int chunk0(hx_t *h, char *part, int cap) {
    return hx_get_param(h, "state_chunk_0", part, cap);
}

/* What ui_dsp_bridge.mjs does, with the worker pumped by hand. */
static int fetch(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    static char part[32769];
    int n = 0;
    for (int tries = 0; ; tries++) {
        n = chunk0(h, part, sizeof(part));
        if (n <= 0 || strcmp(part, SEQ8_STATE_PENDING)) break;
        HX_ASSERT(tries < 4, "chunk 0 stayed pending with the worker run");
        save_worker_poll(inst);
    }
    if (n <= 0) { g_got[0] = '\0'; return 0; }
    memcpy(g_got, part, (size_t)n);
    int total = n;
    for (int i = 1; i < 40 && (uint32_t)total < inst->state_snap_len; i++) {
        char key[32];
        snprintf(key, sizeof(key), "state_chunk_%d", i);
        int got = hx_get_param(h, key, part, sizeof(part));
        if (got <= 0) break;
        memcpy(g_got + total, part, (size_t)got);
        total += got;
    }
    g_got[total] = '\0';
    return total;
}

static hx_t *make(void) {
    g_save_test_async = 1;
    hx_t *h = hx_create(NULL);
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    hx_set_param(h, "bpm", "121");
    return h;
}

/* ---- the hook: an edit landing at an exact point of the worker's run ---- */
static hx_t *g_h;
static int g_edit_at, g_edits_left, g_hook_calls;
static const char *g_edit_key, *g_edit_val;
static void hook_edit(seq8_instance_t *inst, int stage) {
    (void)inst;
    g_hook_calls++;
    if (stage == g_edit_at && g_edits_left > 0) {
        g_edits_left--;
        hx_set_param(g_h, g_edit_key, g_edit_val);
    }
}
/* A mutation NOTHING announces: no set_param, no generation. */
static int g_poke_left;
static void hook_poke(seq8_instance_t *inst, int stage) {
    if (stage == 1 && g_poke_left > 0) { g_poke_left--; inst->metro_vol = (uint8_t)(inst->metro_vol + 1); }
}
/* Changed for pass 2 only, then put back: pass 2 alone holds a value the engine
 * no longer has, and only comparing the two passes can tell. */
static int g_flip_left;
static void hook_flip(seq8_instance_t *inst, int stage) {
    if (g_flip_left <= 0) return;
    if (stage == 1) inst->metro_vol = 91;
    if (stage == 2) { inst->metro_vol = 90; g_flip_left--; }
}
static void *worker_thread(void *arg) {
    save_worker_poll((seq8_instance_t *)arg);
    return NULL;
}

/* A render block in progress across the two passes' boundary. */
static int g_render_left;
static void hook_render(seq8_instance_t *inst, int stage) {
    g_hook_calls++;
    if (stage != 1) return;
    if (g_render_left > 0) {
        g_render_left--;
        __atomic_store_n(&inst->save_render_seq, inst->save_render_seq | 1u, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&inst->save_render_seq, (inst->save_render_seq | 1u) + 1u, __ATOMIC_RELEASE);
    }
}
/* The project changes under a pass. */
static void hook_switch(seq8_instance_t *inst, int stage) {
    (void)inst;
    if (stage == 1 && g_edits_left > 0) {
        g_edits_left--;
        hx_set_param(g_h, "state_path", "/tmp/dbx-offthread-other.json");
    }
}

/* What the worker writes for this state, as one pass. */
static long worker_bytes(seq8_instance_t *inst, char *buf, size_t cap) {
    FILE *f = fmemopen(buf, cap - 1, "w");
    seq8_serialize_body(inst, f, 1);
    long n = ftell(f);
    fclose(f);
    return n;
}

static uint32_t gen_of(seq8_instance_t *inst) {
    return __atomic_load_n(&inst->save_gen, __ATOMIC_ACQUIRE);
}

/* The song owns every hidden row of every track: one region each. */
static void own_all_rows(seq8_instance_t *inst) {
    for (int t = 0; t < NUM_TRACKS; t++) {
        for (int i = 0; i < SONG_ROWS; i++) {
            song_rg_t *r = &inst->song.rg[t][i];   /* internal: fixture — every hidden row owned, which no edit path builds */
            memset(r, 0, sizeof *r);
            r->row = (uint8_t)i; r->id = (uint8_t)(i + 1);   /* (its span: its region's) */
        }
        inst->song.rg_n[t] = SONG_ROWS;   /* internal: fixture — every hidden row owned, which no edit path builds */
    }
    for (int i = 0; i < SONG_ROWS; i++)   /* internal: fixture — their song-wide regions */
        inst->song.sr[i] = (song_sr_t){ .start = (uint32_t)i * 16u, .len = 16, .id = (uint8_t)(i + 1), .flags = SONG_SR_UNIQUE,
                                        .tracks = (uint8_t)((1u << NUM_TRACKS) - 1u) };
    inst->song.sr_n = SONG_ROWS;   /* internal: fixture — their song-wide regions */
    song_store_index(&inst->song);   /* internal: fixture — the store's region index, as the store keeps it */
    for (int i = 0; i < SONG_ROWS; i++) hid_row_ensure(inst, i);   /* as a placement does */
}

int main(void) {
    static char part[32769];

    /* ⭐ Chunk 0 does not serialize on the caller's thread. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        g_save_test_inline = 0;
        int n = chunk0(h, part, sizeof(part));
        HX_ASSERT(n > 0 && !strcmp(part, SEQ8_STATE_PENDING), "chunk 0 says PENDING");
        HX_ASSERT(g_save_test_inline == 0, "nothing was serialized on the caller's thread");
        HX_ASSERT(inst->state_snap_len == 0, "no snapshot is on offer yet");
        HX_ASSERT(inst->state_dirty != 0, "still dirty");
        n = chunk0(h, part, sizeof(part));
        HX_ASSERT(!strcmp(part, SEQ8_STATE_PENDING), "asking again before the worker ran: still PENDING");
        n = hx_get_param(h, "state_chunk_1", part, sizeof(part));
        HX_ASSERT(n == 0, "a later chunk serves nothing while the worker owns the buffer");
        save_worker_poll(inst);
        n = fetch(h);
        long r = ref_serialize(inst);
        HX_ASSERT(n == r && !memcmp(g_got, g_ref, (size_t)r), "byte-identical to the inline serializer");
        HX_ASSERT(g_save_test_inline == 0, "and still nothing inline");
        HX_ASSERT(inst->state_dirty == 0, "clean once the last chunk is served");
        OK("⭐ chunk 0 answers PENDING, the worker serializes, the bytes match the inline path");
        hx_destroy(h);
    }

    /* Byte-identical across a multi-chunk project with drum lanes and a song. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        char k[64], v[32];
        for (int t = 1; t < NUM_TRACKS; t++)
            for (int c = 0; c < NUM_CLIPS; c++)
                for (int s = 0; s < 64; s++) {
                    snprintf(k, sizeof(k), "t%d_c%d_step_%d_toggle", t, c, s);
                    snprintf(v, sizeof(v), "%d 100", 48 + (s % 12));
                    hx_set_param(h, k, v);
                }
        hx_set_param(h, "t0_pad_mode", "1");
        hx_set_param(h, "t0_l3_step_2_toggle", "100");
        int n = fetch(h);
        long r = ref_serialize(inst);
        HX_ASSERT(r > 32768, "the fixture needs more than one chunk");
        HX_ASSERT(n == r && !memcmp(g_got, g_ref, (size_t)r), "multi-chunk, no song: identical");
        HX_ASSERT(!strstr(g_got, "\"sgr\":"), "no song key without a song");

        hid_row_ensure(inst, 0); hid_row_ensure(inst, 1);   /* as a placement does */
        inst->song.rg_n[1] = 2;   /* internal: fixture — a song poked in directly, the serializer is what is tested */
        inst->song.rg[1][0] = (song_rg_t){ .row = 0, .id = 1 };   /* internal: fixture — a song poked in directly, the serializer is what is tested */
        inst->song.rg[1][1] = (song_rg_t){ .off = 4, .row = 1, .id = 2 };   /* internal: fixture — a song poked in directly, the serializer is what is tested */
        inst->song.sr[0] = (song_sr_t){ .start = 0, .len = 32, .id = 1, .flags = SONG_SR_UNIQUE, .tracks = 1u << 1 };   /* internal: fixture — their song-wide regions */
        inst->song.sr[1] = (song_sr_t){ .start = 32, .len = 64, .id = 2, .flags = SONG_SR_UNIQUE, .tracks = 1u << 1 };   /* internal: fixture — their song-wide regions */
        inst->song.sr_n = 2;   /* internal: fixture — their song-wide regions */
        song_store_index(&inst->song);   /* internal: fixture — the store's region index, as the store keeps it */
        inst->state_dirty = 1;
        n = fetch(h);
        r = ref_serialize(inst);
        HX_ASSERT(strstr(g_ref, "\"sgv\":4"), "the fixture has a song");
        HX_ASSERT(n == r && !memcmp(g_got, g_ref, (size_t)r), "with a song: identical");
        OK("the blob is byte-identical with and without a song, across chunks");
        hx_destroy(h);
    }

    /* ⭐ An edit after the second pass: the two passes agree, only the
     * generation can see it. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        g_h = h; g_edit_at = 2; g_edits_left = 1; g_edit_key = "bpm"; g_edit_val = "177";
        g_save_test_hook = hook_edit;
        int n = fetch(h);
        g_save_test_hook = NULL;
        HX_ASSERT(n > 0, "a blob arrived");
        HX_ASSERT(strstr(g_got, "\"bpm\":177"), "the attempt the edit landed on was thrown away and redone");
        /* The edit landed after the request, so the flag cannot say whether the
         * blob holds it: one more save, then clean. */
        HX_ASSERT(inst->state_dirty != 0, "an edit after the request keeps it dirty");
        HX_ASSERT(fetch(h) > 0 && strstr(g_got, "\"bpm\":177"), "the next save holds it too");
        HX_ASSERT(inst->state_dirty == 0, "and that one leaves it clean");
        OK("⭐ an edit the two passes cannot see is caught by the generation and redone");
        hx_destroy(h);
    }

    /* An edit between the passes. */
    {
        hx_t *h = make();
        g_h = h; g_edit_at = 1; g_edits_left = 1; g_edit_key = "bpm"; g_edit_val = "144";
        g_save_test_hook = hook_edit;
        int n = fetch(h);
        g_save_test_hook = NULL;
        HX_ASSERT(n > 0 && strstr(g_got, "\"bpm\":144"), "the blob holds the edit");
        OK("an edit between the two passes is redone");
        hx_destroy(h);
    }

    /* ⭐ A mutation with NO generation bump: only the passes disagreeing can
     * catch it — this is what covers render-thread writes nothing announces. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        inst->metro_vol = 90;
        g_poke_left = 1;
        g_save_test_hook = hook_poke;
        int n = fetch(h);
        g_save_test_hook = NULL;
        long r = ref_serialize(inst);
        HX_ASSERT(strstr(g_ref, "\"metro_vol\":91"), "the fixture changed");
        HX_ASSERT(n == r && !memcmp(g_got, g_ref, (size_t)r), "the torn attempt was discarded");
        OK("⭐ an unannounced mutation is caught by the two passes disagreeing");
        hx_destroy(h);
    }

    /* ⭐ The blob kept is pass 2's, so a value only pass 2 saw is the tear. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        inst->metro_vol = 90;
        g_flip_left = 1;
        g_save_test_hook = hook_flip;
        int n = fetch(h);
        g_save_test_hook = NULL;
        long r = ref_serialize(inst);
        HX_ASSERT(strstr(g_ref, "\"metro_vol\":90"), "fixture: the value was put back");
        HX_ASSERT(n == r && !memcmp(g_got, g_ref, (size_t)r), "the pass that disagreed was not kept");
        OK("⭐ a value only the second pass saw is discarded");
        hx_destroy(h);
    }

    /* ⭐ The SPI thread spins on pa_lock, so the worker must never need it. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_ASSERT(chunk0(h, part, sizeof(part)) > 0, "requested");
        pa_lock(inst);
        pthread_t th;
        HX_ASSERT(pthread_create(&th, NULL, worker_thread, inst) == 0, "thread");
        int done = 0;
        for (int i = 0; i < 2000 && !done; i++) {
            done = __atomic_load_n(&inst->save_phase, __ATOMIC_ACQUIRE) == SAVE_READY;
            if (!done) usleep(1000);
        }
        HX_ASSERT(done, "the worker finished while the automation lock was held");
        pa_unlock(inst);
        pthread_join(th, NULL);
        OK("⭐ the worker never takes the automation lock");
        hx_destroy(h);
    }

    /* A render block straddling the boundary between the passes. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        g_render_left = 1; g_hook_calls = 0;
        g_save_test_hook = hook_render;
        int n = fetch(h);
        g_save_test_hook = NULL;
        HX_ASSERT(n > 0, "a blob arrived");
        HX_ASSERT(g_hook_calls >= 3, "the attempt with a render in progress was not accepted");
        HX_ASSERT((inst->save_render_seq & 1u) == 0, "fixture: the render ended");
        OK("a render block in progress between the passes voids the attempt");
        hx_destroy(h);
    }

    /* ⭐ Every mutation source moves the generation. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        uint32_t g;

        g = gen_of(inst); hx_set_param(h, "bpm", "130");
        HX_ASSERT(gen_of(inst) != g && !(gen_of(inst) & 1u), "set_param");

        g = gen_of(inst); { uint8_t m[3] = {0x90, 60, 100}; hx_send_midi(h, m, 3, MOVE_MIDI_SOURCE_INTERNAL); }
        HX_ASSERT(gen_of(inst) != g && !(gen_of(inst) & 1u), "on_midi");

        g = gen_of(inst); { uint8_t m[3] = {0x90, 61, 90}; move_plugin_slot_midi_v1(inst, 0, m, 3); }
        HX_ASSERT(gen_of(inst) != g && !(gen_of(inst) & 1u), "a slot's MIDI FX hand-off");

        /* A render that marks the project dirty, while a save is in flight. */
        inst->state_dirty = 1;
        HX_ASSERT(chunk0(h, part, sizeof(part)) > 0 && !strcmp(part, SEQ8_STATE_PENDING), "in flight");
        g = gen_of(inst);
        g_save_test_render_dirty = 1;
        hx_render(h, 1);
        g_save_test_render_dirty = 0;
        HX_ASSERT(gen_of(inst) != g, "a render that set state_dirty");
        HX_ASSERT(inst->state_dirty == 1, "the dirty flag reads 1 again after the block");
        g = gen_of(inst);
        hx_render(h, 1);
        HX_ASSERT(gen_of(inst) == g, "CONTROL: a render that edits nothing leaves it alone");
        HX_ASSERT(inst->state_dirty == 1, "and the flag is back to exactly 1");
        save_worker_poll(inst);

        /* The automation store's own writers, which the audio thread drives. */
        { uint32_t s = pa_read_seq(inst); pa_write_begin(inst); pa_write_end(inst);
          HX_ASSERT(pa_read_seq(inst) != s, "the automation seqlock"); }
        OK("⭐ set_param, on_midi, the slot hand-off, a dirtying render and automation all register");
        hx_destroy(h);
    }

    /* ⭐ Edits that never stop still end in a save. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        g_h = h; g_edit_at = 1; g_edits_left = 1000; g_edit_key = "bpm"; g_edit_val = "150";
        g_save_test_hook = hook_edit;
        HX_ASSERT(chunk0(h, part, sizeof(part)) > 0 && !strcmp(part, SEQ8_STATE_PENDING), "pending");
        save_worker_poll(inst);
        g_save_test_hook = NULL;
        HX_ASSERT(inst->save_phase == SAVE_GAVE_UP, "the worker gave up after its bounded attempts");
        HX_ASSERT(g_edits_left >= 1000 - SAVE_MAX_ATTEMPTS, "and it was bounded");
        g_save_test_inline = 0;
        int n = fetch(h);
        long r = ref_serialize(inst);
        HX_ASSERT(g_save_test_inline == 1, "the fallback serialized inline, once");
        HX_ASSERT(n == r && !memcmp(g_got, g_ref, (size_t)r), "and delivered the whole project");
        HX_ASSERT(inst->state_dirty == 0, "clean");
        OK("⭐ starvation falls back to the inline serializer: a late frame, never a lost save");
        hx_destroy(h);
    }

    /* ⭐ A finished blob of project A is never served once B is loaded. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_ASSERT(chunk0(h, part, sizeof(part)) > 0, "requested");
        save_worker_poll(inst);
        HX_ASSERT(inst->save_phase == SAVE_READY, "A's blob is ready");
        hx_set_param(h, "state_path", "/tmp/dbx-offthread-other.json");
        hx_set_param(h, "bpm", "99");
        int n = chunk0(h, part, sizeof(part));
        HX_ASSERT(n > 0 && !strcmp(part, SEQ8_STATE_PENDING), "A's blob was dropped: the save starts over");
        save_worker_poll(inst);
        n = fetch(h);
        HX_ASSERT(n > 0 && strstr(g_got, "\"bpm\":99"), "what is served is the current project");
        OK("⭐ a blob finished before a project switch is never served after it");
        hx_destroy(h);
    }

    /* The project changes DURING the pass. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        uint32_t ep = inst->save_epoch;
        g_h = h; g_edits_left = 1;
        g_save_test_hook = hook_switch;
        HX_ASSERT(chunk0(h, part, sizeof(part)) > 0, "requested");
        save_worker_poll(inst);
        g_save_test_hook = NULL;
        HX_ASSERT(inst->save_epoch != ep, "fixture: the project changed");
        if (inst->save_phase == SAVE_READY)
            HX_ASSERT(inst->save_ready_epoch == inst->save_epoch, "a published blob is the NEW project's");
        OK("a switch during a pass never publishes the old project's blob");
        hx_destroy(h);
    }

    /* ⭐ The caller names the project it will write to. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        snprintf(inst->state_uuid, sizeof(inst->state_uuid), "%s", "uuid-a");
        int n = hx_get_param(h, "state_chunk_0@uuid-b", part, sizeof(part));
        HX_ASSERT(n == 0, "asked for another project: nothing");
        HX_ASSERT(inst->save_phase == SAVE_IDLE, "and no work was started");
        HX_ASSERT(inst->state_dirty == 1, "still dirty");
        n = hx_get_param(h, "state_chunk_0@uuid-a", part, sizeof(part));
        HX_ASSERT(n > 0 && !strcmp(part, SEQ8_STATE_PENDING), "the right project is served");
        save_worker_poll(inst);
        n = hx_get_param(h, "state_chunk_0@uuid-b", part, sizeof(part));
        HX_ASSERT(n == 0, "a READY blob is not handed to a caller naming another project");
        HX_ASSERT(inst->save_phase == SAVE_READY, "and it stays for the right one");
        n = hx_get_param(h, "state_chunk_0@uuid-a", part, sizeof(part));
        HX_ASSERT(n > 0 && part[0] == '{', "the right caller gets it");
        OK("⭐ chunk 0 refuses a caller that would write to a different project's file");
        hx_destroy(h);
    }

    /* Too big: refused, sticky, says so once. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        /* Past the 4 MB limit takes the hidden rows too. */
        own_all_rows(inst);
        for (int t = 0; t < NUM_TRACKS; t++)
            for (int c = 0; c < CLIP_SLOTS; c++) {
                if (c == NUM_CLIPS) continue;
                clip_t *cl = &inst->tracks[t].clips[c];
                cl->note_count = MAX_NOTES_PER_CLIP;
                for (int i = 0; i < MAX_NOTES_PER_CLIP; i++) {
                    cl->notes[i].tick = 4000000000u; cl->notes[i].pitch = 60;
                    cl->notes[i].vel = 100; cl->notes[i].gate = 1000; cl->notes[i].active = 1;
                }
            }
        inst->state_dirty = 1;
        int n = fetch(h);
        HX_ASSERT(n == 0, "refused");
        HX_ASSERT(inst->save_refused == 1 && inst->state_dirty == 1, "refused, sticky, still dirty");
        HX_ASSERT(inst->state_snap_len == 0, "no snapshot on offer");
        for (int t = 0; t < NUM_TRACKS; t++)
            for (int c = 0; c < CLIP_SLOTS; c++) inst->tracks[t].clips[c].note_count = 0;
        memset(inst->song.rg_n, 0, sizeof inst->song.rg_n);   /* internal: undo the own_all_rows fixture so the project fits again */
        hx_set_param(h, "bpm", "128");
        n = fetch(h);
        HX_ASSERT(n > 0 && inst->save_refused == 0, "a project that fits again saves and clears it");
        OK("the too-big refusal survives the move off-thread");
        hx_destroy(h);
    }

    /* Over the load index's key limit: the worker refuses it too. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        char why[8];
        save_key_limit = 50;
        inst->state_dirty = 1;
        HX_ASSERT(fetch(h) == 0, "the worker served a file the loader could not index");
        HX_ASSERT(inst->save_refused == 1 && inst->state_dirty == 1, "refused and still dirty");
        hx_get_param(h, "save_why", why, sizeof why);
        HX_ASSERT(!strcmp(why, "1"), "the reason says keys");
        save_key_limit = JIDX_MAX_KEYS;
        hx_set_param(h, "bpm", "129");
        HX_ASSERT(fetch(h) > 0 && inst->save_refused == 0, "it saves again once it fits");
        hx_get_param(h, "save_why", why, sizeof why);
        HX_ASSERT(!strcmp(why, "0"), "the reason cleared");
        OK("the key limit holds on the off-thread save");
        hx_destroy(h);
    }

    /* Deliberate refusals, with a finished blob waiting. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        chunk0(h, part, sizeof(part));
        save_worker_poll(inst);
        inst->awaiting_select = 1;
        HX_ASSERT(chunk0(h, part, sizeof(part)) == 0, "awaiting_select refuses a READY blob");
        inst->awaiting_select = 0;
        chunk0(h, part, sizeof(part));
        save_worker_poll(inst);
        inst->state_version_mismatch = 1;
        HX_ASSERT(chunk0(h, part, sizeof(part)) == 0, "a version mismatch refuses a READY blob");
        inst->state_version_mismatch = 0;
        HX_ASSERT(inst->save_refused == 0, "neither claims the project is too big");
        OK("awaiting-select and version-mismatch refuse a blob that was already prepared");
        hx_destroy(h);
    }

    /* ⭐ state_dirty: an edit during the fetch stays dirty; a fetch that does
     * not finish stays dirty. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        char k[64], v[32];
        for (int t = 1; t < NUM_TRACKS; t++)
            for (int c = 0; c < NUM_CLIPS; c++)
                for (int s = 0; s < 64; s++) {
                    snprintf(k, sizeof(k), "t%d_c%d_step_%d_toggle", t, c, s);
                    snprintf(v, sizeof(v), "%d 100", 48 + (s % 12));
                    hx_set_param(h, k, v);
                }
        chunk0(h, part, sizeof(part));
        save_worker_poll(inst);
        int n = chunk0(h, part, sizeof(part));
        HX_ASSERT(n == 32768 && inst->state_snap_len > 32768, "a multi-chunk snapshot");
        HX_ASSERT(inst->state_dirty != 0, "not clean after chunk 0");
        hx_set_param(h, "bpm", "171");          /* mid-fetch */
        for (int i = 1; i < 40; i++) {
            snprintf(k, sizeof(k), "state_chunk_%d", i);
            if (hx_get_param(h, k, part, sizeof(part)) <= 0) break;
        }
        HX_ASSERT(inst->state_dirty == 1, "⭐ the edit made during the fetch is still dirty");
        n = fetch(h);
        HX_ASSERT(n > 0 && strstr(g_got, "\"bpm\":171"), "and rides the next save");
        HX_ASSERT(inst->state_dirty == 0, "which leaves it clean");
        OK("⭐ an edit landing mid-fetch keeps the project dirty and reaches the next save");
        hx_destroy(h);
    }

    /* A param that edits nothing, landing during a save, must not keep the
     * project dirty: that would be a file write on every poll for as long as
     * such params flow. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        chunk0(h, part, sizeof(part));
        hx_set_param(h, "debug_nop", "1");       /* while the request is pending */
        save_worker_poll(inst);
        hx_set_param(h, "debug_nop", "1");       /* after the blob is ready */
        int n = fetch(h);
        HX_ASSERT(n > 0, "the blob arrived");
        HX_ASSERT(inst->state_dirty == 0, "a param that edits nothing does not keep it dirty");
        char v[8];
        hx_get_param(h, "state_dirty", v, sizeof(v));
        HX_ASSERT(!strcmp(v, "0"), "and it reads clean");

        hx_set_param(h, "bpm", "126");
        chunk0(h, part, sizeof(part));
        hx_get_param(h, "state_dirty", v, sizeof(v));
        HX_ASSERT(!strcmp(v, "1"), "CONTROL: a parked flag still READS as dirty");
        hx_set_param(h, "bpm", "127");           /* a real edit, while pending */
        save_worker_poll(inst);
        n = fetch(h);
        HX_ASSERT(n > 0, "a blob arrived");
        if (!strstr(g_got, "\"bpm\":127"))
            HX_ASSERT(inst->state_dirty != 0, "a real edit the blob misses stays dirty");
        OK("a param that edits nothing leaves the project clean; a real edit does not");
        hx_destroy(h);
    }

    /* A snapshot that is abandoned leaves the flag exactly as it found it. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        chunk0(h, part, sizeof(part));
        save_worker_poll(inst);
        inst->awaiting_select = 1;
        chunk0(h, part, sizeof(part));
        HX_ASSERT(inst->state_dirty == 1, "a refusal un-parks the flag");
        inst->awaiting_select = 0;
        OK("an abandoned snapshot leaves plain dirty behind");
        hx_destroy(h);
    }

    /* The synchronous save while a request is pending. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        char path[128];
        snprintf(path, sizeof(path), "/tmp/dbx-offthread-%d.json", (int)getpid());
        hx_set_param(h, "state_path", path);
        hx_set_param(h, "bpm", "133");
        chunk0(h, part, sizeof(part));
        hx_set_param(h, "save", "1");
        FILE *f = fopen(path, "r");
        HX_ASSERT(f, "the synchronous save wrote its file with a request pending");
        size_t got = fread(g_got, 1, sizeof(g_got) - 1, f);
        fclose(f);
        g_got[got] = '\0';
        remove(path);
        HX_ASSERT(strstr(g_got, "\"bpm\":133") && g_got[got - 1] == '}', "complete");
        save_worker_poll(inst);
        OK("the synchronous save still works with a request pending");
        hx_destroy(h);
    }

    /* ⭐ A count torn by a racing write cannot run the serializer off an array:
     * a wild value must read exactly as the array's full length does. */
    {
        hx_t *h = make();
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        static char torn[1u << 20], full[1u << 20];
#define SAME_AS_FULL(what, set_torn, set_full) do { \
            set_torn; long a_ = worker_bytes(inst, torn, sizeof(torn)); \
            set_full; long b_ = worker_bytes(inst, full, sizeof(full)); \
            HX_ASSERT(a_ == b_ && !memcmp(torn, full, (size_t)b_), what); \
        } while (0)

        clip_t *cl = &inst->tracks[3].clips[2];
        for (int i = 0; i < MAX_NOTES_PER_CLIP; i++) {
            cl->notes[i].tick = (uint32_t)i; cl->notes[i].pitch = 60;
            cl->notes[i].vel = 100; cl->notes[i].gate = 10; cl->notes[i].active = 1;
        }
        SAME_AS_FULL("a clip's note_count", cl->note_count = 0xFFFF, cl->note_count = MAX_NOTES_PER_CLIP);
        cl->note_count = 0;

        hx_set_param(h, "t0_pad_mode", "1");
        hx_set_param(h, "t0_l3_step_2_toggle", "100");
        clip_t *dc = &inst->tracks[0].drum_clips[0]->lane_p[3]->clip;
        for (int i = 0; i < MAX_NOTES_PER_CLIP; i++) {
            dc->notes[i].tick = (uint32_t)i; dc->notes[i].pitch = 60;
            dc->notes[i].vel = 100; dc->notes[i].gate = 10; dc->notes[i].active = 1;
        }
        SAME_AS_FULL("a drum lane's note_count", dc->note_count = 0xFFFF, dc->note_count = MAX_NOTES_PER_CLIP);
        dc->note_count = 0;

        at_auto_t *at = at_w(inst, &inst->tracks[1], 0);
        at->pitch[0] = 60;
        SAME_AS_FULL("an aftertouch lane's count", at->count[0] = 0xFFFF, at->count[0] = AT_MAX_POINTS);
        at->count[0] = 0; at->pitch[0] = AT_LANE_FREE;

        hx_set_param(h, "t2_pa_set", "0 0:fx1:p1 0 100");
        pa_entry_t *pe = NULL;
        for (int i = 0; i < PA_MAX_ENTRIES && !pe; i++)
            if (pa_entry_live(&inst->pa_entries[i])) pe = &inst->pa_entries[i];
        HX_ASSERT(pe, "fixture: an automation lane");
        uint16_t pc = pe->count;
        SAME_AS_FULL("an automation lane's count", pe->count = 0xFFFF, pe->count = PA_ENTRY_POINTS);
        pe->count = pc;
        {
            uint16_t tg = pe->target;
            pe->target = 0xFFFF;
            long n = worker_bytes(inst, torn, sizeof(torn));
            HX_ASSERT(n > 0 && torn[n - 1] == '}', "a wild automation target is skipped");
            pe->target = tg;
        }

        /* Two rows owned, a note in a row nobody owns, and a byte past the
         * region array that reads as that row: a wild count must not reach it. */
        own_all_rows(inst);
        for (int t = 0; t < NUM_TRACKS; t++) inst->song.rg_n[t] = 2;   /* internal: fixture — region counts set by hand for the torn-count check */
        memset(&inst->song.rg[7][2], 0, sizeof(song_rg_t) * (SONG_ROWS - 2));   /* internal: fixture — region counts set by hand for the torn-count check */
        inst->song.rg_n[7] = SONG_ROWS;          /* internal: "full", the most the reader may take — set by hand for the torn-count check */
        inst->tracks[0].clips[CLIP_HID0 + 5].note_count = 1;
        inst->tracks[0].clips[CLIP_HID0 + 5].notes[0] = (note_t){ .tick = 0, .gate = 6, .pitch = 60, .vel = 100, .active = 1 };
        SAME_AS_FULL("a track's region count", inst->song.rg_n[7] = 255, inst->song.rg_n[7] = SONG_ROWS);   /* internal: a torn region count, the race the check stands in for */
        HX_ASSERT(strstr(full, "\"sgr\"") != NULL, "fixture: the song serialized (the region counts alone hold it)");
        inst->tracks[0].clips[CLIP_HID0 + 5].note_count = 0;
        memset(inst->song.rg_n, 0, sizeof inst->song.rg_n);   /* internal: fixture undone */

        inst->aud.active = 1; inst->aud.track = 4; inst->aud.clip = 1;
        memset(inst->aud.lanes, 0x11, sizeof(inst->aud.lanes));
        SAME_AS_FULL("the preview lane count", inst->aud.n = 255, inst->aud.n = AUD_MAX_LANES);
        inst->aud.active = 0; inst->aud.n = 0;

        inst->groove.kind = GROOVE_TABLE; inst->groove.base = 24;
        memset(inst->groove.name, 'a', sizeof(inst->groove.name));
        SAME_AS_FULL("the groove slot count", inst->groove.n_slots = 255, inst->groove.n_slots = GROOVE_MAX_SLOTS);
        OK("⭐ every count the serializer loops on is bounded against a torn value");
        hx_destroy(h);
    }

    g_save_test_async = 0;

    /* ⭐ Teardown with the real thread, mid-request. */
    {
        g_lane_test_feeder = 1;
        for (int round = 0; round < 40; round++) {
            hx_t *h = hx_create(NULL);
            seq8_instance_t *inst = (seq8_instance_t *)h->inst;
            HX_ASSERT(inst->lane_feeder_started, "fixture: the real feeder runs");
            hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
            HX_ASSERT(chunk0(h, part, sizeof(part)) > 0 && !strcmp(part, SEQ8_STATE_PENDING),
                      "the real worker is used");
            if (round & 1) usleep(1000);
            hx_destroy(h);
        }
        g_lane_test_feeder = 0;
        HX_ASSERT(g_save_test_freed_live == 0, "the worker was stopped before anything it reads was freed");
        OK("⭐ destroying the instance with a save in flight joins the worker cleanly");
    }

    /* The real thread delivers. */
    {
        g_lane_test_feeder = 1;
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "bpm", "141");
        int n = 0;
        for (int i = 0; i < 2000; i++) {
            n = chunk0(h, part, sizeof(part));
            if (n <= 0 || strcmp(part, SEQ8_STATE_PENDING)) break;
            usleep(1000);
        }
        HX_ASSERT(n > 0 && part[0] == '{', "the feeder thread produced the blob");
        HX_ASSERT(strstr(part, "\"bpm\":141"), "with the state in it");
        (void)inst;
        hx_destroy(h);
        g_lane_test_feeder = 0;
        OK("the real feeder thread serves a save");
    }

    printf("PASS: test_state_save_offthread (%d checks)\n", ok_count);
    return 0;
}
