/* tests/test_flatten_fuzz_fx.c — the Flatten fuzz with echoes and arpeggios
 * (FLFX=3): regions whose MIDI DELAY and SEQ ARP differ, written in by the
 * recorder (seq8_record.c: the real engine plays the span). Seeds 1..150. */
#define FLATTEN_FX 3
#include "test_flatten_fuzz.c"
