#include "compass_math.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const double PI = 3.14159265358979323846;

void compass_calibration_default(compass_calibration_t *c)
{
    memset(c, 0, sizeof(*c));
    for (int i = 0; i < 3; ++i) c->scale[i] = 1;
}

bool compass_calibration_valid(const compass_calibration_t *c)
{
    for (int i = 0; i < 3; ++i) {
        if (!isfinite(c->bias[i]) || fabs(c->bias[i]) > 2000 ||
            !isfinite(c->scale[i]) || c->scale[i] < 0.2 || c->scale[i] > 5) return false;
    }
    return true;
}

compass_sample_result_t compass_decode(const uint8_t block[9], const uint8_t asa[3], double field[3])
{
    if (!(block[0] & 1)) return COMPASS_SAMPLE_NOT_READY;
    if (block[8] & 0x08) return COMPASS_SAMPLE_OVERFLOW;
    for (int i = 0; i < 3; ++i) {
        unsigned word = (unsigned)block[1 + 2 * i] | ((unsigned)block[2 + 2 * i] << 8);
        int raw = word >= 0x8000 ? (int)word - 65536 : (int)word;
        if (raw < -8190 || raw > 8190) return COMPASS_SAMPLE_OVERFLOW;
        field[i] = raw * 0.6 * (1.0 + asa[i] / 128.0);
    }
    return COMPASS_SAMPLE_OK;
}

void compass_apply_calibration(const double field[3], const compass_calibration_t *c, double corrected[3])
{
    for (int i = 0; i < 3; ++i) corrected[i] = (field[i] - c->bias[i]) * c->scale[i];
}

double compass_normalize(double degrees)
{
    if (!isfinite(degrees)) return NAN;
    double value = fmod(degrees, 360);
    return value < 0 ? value + 360 : value;
}

static double axis(const double field[3], int index)
{
    return (index < 0 ? -1 : 1) * field[abs(index) - 1];
}

double compass_heading(const double field[3], int forward_axis, int right_axis, double yaw_degrees)
{
    if (!forward_axis || !right_axis || abs(forward_axis) > 3 || abs(right_axis) > 3 ||
        abs(forward_axis) == abs(right_axis)) return NAN;
    double forward = axis(field, forward_axis), right = axis(field, right_axis);
    if (!isfinite(forward) || !isfinite(right) || hypot(forward, right) < 2) return NAN;
    /* The field rotates opposite to clockwise rotation of the sensor. */
    return compass_normalize(atan2(-right, forward) * 180 / PI + yaw_degrees);
}

double compass_smooth(double previous, double current, double alpha)
{
    if (!isfinite(previous)) return compass_normalize(current);
    return compass_normalize(previous + (compass_normalize(current - previous + 180) - 180) * alpha);
}

void compass_calibrator_start(compass_calibrator_t *c, int64_t now_us)
{
    memset(c, 0, sizeof(*c));
    c->started_us = now_us;
    for (int i = 0; i < 3; ++i) { c->min[i] = INFINITY; c->max[i] = -INFINITY; }
}

void compass_calibrator_add(compass_calibrator_t *c, const double field[3])
{
    for (int i = 0; i < 3; ++i) if (!isfinite(field[i]) || fabs(field[i]) > 2000) return;
    for (int i = 0; i < 3; ++i) {
        c->min[i] = fmin(c->min[i], field[i]);
        c->max[i] = fmax(c->max[i], field[i]);
    }
    ++c->samples;
}

void compass_calibrator_span(const compass_calibrator_t *c, double span[3])
{
    for (int i = 0; i < 3; ++i) span[i] = c->samples ? c->max[i] - c->min[i] : 0;
}

bool compass_calibrator_finish(const compass_calibrator_t *c, int64_t now_us, compass_calibration_t *out)
{
    if (c->samples < 300 || now_us - c->started_us < 20000000) return false;
    double span[3]; compass_calibrator_span(c, span);
    for (int i = 0; i < 3; ++i) if (span[i] < 15 || span[i] > 200) return false;
    double radius = (span[0] + span[1] + span[2]) / 6;
    compass_calibration_t candidate;
    compass_calibration_default(&candidate);
    for (int i = 0; i < 3; ++i) {
        candidate.bias[i] = (c->max[i] + c->min[i]) / 2;
        candidate.scale[i] = radius / (span[i] / 2);
    }
    candidate.valid = true;
    if (!compass_calibration_valid(&candidate)) return false;
    *out = candidate;
    return true;
}
