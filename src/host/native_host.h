/* Native mode: a session with no Move process.
 *
 * The shim is the same library in both modes. What changes is the program it
 * is preloaded into: MoveOriginal, or davebox-native-host (src/native/), which
 * opens the SPI device, keeps the transfers going and does nothing else. This
 * header holds what the two sides share and every decision native mode adds,
 * kept free of the shim so it can be tested (tests/host/test_native_host.c).
 *
 * HOW THE SHIM KNOWS. The stand-in exports NATIVE_HOST_SYMBOL and the shim
 * looks it up in the running program. Not an environment variable, not a file:
 * those can be left over from another launch, and a shim that believed it was
 * native inside Move (or the reverse) would fight Move for the screen and the
 * volume. A symbol of the running executable cannot be stale.
 */
#ifndef NATIVE_HOST_H
#define NATIVE_HOST_H

#include <stdint.h>
#include <string.h>

#define NATIVE_HOST_SYMBOL "dbx_native_driver"

/* ---- the power button ------------------------------------------------------
 *
 * The hardware reports power as F0 00 21 1D 01 01 3A <flags> <percent> 00 F7
 * on cable 0: four USB-MIDI packets, one per 8-byte MIDI_IN event. It is a
 * status report, not a key: flag 0x08 is the button, 0x20 the charger, and a
 * report comes on every change, battery level included. So a PRESS is 0x08
 * going up, never "a report arrived" (a battery report mid-hold still carries
 * the bit). Every report must be answered with ..39 02 F7: silence is what
 * makes the hardware stop reporting the button (shim_power_gate.h has the
 * measurements). Move answers it; in native mode the stand-in does. */
#define NATIVE_POWER_FLAG_BUTTON 0x08

#define NATIVE_POWER_REPORT 1   /* a complete report ended in this feed */
#define NATIVE_POWER_PRESS  2   /* ...and the button went down in it    */

typedef struct {
    uint8_t stage;              /* packets of a report matched so far */
    uint8_t pend_flags, pend_value;
    uint8_t flags, value;       /* the last complete report */
} native_power_t;

static inline int native_power_packet_matches(const uint8_t *p, int stage)
{
    if ((p[0] >> 4) != 0) return 0;
    int cin = p[0] & 0x0F;
    switch (stage) {
    case 0: return cin == 0x04 && p[1] == 0xF0 && p[2] == 0x00 && p[3] == 0x21;
    case 1: return cin == 0x04 && p[1] == 0x1D && p[2] == 0x01 && p[3] == 0x01;
    case 2: return cin == 0x04 && p[1] == 0x3A;
    case 3: return cin == 0x06 && p[1] == 0x00 && p[2] == 0xF7;
    }
    return 0;
}

/* One frame's MIDI_IN (`bytes` = whole 8-byte events). The state carries
 * between frames, so a report split across two transfers is still read.
 * Empty slots and other cables are skipped; any other cable-0 message ends a
 * partial report. */
static inline int native_power_feed(native_power_t *s, const uint8_t *midi_in, int bytes)
{
    int out = 0;
    for (int i = 0; i + 8 <= bytes; i += 8) {
        const uint8_t *p = midi_in + i;
        if ((p[0] >> 4) != 0) continue;
        if ((p[0] & 0x0F) < 0x04) continue;     /* empty, or the XMOS heartbeat */
        if (!native_power_packet_matches(p, s->stage)) {
            /* What broke the run may start the next one. */
            s->stage = native_power_packet_matches(p, 0) ? 1 : 0;
            continue;
        }
        if (s->stage == 2) { s->pend_flags = p[2]; s->pend_value = p[3]; }
        if (++s->stage < 4) continue;
        s->stage = 0;
        out |= NATIVE_POWER_REPORT;
        if ((s->pend_flags & NATIVE_POWER_FLAG_BUTTON) && !(s->flags & NATIVE_POWER_FLAG_BUTTON))
            out |= NATIVE_POWER_PRESS;
        s->flags = s->pend_flags;
        s->value = s->pend_value;
    }
    return out;
}

/* The answer, as three USB-MIDI packets for MIDI_OUT. */
#define NATIVE_POWER_ACK_BYTES 12
static const uint8_t native_power_ack[NATIVE_POWER_ACK_BYTES] = {
    0x04, 0xF0, 0x00, 0x21,  0x04, 0x1D, 0x01, 0x01,  0x07, 0x39, 0x02, 0xF7
};

/* When to answer: once per report, then again every NATIVE_ACK_RETRY_MS while
 * the hardware still shows the button down, as Move does. Bounded, so a report
 * that never clears cannot put a message in every frame of a session. */
#define NATIVE_ACK_RETRY_MS  250
#define NATIVE_ACK_RETRY_MAX 48

typedef struct {
    int owed;
    int retries;
    uint64_t last_ms;
} native_ack_t;

static inline int native_ack_due(native_ack_t *a, int fed, uint8_t flags, uint64_t now_ms)
{
    if (fed & NATIVE_POWER_REPORT) { a->owed = 1; a->retries = 0; }
    if (a->owed) {
        a->owed = 0;
        a->last_ms = now_ms;
        return 1;
    }
    if ((flags & NATIVE_POWER_FLAG_BUTTON) && a->retries < NATIVE_ACK_RETRY_MAX &&
        now_ms - a->last_ms >= NATIVE_ACK_RETRY_MS) {
        a->retries++;
        a->last_ms = now_ms;
        return 1;
    }
    return 0;
}

/* ---- the volume knob -------------------------------------------------------
 *
 * CC 79 is relative: 1-63 clockwise, 65-127 counter-clockwise (two's
 * complement). One detent moves the bar this far. Move's own step has not been
 * measured; a hundredth is a full sweep in a hundred detents. */
#define NATIVE_VOLUME_STEP 0.01f

static inline int native_detent(uint8_t cc_value)
{
    if (cc_value == 0 || cc_value == 64 || cc_value > 127) return 0;
    return cc_value < 64 ? cc_value : (int)cc_value - 128;
}

static inline float native_volume_turn(float pos, int detents)
{
    pos += (float)detents * NATIVE_VOLUME_STEP;
    if (!(pos > 0.0f)) return 0.0f;
    if (pos > 1.0f) return 1.0f;
    return pos;
}

/* Saving it: a pwrite per detent would put a file write in most frames of a
 * spin. At most one per NATIVE_VOLUME_SAVE_MS while it moves, and one after it
 * stops so the value on disk is always the last one. */
#define NATIVE_VOLUME_SAVE_MS 250

typedef struct {
    int dirty;
    uint64_t last_ms;
} native_volume_save_t;

static inline int native_volume_save_due(native_volume_save_t *s, int moved, uint64_t now_ms)
{
    if (moved) s->dirty = 1;
    if (!s->dirty || now_ms - s->last_ms < NATIVE_VOLUME_SAVE_MS) return 0;
    s->dirty = 0;
    s->last_ms = now_ms;
    return 1;
}

#endif /* NATIVE_HOST_H */
