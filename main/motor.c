#include "drive.h"
#include "driver/ledc.h"
#include "servo.h"
#include "driver/pulse_cnt.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <inttypes.h>

// EMO_MAX_3 V1.0 U7 net labels, physical A/B order. Keep installation
// polarity separate from connector numbering. CN2/3/4/5 = E1/2/3/4.
static const int motor[4][2]={{3,10},{11,12},{13,14},{21,47}};
static const int encoder[4][2]={{42,41},{40,39},{38,48},{4,18}};
static pcnt_unit_handle_t counter[4];
static uint32_t previous[4];
static wheel_pid_t pid[4];
static int64_t last_us;
static bool fault;
static portMUX_TYPE lock=portMUX_INITIALIZER_UNLOCKED;
static float feedback[4];
static drive_sample_t sample = {.servo_deg=SERVO_CENTER};

void drive_sample(drive_sample_t *out)
{
    portENTER_CRITICAL(&lock);
    *out=sample;
    portEXIT_CRITICAL(&lock);
}
static float live_target[4];
static float live_pwm[4];
static int32_t counts[4];
static bool inhibit_requested, inhibited;
static unsigned reversed, stalled, overspeed, read_error;
// Last commanded frame, retained across a stop or fault for diagnosis.
static int target_log[4],rpm_log[4],pwm_log[4];

// A service lock never expires and cannot be released by a motion command.
// Report it as active only once the drive task has disabled every output.
int drive_status(char *out, size_t size, bool inhibit)
{
    int32_t ticks[4];
    int t[4],r[4],p[4];
    portENTER_CRITICAL(&lock);
    if (inhibit) inhibit_requested=true;
    bool off=inhibited;
    unsigned rev=reversed, stall=stalled, fast=overspeed, io=read_error;
    memcpy(ticks,counts,sizeof(ticks));
    memcpy(t,target_log,sizeof(t));
    memcpy(r,rpm_log,sizeof(r));
    memcpy(p,pwm_log,sizeof(p));
    portEXIT_CRITICAL(&lock);
    return snprintf(out,size,"ENC locked=%d ticks=%"PRId32",%"PRId32",%"PRId32",%"PRId32
                    " reverse=%x stall=%x fast=%x io=%x mask=%x"
                    " target=%d,%d,%d,%d rpm=%d,%d,%d,%d pwm=%d,%d,%d,%d\r\n",off,
                    ticks[0],ticks[1],ticks[2],ticks[3],rev,stall,fast,io,CONFIG_CAR_ENCODER_REVERSE,
                    t[0],t[1],t[2],t[3],r[0],r[1],r[2],r[3],p[0],p[1],p[2],p[3]);
}

static void setup_counter(int i)
{
    int e=i;
#if CONFIG_CAR_SWAP_REAR
    if (i>=2) e=i^1;
#endif
    int invert=(CONFIG_CAR_ENCODER_REVERSE>>e)&1;
    pcnt_unit_config_t cfg={.low_limit=-30000,.high_limit=30000,.flags.accum_count=true};
    ESP_ERROR_CHECK(pcnt_new_unit(&cfg,&counter[i]));
    const pcnt_glitch_filter_config_t filter={.max_glitch_ns=1000};
    ESP_ERROR_CHECK(pcnt_unit_set_glitch_filter(counter[i],&filter));
    for (int j=0;j<2;j++) {
        pcnt_chan_config_t pins={.edge_gpio_num=encoder[e][j^invert],.level_gpio_num=encoder[e][1^j^invert]};
        pcnt_channel_handle_t channel;
        ESP_ERROR_CHECK(pcnt_new_channel(counter[i],&pins,&channel));
        ESP_ERROR_CHECK(gpio_pullup_en(encoder[e][j]));
        ESP_ERROR_CHECK(pcnt_channel_set_edge_action(channel,
            PCNT_CHANNEL_EDGE_ACTION_DECREASE,PCNT_CHANNEL_EDGE_ACTION_INCREASE));
        ESP_ERROR_CHECK(pcnt_channel_set_level_action(channel,
            j ? PCNT_CHANNEL_LEVEL_ACTION_KEEP : PCNT_CHANNEL_LEVEL_ACTION_INVERSE,
            j ? PCNT_CHANNEL_LEVEL_ACTION_INVERSE : PCNT_CHANNEL_LEVEL_ACTION_KEEP));
    }
    ESP_ERROR_CHECK(pcnt_unit_add_watch_point(counter[i],cfg.low_limit));
    ESP_ERROR_CHECK(pcnt_unit_add_watch_point(counter[i],cfg.high_limit));
    ESP_ERROR_CHECK(pcnt_unit_enable(counter[i]));
    ESP_ERROR_CHECK(pcnt_unit_clear_count(counter[i]));
    ESP_ERROR_CHECK(pcnt_unit_start(counter[i]));
}

void drive_init(void)
{
    ledc_timer_config_t timer={.speed_mode=LEDC_LOW_SPEED_MODE,.timer_num=LEDC_TIMER_0,
        .duty_resolution=LEDC_TIMER_10_BIT,.freq_hz=16000,.clk_cfg=LEDC_AUTO_CLK};
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    for (int i=0;i<8;i++) {
        ledc_channel_config_t cfg={.gpio_num=motor[i/2][i%2],.speed_mode=LEDC_LOW_SPEED_MODE,
            .channel=i,.timer_sel=LEDC_TIMER_0,.duty=0};
        ESP_ERROR_CHECK(ledc_channel_config(&cfg));
    }
    for (int i=0;i<4;i++) setup_counter(i);
    last_us=esp_timer_get_time();
}

static void duty(int channel, unsigned value)
{
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE,channel,value));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE,channel));
}

static void spin(int i, float pwm, bool brake)
{
    // Forward A low/B PWM. Disable the opposite channel before applying PWM.
    int active=2*i+((pwm>0)^((CONFIG_CAR_MOTOR_REVERSE>>i)&1));
    unsigned level=(unsigned)lroundf(fabsf(pwm)*10.23f);
    duty(active^1,brake ? 1023 : 0);
    duty(active,brake ? 1023 : level);
}

void drive_rpm(float rpm[4])
{
    portENTER_CRITICAL(&lock);
    memcpy(rpm,feedback,sizeof(feedback));
    portEXIT_CRITICAL(&lock);
}

void drive_counts(int32_t ticks[4])
{
    portENTER_CRITICAL(&lock);
    memcpy(ticks,counts,sizeof(counts));
    portEXIT_CRITICAL(&lock);
}

void drive_live(int32_t ticks[4], float target[4], float rpm[4], float pwm[4])
{
    portENTER_CRITICAL(&lock);
    memcpy(ticks,counts,sizeof(counts));
    memcpy(target,live_target,sizeof(live_target));
    memcpy(rpm,feedback,sizeof(feedback));
    memcpy(pwm,live_pwm,sizeof(live_pwm));
    portEXIT_CRITICAL(&lock);
}

void drive_update(control_t command)
{
    portENTER_CRITICAL(&lock);
    bool off=inhibit_requested;
    portEXIT_CRITICAL(&lock);
    // 维护锁生效后保持舵机位置，直到重启。
    if (!off) servo_write(command.servo_deg);
    unsigned rev=0,stall=0,fast=0,io=0;
    int64_t now=esp_timer_get_time();
    int64_t elapsed=now-last_us;
    last_us=now;
    float dt=elapsed*1e-6f;
    float demand[4],rpm[4]={0},out[4]={0};
    drive_targets(command.output,command.differential,demand);
    int bad=-1;
    for (int i=0;i<4;i++) {
        int ticks=0;
        if (pcnt_unit_get_count(counter[i],&ticks)!=ESP_OK) {
            bad=i;
            io|=1u<<i;
            ticks=(int32_t)previous[i];
        }
        int32_t delta=(int32_t)((uint32_t)ticks-previous[i]);
        previous[i]=(uint32_t)ticks;
        rpm[i]=encoder_rpm(delta,elapsed);
        if (!off && !fault && command.source!=STOP && elapsed>=5000 && elapsed<=100000) {
            out[i]=drive_pid(&pid[i],demand[i],rpm[i],dt);
            if (drive_fault(&pid[i],rpm[i],elapsed/1000)) {
                bad=i;
                if (pid[i].reversed_ms>=200) rev|=1u<<i;
                if (pid[i].stalled_ms>=500) stall|=1u<<i;
                if (fabsf(rpm[i])>CONFIG_CAR_RATED_RPM*1.5f) fast|=1u<<i;
            }
        } else pid[i]=(wheel_pid_t){.ff=pid[i].ff};
    }
#if CONFIG_CAR_FAULT_LOCKOUT
    bool trip=!fault && bad>=0;
    if (trip) fault=true;
#else
    bool trip=false;
#endif
    for (int i=0;i<4;i++)
        spin(i,(off || fault) ? 0 : out[i],!off && !fault && command.hold_brake && !out[i]);
    if (trip) ESP_LOGE("drive","M%d feedback fault, all outputs disabled until restart",bad+1);
    portENTER_CRITICAL(&lock);
#if !CONFIG_CAR_FAULT_LOCKOUT
    bool new_fault=(rev & ~reversed) || (stall & ~stalled) || (fast & ~overspeed) || (io & ~read_error);
#endif
    memcpy(feedback,rpm,sizeof(feedback));
    sample.end_us=now;
    sample.period_us=elapsed;
    memcpy(sample.rpm,rpm,sizeof(rpm));
    if (!off) sample.servo_deg=command.servo_deg;
    sample.differential=command.differential;
    sample.record_presses=command.record_presses;
    memcpy(counts,previous,sizeof(counts));
    for (int i=0;i<4;i++) {
        live_target[i]=(off || fault || command.source==STOP) ? 0 : demand[i];
        live_pwm[i]=(off || fault) ? 0 : out[i];
    }
    inhibited=off;
    reversed|=rev;
    stalled|=stall;
    overspeed|=fast;
    read_error|=io;
    if (!off && (!fault || trip) && (demand[0] || demand[1] || demand[2] || demand[3])) {
        for (int i=0;i<4;i++) {
            target_log[i]=(int)pid[i].target;
            rpm_log[i]=(int)rpm[i];
            pwm_log[i]=(int)out[i];
        }
    }
    portEXIT_CRITICAL(&lock);
#if !CONFIG_CAR_FAULT_LOCKOUT
    if (new_fault && bad>=0)
        ESP_LOGW("drive","M%d feedback fault detected (lockout disabled): rev=%x stall=%x fast=%x io=%x",
                 bad+1,rev,stall,fast,io);
#endif
}
