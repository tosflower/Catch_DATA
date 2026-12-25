#pragma once
#include "control.h"

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#elif !defined(CONFIG_CAR_GEAR_RATIO)
// Host tests default to the same chassis as the firmware.
#define CONFIG_CAR_GEAR_RATIO 50
#define CONFIG_CAR_CPR 48
#define CONFIG_CAR_RATED_RPM 120
#define CONFIG_CAR_MAX_PERCENT 75
#define CONFIG_CAR_DIAMETER_MM 80
#define CONFIG_CAR_TRACK_MM 220
#define CONFIG_CAR_WHEELBASE_MM 220
#endif

#define WHEEL_DIAMETER (CONFIG_CAR_DIAMETER_MM / 1000.0f)
#define TRACK_WIDTH (CONFIG_CAR_TRACK_MM / 1000.0f)
#define WHEELBASE (CONFIG_CAR_WHEELBASE_MM / 1000.0f)
#define COUNTS_PER_TURN (CONFIG_CAR_GEAR_RATIO * CONFIG_CAR_CPR)
#define MAX_RPM (CONFIG_CAR_RATED_RPM * CONFIG_CAR_MAX_PERCENT / 100.0f)
#define WHEEL_MPS_PER_RPM (3.14159265f * WHEEL_DIAMETER / 60.0f)
#define CONTROL_MS 20

typedef struct {
    float target, integral, previous, pwm, ff;
    unsigned stalled_ms, reversed_ms;
} wheel_pid_t;

void drive_targets(velocity_t v, bool differential, float rpm[4]);
float drive_pid(wheel_pid_t *w, float demand, float measured, float dt);
bool drive_fault(wheel_pid_t *w, float rpm, unsigned ms);
// 单次电机周期快照，编码器区间终点和舵机目标共用板端时钟。
typedef struct {
    int64_t end_us;
    uint32_t period_us;
    float rpm[4];
    uint8_t servo_deg, differential;
    uint16_t record_presses;
} drive_sample_t;
void drive_sample(drive_sample_t *sample);
void drive_init(void);
void drive_counts(int32_t ticks[4]);
int drive_status(char *out, size_t size, bool inhibit);
float encoder_rpm(int32_t delta, int64_t elapsed_us);
void drive_update(control_t command);
void drive_rpm(float rpm[4]);
void drive_live(int32_t ticks[4], float target[4], float rpm[4], float pwm[4]);
