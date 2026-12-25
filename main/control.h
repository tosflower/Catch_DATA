#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { float x, y, yaw; } velocity_t;
typedef enum { STOP, ROS, GAMEPAD } source_t;
typedef struct {
    velocity_t output;
    source_t source;
    int64_t expires, remote_until;
    bool wait_center;
    uint16_t buttons, record_presses;
    uint8_t gear, servo_deg;
    int64_t servo_next, servo_expires;
    bool differential, hold_brake;
} control_t;

enum { GEAR_COUNT = 5, SERVO_CENTER = 90 };
// 手柄上电使用最低档，舵机居中。
#define CONTROL_INITIALIZER { .gear = 1, .servo_deg = SERVO_CENTER }

enum {
    UP=1, DOWN=2, LEFT=4, RIGHT=8, A=16, B=32, X=64, Y=128,
    L1=256, L2=512, R1=1024, R2=2048, SELECT_BTN=4096, START_BTN=8192,
    L3=16384, R3=32768
};
bool control_remote(control_t *c, const uint8_t *data, int64_t ms);
void control_tick(control_t *c, int64_t ms);
void control_disconnect(control_t *c, source_t src);
void control_ros(control_t *c, velocity_t v, int64_t ms);
bool control_report(control_t *c, const uint8_t *data, size_t len, int64_t ms);
