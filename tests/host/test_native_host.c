/*
 * Native mode's own decisions (src/host/native_host.h) and Move's volume curve
 * in both directions (src/host/master_volume_curve.h).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "master_volume_curve.h"
#include "native_host.h"

static int fails = 0;
#define OK(c, what) do { if (c) printf("  ok   %s\n", what); else { printf("  FAIL %s\n", what); fails++; } } while (0)

#define IN_BYTES 248

static void put(uint8_t *in, int slot, uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    uint8_t *p = in + slot * 8;
    p[0] = a; p[1] = b; p[2] = c; p[3] = d;
    p[4] = 0x11; p[5] = 0x22; p[6] = 0x33; p[7] = 0x44;   /* the timestamp is never read */
}
static void put_report(uint8_t *in, int slot, uint8_t flags, uint8_t value)
{
    put(in, slot,     0x04, 0xF0, 0x00, 0x21);
    put(in, slot + 1, 0x04, 0x1D, 0x01, 0x01);
    put(in, slot + 2, 0x04, 0x3A, flags, value);
    put(in, slot + 3, 0x06, 0x00, 0xF7, 0x00);
}
static int feed_report(native_power_t *s, uint8_t flags, uint8_t value)
{
    uint8_t in[IN_BYTES]; memset(in, 0, sizeof in);
    put_report(in, 0, flags, value);
    return native_power_feed(s, in, sizeof in);
}

static void power(void)
{
    uint8_t in[IN_BYTES];
    native_power_t s;

    memset(&s, 0, sizeof s);
    memset(in, 0, sizeof in);
    OK(native_power_feed(&s, in, sizeof in) == 0, "an empty frame is no report");

    OK(feed_report(&s, 0x20, 0x64) == NATIVE_POWER_REPORT, "a charger report is a report, not a press");
    OK(s.flags == 0x20 && s.value == 0x64, "its flags and percentage are kept");
    OK(feed_report(&s, 0x28, 0x64) == (NATIVE_POWER_REPORT | NATIVE_POWER_PRESS), "the button bit going up is a press");
    OK(feed_report(&s, 0x28, 0x63) == NATIVE_POWER_REPORT, "a battery report during the hold is not a second press");
    OK(feed_report(&s, 0x20, 0x63) == NATIVE_POWER_REPORT, "the button bit going down is not a press");
    OK(feed_report(&s, 0x08, 0x63) == (NATIVE_POWER_REPORT | NATIVE_POWER_PRESS), "the next one is");

    /* Two reports in one frame: down and up again must not hide the press. */
    memset(&s, 0, sizeof s); memset(in, 0, sizeof in);
    put_report(in, 0, 0x08, 50); put_report(in, 4, 0x00, 50);
    OK(native_power_feed(&s, in, sizeof in) == (NATIVE_POWER_REPORT | NATIVE_POWER_PRESS) && s.flags == 0,
       "a tap that starts and ends in one frame is a press");

    /* In the last four slots, and with gaps and other cables between. */
    memset(&s, 0, sizeof s); memset(in, 0, sizeof in);
    put_report(in, 27, 0x08, 50);
    OK(native_power_feed(&s, in, sizeof in) & NATIVE_POWER_PRESS, "a report in the last slots is read");
    memset(&s, 0, sizeof s); memset(in, 0, sizeof in);
    put(in, 1, 0x04, 0xF0, 0x00, 0x21);
    put(in, 2, 0x29, 0x90, 60, 100);
    put(in, 4, 0x04, 0x1D, 0x01, 0x01);
    put(in, 5, 0x01, 0x00, 0x00, 0x00);
    put(in, 6, 0x04, 0x3A, 0x08, 50);
    put(in, 9, 0x06, 0x00, 0xF7, 0x00);
    OK(native_power_feed(&s, in, sizeof in) & NATIVE_POWER_PRESS, "gaps, USB notes and the heartbeat do not break it up");

    /* Split across two frames. */
    memset(&s, 0, sizeof s); memset(in, 0, sizeof in);
    put(in, 29, 0x04, 0xF0, 0x00, 0x21); put(in, 30, 0x04, 0x1D, 0x01, 0x01);
    OK(native_power_feed(&s, in, sizeof in) == 0, "half a report is none");
    memset(in, 0, sizeof in);
    put(in, 0, 0x04, 0x3A, 0x08, 50); put(in, 1, 0x06, 0x00, 0xF7, 0x00);
    OK(native_power_feed(&s, in, sizeof in) & NATIVE_POWER_PRESS, "the other half in the next frame completes it");

    /* Not ours. */
    memset(&s, 0, sizeof s); memset(in, 0, sizeof in);
    put_report(in, 0, 0x08, 50); in[2 * 8 + 1] = 0x39;
    OK(native_power_feed(&s, in, sizeof in) == 0, "another command byte is not a power report");
    memset(in, 0, sizeof in);
    put_report(in, 0, 0x08, 50);
    for (int i = 0; i < 4; i++) in[i * 8] |= 0x20;
    OK(native_power_feed(&s, in, sizeof in) == 0, "the same bytes from a USB device are not a power report");
    memset(in, 0, sizeof in);
    put(in, 0, 0x04, 0xF0, 0x00, 0x21);
    put(in, 1, 0x0B, 0xB0, 0x31, 0x7F);
    put(in, 2, 0x04, 0x1D, 0x01, 0x01); put(in, 3, 0x04, 0x3A, 0x08, 50); put(in, 4, 0x06, 0x00, 0xF7, 0x00);
    OK(native_power_feed(&s, in, sizeof in) == 0, "a message broken by a key press is dropped");
    OK(feed_report(&s, 0x08, 50) & NATIVE_POWER_PRESS, "and the next whole one is read");
    memset(&s, 0, sizeof s); memset(in, 0, sizeof in);
    put(in, 0, 0x04, 0xF0, 0x00, 0x21); put_report(in, 1, 0x08, 50);
    OK(native_power_feed(&s, in, sizeof in) & NATIVE_POWER_PRESS, "a cut-off start followed by a whole report is read");
}

static void ack(void)
{
    native_ack_t a; memset(&a, 0, sizeof a);
    OK(!native_ack_due(&a, 0, 0, 1000), "nothing reported, nothing answered");
    OK(native_ack_due(&a, NATIVE_POWER_REPORT, 0x20, 1000), "every report is answered");
    OK(!native_ack_due(&a, 0, 0x20, 5000), "...once, when the button is up");
    OK(native_ack_due(&a, NATIVE_POWER_REPORT, 0x28, 6000), "a press is answered in the same frame");
    OK(!native_ack_due(&a, 0, 0x28, 6249), "not again before the retry time");
    OK(native_ack_due(&a, 0, 0x28, 6250), "again while the hardware still shows it down");
    int n = 1;
    for (uint64_t t = 6251; t < 6251 + 60000; t += 3) n += native_ack_due(&a, 0, 0x28, t);
    OK(n == NATIVE_ACK_RETRY_MAX, "the retries stop");
    OK(native_ack_due(&a, NATIVE_POWER_REPORT, 0x28, 90000), "a new report starts over");
    OK(native_ack_due(&a, 0, 0x28, 90250), "...retries included");
    OK(native_power_ack[0] == 0x04 && native_power_ack[8] == 0x07 && native_power_ack[9] == 0x39 &&
       native_power_ack[10] == 0x02 && native_power_ack[11] == 0xF7, "the answer is ..39 02 F7");
}

static void volume(void)
{
    static const struct { float pos, db; } knots[] = {
        { 0.25f, -33.2f }, { 0.50f, -19.9f }, { 0.75f, -10.4f }, { 1.0f, 0.0f } };
    int good = 1;
    for (int i = 0; i < 4; i++)
        good &= fabsf(20.0f * log10f(master_volume_amp_from_pos(knots[i].pos)) - knots[i].db) < 0.01f;
    OK(good, "the curve goes through the measured points");
    OK(master_volume_amp_from_pos(0.0f) == 0.0f && master_volume_amp_from_pos(-1.0f) == 0.0f, "the bottom is silence");
    OK(master_volume_amp_from_pos(2.0f) == 1.0f, "the top is unity");
    OK(master_volume_amp_from_pos(NAN) == 0.0f && master_volume_pos_from_amp(NAN) == 0.0f, "NaN is silence, not a crash or full volume");

    float worst = 0.0f, prev = -1.0f; int rising = 1;
    for (int i = 1; i <= 1000; i++) {
        float pos = (float)i / 1000.0f, amp = master_volume_amp_from_pos(pos);
        rising &= amp > prev; prev = amp;
        float e = fabsf(master_volume_pos_from_amp(amp) - pos);
        if (e > worst) worst = e;
    }
    OK(rising, "it never falls on the way up");
    OK(worst < 0.0005f, "position to amplitude and back is the same position");
    OK(master_volume_pos_from_amp(0.0f) == 0.0f && master_volume_pos_from_amp(0.0001f) == 0.0f &&
       master_volume_pos_from_amp(1.0f) == 1.0f && master_volume_pos_from_amp(4.0f) == 1.0f, "the ends clamp");

    OK(native_detent(1) == 1 && native_detent(63) == 63 && native_detent(127) == -1 && native_detent(65) == -63,
       "clockwise is up, counter-clockwise is down");
    OK(native_detent(0) == 0 && native_detent(64) == 0 && native_detent(200) == 0, "a value that is no turn does nothing");

    float pos = 0.5f;
    for (int i = 0; i < 100; i++) pos = native_volume_turn(pos, 1);
    OK(pos == 1.0f, "it stops at the top");
    for (int i = 0; i < 200; i++) pos = native_volume_turn(pos, -1);
    OK(pos == 0.0f, "and at the bottom");
    OK(master_volume_amp_from_pos(native_volume_turn(0.0f, 1)) > 0.0f, "one detent up from silence is not silence");

    native_volume_save_t sv; memset(&sv, 0, sizeof sv);
    int writes = 0;
    for (uint64_t t = 10000; t < 11000; t += 3) writes += native_volume_save_due(&sv, 1, t);
    OK(writes >= 3 && writes <= 5, "a one-second spin is a handful of writes");
    writes = 0;
    for (uint64_t t = 11000; t < 12000; t += 3) writes += native_volume_save_due(&sv, 0, t);
    OK(writes == 1, "and exactly one after it stops");
}

int main(void)
{
    power();
    ack();
    volume();
    printf("%s: test_native_host\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
