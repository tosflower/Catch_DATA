#include "drive.h"
#include <math.h>

static float clamp(float x, float limit)
{
    return fminf(limit, fmaxf(-limit,x));
}

float encoder_rpm(int32_t delta, int64_t elapsed_us)
{
    if (elapsed_us<=0) return 0;
    return delta*60000000.0f/(COUNTS_PER_TURN*(float)elapsed_us);
}

// Matched to observed chassis wiring/roller geometry:
// +x: (+,+,+,+), +y (strafe left): (-,+,-,+), +yaw (CCW): (+,-,-,+).
void drive_targets(velocity_t v, bool differential, float rpm[4])
{
    const float k = 1.0f / WHEEL_MPS_PER_RPM;
    float f = v.x*k, r = differential ? 0 : -v.y*k;
    float t = -v.yaw*k*(TRACK_WIDTH + (differential ? 0 : WHEELBASE))*0.5f;
    rpm[0]=f+r-t; rpm[1]=f-r+t; rpm[2]=f+r+t; rpm[3]=f-r-t;
    float peak = MAX_RPM;
    for (int i=0;i<4;i++) {
        if (!isfinite(rpm[i])) {
            for (int j=0;j<4;j++) rpm[j]=0;
            return;
        }
        peak = fmaxf(peak, fabsf(rpm[i]));
    }
    for (int i=0;i<4;i++) rpm[i] *= MAX_RPM/peak;
}

// Port of car-BLE pid.h and MotorController: percent duty, normalized
// gains, derivative on measurement, conditional integration and slew limits.
float drive_pid(wheel_pid_t *w, float demand, float measured, float dt)
{
    const float kp=148.5f/CONFIG_CAR_RATED_RPM, ki=39.6f/CONFIG_CAR_RATED_RPM, kd=0;
    if (!w->ff) w->ff=0.36f;
    if (!isfinite(demand) || fabsf(demand)<0.5f || !isfinite(measured) || dt<=0 || dt>0.1f) {
        *w=(wheel_pid_t){.ff=w->ff};
        return 0;
    }
    if (w->target*demand<0) {
        *w=(wheel_pid_t){.ff=w->ff}; // one zero-output cycle before changing direction
        return 0;
    }
    float cycles=dt*1000/CONTROL_MS;
    float slew=(fabsf(demand)>fabsf(w->target) ? 0.076f : 0.036f)*MAX_RPM;
    w->target+=clamp(demand-w->target,slew*cycles);
    float error=w->target-measured;
    float base=w->target*w->ff+kp*error-kd*(measured-w->previous)/cycles;
    float next=clamp(w->integral+ki*error*cycles,60);
    if (!((base+next>100 && error>0) || (base+next< -100 && error<0)))
        w->integral=next;
    float out=clamp(base+w->integral,100);
    if (w->target>0 && error>0) out=fmaxf(20,out);
    if (w->target<0 && error<0) out=fminf(-20,out);
    if (out*w->target<0) out=0;
    w->previous=measured;
    w->pwm+=clamp(out-w->pwm,15*cycles);
    // car-BLE learnWheelFF: learn only during stable, unsaturated tracking.
    float duty=fabsf(w->pwm), friction=fabsf(w->integral);
    if (fabsf(w->target)>=0.35f*MAX_RPM && fabsf(error)<=0.08f*fabsf(w->target)
        && duty>=30 && duty<=92 && friction>=20 && duty-friction>=5) {
        float k=(duty-friction)/fabsf(measured);
        if (k>=0.36f*0.55f && k<=0.36f*1.8f) w->ff+=0.02f*(k-w->ff);
    }
    return w->pwm;
}

bool drive_fault(wheel_pid_t *w, float rpm, unsigned ms)
{
    bool driving=fabsf(w->pwm)>=35;
    w->stalled_ms=driving && fabsf(rpm)<1 ? w->stalled_ms+ms : 0;
    w->reversed_ms=driving && rpm*w->pwm<0 && fabsf(rpm)>10 ? w->reversed_ms+ms : 0;
    return w->stalled_ms>=500 || w->reversed_ms>=200 || fabsf(rpm)>CONFIG_CAR_RATED_RPM*1.5f;
}
