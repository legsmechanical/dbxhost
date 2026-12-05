/* tests/test_state_save_stress.c — the save worker against a thread that never
 * stops editing.
 *
 * This thread plays the SPI thread: notes, drum lanes (first writes allocate
 * them), clears, song edits, undo, automation and render blocks, while the REAL
 * feeder thread serializes the same memory. After every step it records the hash
 * of what the INLINE serializer says the state is.
 *
 * The property: every blob accepted as finished hashes to one of those recorded
 * states. A torn blob — half of one state, half of another — matches none.
 *
 * DBX_SAVE_STRESS_MS sets the run length (default 1500); the sanitizer builds
 * use a longer one. */
#include "harness.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define SEEN_BITS 18
#define SEEN_SIZE (1u << SEEN_BITS)
static uint64_t g_seen[SEEN_SIZE];
static unsigned g_seen_n;

static void seen_add(uint64_t h) {
    if (!h) h = 1;
    for (uint32_t i = (uint32_t)h & (SEEN_SIZE - 1); ; i = (i + 1) & (SEEN_SIZE - 1)) {
        if (g_seen[i] == h) return;
        if (!g_seen[i]) { g_seen[i] = h; g_seen_n++; return; }
    }
}
static int seen_has(uint64_t h) {
    if (!h) h = 1;
    for (uint32_t i = (uint32_t)h & (SEEN_SIZE - 1); ; i = (i + 1) & (SEEN_SIZE - 1)) {
        if (g_seen[i] == h) return 1;
        if (!g_seen[i]) return 0;
    }
}

static char g_ref[1u << 20], g_blob[(1u << 20) + 65536];

static void record_state(seq8_instance_t *inst) {
    FILE *f = fmemopen(g_ref, sizeof(g_ref) - 1, "w");
    seq8_do_serialize(inst, f);
    long n = ftell(f);
    fclose(f);
    HX_ASSERT(n > 0 && n < (long)sizeof(g_ref) - 1, "the fixture fits");
    seen_add(save_hash(g_ref, (size_t)n));
}

static uint32_t g_rng = 0x2F6E2B1u;
static uint32_t rnd(uint32_t n) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng % n;
}

static void one_edit(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char k[64], v[64];
    int t = 2 + (int)rnd(3), c = (int)rnd(4), s = (int)rnd(64), l = (int)rnd(DRUM_LANES);
    switch (rnd(12)) {
    case 0: case 1: case 2:
        snprintf(k, sizeof(k), "t%d_c%d_step_%d_toggle", t, c, s);
        snprintf(v, sizeof(v), "%d 100", 48 + (int)rnd(24));
        hx_set_param(h, k, v);
        break;
    case 3: case 4:   /* a drum lane: the first write allocates it */
        snprintf(k, sizeof(k), "t0_l%d_step_%d_toggle", l, s);
        snprintf(v, sizeof(v), "%d", 60 + (int)rnd(60));
        hx_set_param(h, k, v);
        break;
    case 5:
        snprintf(k, sizeof(k), "t%d_c%d_clear", t, c);
        hx_set_param(h, k, "1");
        break;
    case 6:
        snprintf(v, sizeof(v), "%d", 90 + (int)rnd(60));
        hx_set_param(h, "bpm", v);
        break;
    case 7:   /* the song grows and empties */
        if (inst->song.rg_n[0] < 8) {   /* internal: the race under test — the song grows under the save worker */
            const int n = inst->song.rg_n[0];   /* internal: the race under test — the song grows under the save worker */
            song_rg_t *r = &inst->song.rg[0][n];   /* internal: the race under test — the song grows under the save worker */
            song_sr_t *w = &inst->song.sr[n];   /* internal: the race under test — its song-wide region, which holds the span */
            memset(w, 0, sizeof *w);
            w->start = (uint32_t)n * 128u; w->len = (uint32_t)(16 * (1 + rnd(8))); w->id = (uint8_t)(n + 1);
            w->flags = SONG_SR_UNIQUE; w->tracks = 1u;
            __atomic_store_n(&inst->song.sri[n + 1], (uint8_t)(n + 1), __ATOMIC_RELEASE);   /* internal: the store's region index */
            __atomic_store_n(&inst->song.sr_n, (uint8_t)(n + 1), __ATOMIC_RELEASE);   /* internal: the race under test */
            memset(r, 0, sizeof *r);
            r->row = (uint8_t)n; r->id = (uint8_t)(n + 1);
            inst->song.rgx[0][n + 1] = (uint8_t)(n + 1);   /* internal: the store's entry index */
            (void)rnd(2);                        /* (the retired loop flag's draw: kept so the sequence does not move) */
            hid_row_ensure(inst, n);             /* as a placement does */
            __atomic_store_n(&inst->song.rg_n[0], (uint8_t)(n + 1), __ATOMIC_RELEASE);   /* internal: the race under test — the song grows under the save worker */
            inst->song.gen++;   /* internal: a write around the store moves gen as the store does (song_gen_verify) */
        } else {
            song_reset(inst);
        }
        inst->state_dirty = 1;
        hx_set_param(h, "debug_nop", "1");
        break;
    case 8:
        hx_set_param(h, "undo_restore", "1");
        break;
    case 9:
        snprintf(k, sizeof(k), "t%d_pa_set", t);
        snprintf(v, sizeof(v), "%d 0:fx1:p%d %d %d", c, (int)rnd(6), (int)rnd(96), (int)rnd(16000));
        hx_set_param(h, k, v);
        break;
    case 10:
        snprintf(k, sizeof(k), "t0_l%d_clear", l);
        hx_set_param(h, k, "1");
        break;
    default:
        snprintf(k, sizeof(k), "t%d_c%d_length", t, c);
        snprintf(v, sizeof(v), "%d", 8 << rnd(4));
        hx_set_param(h, k, v);
        break;
    }
}

static long ms_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

int main(void) {
    static char part[32769];
    long run_ms = getenv("DBX_SAVE_STRESS_MS") ? atol(getenv("DBX_SAVE_STRESS_MS")) : 1500;
    unsigned accepted = 0, bad = 0, inline_before;

    g_lane_test_feeder = 1;
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_ASSERT(inst->lane_feeder_started, "the real worker thread is running");
    hx_set_param(h, "t0_pad_mode", "1");
    for (int s = 0; s < 32; s++) {
        char k[48];
        snprintf(k, sizeof(k), "t2_c0_step_%d_toggle", s);
        hx_set_param(h, k, "60 100");
    }
    record_state(inst);
    inline_before = g_save_test_inline;

    /* DBX_SAVE_STRESS_HAMMER: a positive control for ThreadSanitizer. Writes a
     * serialized field with no synchronisation for as long as a pass runs, so a
     * sanitizer that reports nothing on the normal run has shown it could have. */
    if (getenv("DBX_SAVE_STRESS_HAMMER")) {
        for (int round = 0; round < 200; round++) {
            inst->state_dirty = 1;
            hx_get_param(h, "state_chunk_0", part, sizeof(part));
            for (int i = 0; i < 20000 && save_worker_owns_buf(inst); i++) inst->metro_vol = (uint8_t)i;
        }
        hx_destroy(h);
        printf("hammer done, attempts %u\n", g_save_test_attempts);
        return 0;
    }

    long end = ms_now() + run_ms;
    unsigned step = 0;
    while (ms_now() < end) {
        step++;
        /* Bursts of edits, then a quiet spell so passes can finish. Half the
         * time the transport runs and a take records, so the render itself is
         * writing notes the worker is reading. */
        if ((step % 128) == 0) {
            int on = (step / 128) & 1;
            hx_set_param(h, "transport", on ? "play" : "stop");
            hx_set_param(h, "t2_recording", on ? "1" : "0");
            record_state(inst);
        }
        if ((step % 24) < 12) { one_edit(h); record_state(inst); }
        if ((step % 7) == 0) {
            uint8_t on[3] = {0x90, (uint8_t)(48 + rnd(24)), 100};
            hx_send_midi(h, on, 3, MOVE_MIDI_SOURCE_INTERNAL);
            record_state(inst);
        }
        hx_render(h, 1);
        record_state(inst);
        if ((step % 24) >= 12) usleep(2500);

        if (!inst->state_dirty) inst->state_dirty = 1;
        int n = hx_get_param(h, "state_chunk_0", part, sizeof(part));
        if (n <= 0 || !strcmp(part, SEQ8_STATE_PENDING)) continue;

        memcpy(g_blob, part, (size_t)n);
        int total = n;
        for (int i = 1; i < 40 && (uint32_t)total < inst->state_snap_len; i++) {
            char key[32];
            snprintf(key, sizeof(key), "state_chunk_%d", i);
            int got = hx_get_param(h, key, part, sizeof(part));
            if (got <= 0) break;
            memcpy(g_blob + total, part, (size_t)got);
            total += got;
        }
        HX_ASSERT((uint32_t)total == inst->state_snap_len, "the whole snapshot came back");
        HX_ASSERT(g_blob[0] == '{' && g_blob[total - 1] == '}', "a complete document");
        accepted++;
        if (!seen_has(save_hash(g_blob, (size_t)total))) {
            bad++;
            fprintf(stderr, "  TORN blob: %d bytes matches no state the engine was ever in\n", total);
        }
    }
    unsigned fallbacks = g_save_test_inline - inline_before;

    /* Quiet: the final save must be exactly the final state. */
    inst->state_dirty = 1;
    hx_set_param(h, "bpm", "123");
    /* A blob prepared before the last edit may be served first; the state stays
     * dirty and the next one is the final state, as it is for JS. */
    int total = 0;
    for (int i = 0; i < 4000 && inst->state_dirty; i++) {
        int n = hx_get_param(h, "state_chunk_0", part, sizeof(part));
        if (n > 0 && !strcmp(part, SEQ8_STATE_PENDING)) { usleep(500); continue; }
        if (n <= 0) continue;
        total = n;
        memcpy(g_blob, part, (size_t)n);
        for (int j = 1; j < 40 && (uint32_t)total < inst->state_snap_len; j++) {
            char key[32];
            snprintf(key, sizeof(key), "state_chunk_%d", j);
            int got = hx_get_param(h, key, part, sizeof(part));
            if (got <= 0) break;
            memcpy(g_blob + total, part, (size_t)got);
            total += got;
        }
    }
    HX_ASSERT(total > 0 && !inst->state_dirty, "a quiet project saves and ends clean");
    g_blob[total] = '\0';
    {
        FILE *f = fmemopen(g_ref, sizeof(g_ref) - 1, "w");
        seq8_do_serialize(inst, f);
        long r = ftell(f);
        fclose(f);
        HX_ASSERT(r == total && !memcmp(g_ref, g_blob, (size_t)r),
                  "the save after the edits stop is byte-identical to the state");
    }
    hx_destroy(h);
    g_lane_test_feeder = 0;

    printf("  steps %u, states %u, blobs accepted %u (%u from the worker, %u inline fallbacks), worker attempts %u, torn %u\n",
           step, g_seen_n, accepted, accepted - fallbacks, fallbacks, g_save_test_attempts, bad);
    HX_ASSERT(bad == 0, "every accepted blob is a real state");
    HX_ASSERT(accepted > fallbacks + 5, "the WORKER produced blobs, or this run proved nothing about it");
    printf("PASS: test_state_save_stress\n");
    return 0;
}
