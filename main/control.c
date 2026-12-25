#include "control.h"
#include "drive.h"
#include <math.h>

static void stop(control_t *c)
{
    c->source = STOP;
    c->output = (velocity_t){0};
}

void control_disconnect(control_t *c, source_t src)
{
    if (src == GAMEPAD && c->remote_until) return;
    if (src == GAMEPAD) c->buttons = 0;
    if (c->source == src) stop(c);
}

// 肩键只调整舵机。单击立即走一步，长按延迟后重复，丢包时停止。
static void servo_step(control_t *c, int64_t ms)
{
    unsigned key = c->buttons & (L1 | R1);
    if ((c->buttons & Y) || ms >= c->servo_expires || ms < c->servo_next) return;
    if (key == L1 && c->servo_deg > 0) --c->servo_deg;
    if (key == R1 && c->servo_deg < 180) ++c->servo_deg;
    c->servo_next = ms + CONTROL_MS;
}

void control_tick(control_t *c, int64_t ms)
{
    // 手机心跳中断时清空摇杆和持续按键，实体手柄回中后才能接管。
    if (c->remote_until && ms >= c->remote_until) {
        c->remote_until = 0;
        c->buttons = 0;
        c->wait_center = true;
        stop(c);
    }
    servo_step(c, ms);
    if (ms >= c->expires) stop(c);
}

void control_ros(control_t *c, velocity_t v, int64_t ms)
{
    control_tick(c, ms);
    if (c->remote_until || c->source == GAMEPAD) return;
    if (!isfinite(v.x) || !isfinite(v.y) || !isfinite(v.yaw)) {
        control_disconnect(c, ROS);
        return;
    }
    c->output = v;
    c->source = ROS;
    c->expires = ms + 500;
}

static float axis(uint8_t value)
{
    const int d = (int)value - 127;
    const int dead = 15;
    if (d > dead) return (float)(d - dead) / (128 - dead);
    if (d < -dead) return (float)(d + dead) / (127 - dead);
    return 0;
}

static bool apply_report(control_t *c, const uint8_t *data, size_t len, int64_t ms)
{
    if (!data || len < 7) return false;
    // car-BLE BLEControlStick + StickCB: hat, then little-endian HID buttons.
    static const uint16_t hat[] = {UP, UP|RIGHT, RIGHT, RIGHT|DOWN, DOWN,
                                  DOWN|LEFT, LEFT, LEFT|UP};
    static const uint16_t map[] = {A,B,0,X,Y,0,L1,R1,L2,R2,SELECT_BTN,START_BTN,0,L3,R3,0};
    uint16_t mask = data[4] < 8 ? hat[data[4]] : 0;
    uint16_t raw = data[5] | (data[6] << 8);
    for (int i=0; i<16; ++i)
        if (raw & (1u << i)) mask |= map[i];
    uint16_t pressed = mask & ~c->buttons;
    bool changed = ((mask ^ c->buttons) & (L1 | R1)) || ms >= c->servo_expires;
    // A 键只记录按下沿。累计计数让两次 USB 查询间的短按也能被网关收到。
    if (pressed & A) ++c->record_presses;
    c->buttons = mask;
    c->servo_expires = ms + 500;
    // Y 回正优先于肩键，按住 Y 时保持中位。
    if (pressed & Y) c->servo_deg = SERVO_CENTER;
    if (changed) {
        c->servo_next = ms;
        servo_step(c, ms);
        c->servo_next = ms + 250;
    }
    // 扳机只在按下沿换一档，同时按下忽略，避免长按连续升档。
    if ((pressed & L2) && !(mask & R2) && c->gear > 1) --c->gear;
    else if ((pressed & R2) && !(mask & L2) && c->gear < GEAR_COUNT) ++c->gear;
    if (pressed & SELECT_BTN) c->differential = !c->differential;
    if (pressed & L3) c->hold_brake = true;
    if (pressed & R3) c->hold_brake = false;

    // ROS frame: forward, left, counterclockwise. RY is reserved.
    float x=-axis(data[1]), y=c->differential ? 0 : -axis(data[0]), turn=-axis(data[2]);
    // Limit the fastest wheel even when the operator combines three axes.
    float scale = WHEEL_MPS_PER_RPM*MAX_RPM*c->gear/GEAR_COUNT;
    scale /= fmaxf(1.0f,fabsf(x)+fabsf(y)+fabsf(turn));
    float radius=(TRACK_WIDTH+(c->differential ? 0 : WHEELBASE))*0.5f;
    velocity_t cmd = {x*scale,y*scale,turn*scale/radius};
    control_tick(c, ms);
    if (cmd.x || cmd.y || cmd.yaw) {
        c->source = GAMEPAD;
        c->output = cmd;
        c->expires = ms + 500;
    } else if (c->source == GAMEPAD) {
        stop(c);
    }
    return true;
}

static bool centered(const uint8_t *p)
{
    return !axis(p[0]) && !axis(p[1]) && !axis(p[2]) && p[4]>=8 && !p[5] && !p[6];
}

bool control_report(control_t *c, const uint8_t *p, size_t len, int64_t ms)
{
    if (!p || len < 7 || c->remote_until) return false;
    if (c->wait_center && !centered(p)) return false;
    c->wait_center = false;
    return apply_report(c, p, len, ms);
}

bool control_remote(control_t *c, const uint8_t *p, int64_t ms)
{
    control_tick(c, ms);
    if (!c->remote_until) {
        if (!centered(p) || c->source != STOP) return false;
        c->buttons = 0;
        c->gear = 1;
    }
    c->remote_until = ms + 150;
    return apply_report(c, p, 7, ms);
}
