#pragma once

#include <stdbool.h>
#include <stdint.h>

/* All field vectors use sensor axes and microtesla. No tilt compensation. */
typedef struct {
    double bias[3], scale[3];
    bool valid;
} compass_calibration_t;

typedef struct {
    double min[3], max[3];
    uint32_t samples;
    int64_t started_us;
} compass_calibrator_t;

typedef enum { COMPASS_SAMPLE_NOT_READY, COMPASS_SAMPLE_OK, COMPASS_SAMPLE_OVERFLOW } compass_sample_result_t;

void compass_calibration_default(compass_calibration_t *calibration);
bool compass_calibration_valid(const compass_calibration_t *calibration);
/* AK09911 MS1526-E-01 section 8.3.11: H_adj = H * (ASA / 128 + 1).
 * This differs from the AK8963 adjustment equation. */
compass_sample_result_t compass_decode(const uint8_t block[9], const uint8_t asa[3], double field[3]);
void compass_apply_calibration(const double field[3], const compass_calibration_t *calibration, double corrected[3]);
double compass_normalize(double degrees);
/* Signed axes: +1=X, -1=-X, +2=Y, -2=-Y, +3=Z, -3=-Z.
 * Default: sensor +X points forward, +Y points right. */
double compass_heading(const double field[3], int forward_axis, int right_axis, double yaw_degrees);
double compass_smooth(double previous, double current, double alpha);
void compass_calibrator_start(compass_calibrator_t *collector, int64_t now_us);
void compass_calibrator_add(compass_calibrator_t *collector, const double field[3]);
void compass_calibrator_span(const compass_calibrator_t *collector, double span[3]);
/* Approximate hard-iron + diagonal soft-iron fit; requires >=20 s, >=300 samples
 * and >=15 uT coverage on every axis. Failed saves preserve the previous fit. */
bool compass_calibrator_finish(const compass_calibrator_t *collector, int64_t now_us, compass_calibration_t *out);
