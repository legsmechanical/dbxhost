/* Move's master volume curve, both ways (tests/host/test_native_host.c).
 *
 * position = where the bar sits on the volume screen, 0.0-1.0.
 * amplitude = the linear gain Move applies there.
 *
 * Piecewise-linear in dB through points measured from Move's Settings.json
 * globalVolume. The old closed-form sqrt model (dB = -70*(1-sqrt(pos))) missed
 * every measured point by 1-2 dB:
 *   pos 0.25 -> -33.2 dB (sqrt model: -35.0)
 *   pos 0.50 -> -19.9 dB (sqrt model: -20.5)
 *   pos 0.75 -> -10.4 dB (sqrt model:  -9.4)
 *   pos 1.00 ->   0.0 dB (sqrt model:   0.0)
 * Under Move>Schwung (rebuild_from_la) Schwung re-applies this estimate as
 * master volume, so a 1-2 dB error here is an audible level jump on toggle
 * (even on headphones). Interpolating through the measured points is exact at
 * the knots and close between.
 *
 * With Move running, the shim reads the bar off Move's volume screen and needs
 * only the first direction. In native mode there is no Move to draw one: the
 * shim turns the knob's detents into a position itself, so it also needs to
 * know what position the saved amplitude corresponds to.
 */
#ifndef MASTER_VOLUME_CURVE_H
#define MASTER_VOLUME_CURVE_H

#include <math.h>

#define MASTER_VOLUME_KNOTS 5
static const float master_volume_knot_pos[MASTER_VOLUME_KNOTS] = { 0.0f, 0.25f, 0.50f, 0.75f, 1.0f };
static const float master_volume_knot_db[MASTER_VOLUME_KNOTS]  = { -70.0f, -33.2f, -19.9f, -10.4f, 0.0f };

static inline float master_volume_amp_from_pos(float pos)
{
    if (!(pos > 0.0f)) return 0.0f;      /* NaN included */
    if (pos >= 1.0f) return 1.0f;
    float db = master_volume_knot_db[MASTER_VOLUME_KNOTS - 1];
    for (int k = 1; k < MASTER_VOLUME_KNOTS; k++) {
        if (pos <= master_volume_knot_pos[k]) {
            float span = master_volume_knot_pos[k] - master_volume_knot_pos[k - 1];
            float t = (pos - master_volume_knot_pos[k - 1]) / span;
            db = master_volume_knot_db[k - 1] +
                 t * (master_volume_knot_db[k] - master_volume_knot_db[k - 1]);
            break;
        }
    }
    return powf(10.0f, db / 20.0f);
}

static inline float master_volume_pos_from_amp(float amp)
{
    if (!(amp > 0.0f)) return 0.0f;      /* NaN included */
    if (amp >= 1.0f) return 1.0f;
    float db = 20.0f * log10f(amp);
    if (db <= master_volume_knot_db[0]) return 0.0f;
    for (int k = 1; k < MASTER_VOLUME_KNOTS; k++) {
        if (db <= master_volume_knot_db[k]) {
            float span = master_volume_knot_db[k] - master_volume_knot_db[k - 1];
            float t = (db - master_volume_knot_db[k - 1]) / span;
            return master_volume_knot_pos[k - 1] +
                   t * (master_volume_knot_pos[k] - master_volume_knot_pos[k - 1]);
        }
    }
    return 1.0f;
}

#endif /* MASTER_VOLUME_CURVE_H */
