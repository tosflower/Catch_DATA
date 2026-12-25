#include "car.h"
#include "drive.h"
#include "servo.h"
#include <inttypes.h>
#include "nav/navigation.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

static control_t state = CONTROL_INITIALIZER;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

static void log_wheels(void)
{
    float rpm[4];
    int32_t ticks[4];
    drive_counts(ticks);
    drive_rpm(rpm);
    ESP_LOGI("pad","M1..M4 ticks %"PRId32" %"PRId32" %"PRId32" %"PRId32,
             ticks[0],ticks[1],ticks[2],ticks[3]);
    ESP_LOGI("pad","M1..M4 RPM %.1f %.1f %.1f %.1f",rpm[0],rpm[1],rpm[2],rpm[3]);
}

// 返回实际挡位和制动模式，0 表示尚未取得控制权。
uint8_t car_remote(const uint8_t *data)
{
    portENTER_CRITICAL(&lock);
    uint16_t before = state.buttons;
    bool ok = control_remote(&state, data, esp_timer_get_time()/1000);
    uint8_t flags = ok ? ((state.gear << 1) | (state.hold_brake ? 16 : 0)) : 0;
    bool diagnostic = ok && (state.buttons & ~before & START_BTN);
    portEXIT_CRITICAL(&lock);
    if (diagnostic) log_wheels();
    return flags;
}

void car_report(const uint8_t *data, size_t len)
{
    portENTER_CRITICAL(&lock);
    uint16_t before = state.buttons;
    bool valid = control_report(&state, data, len, esp_timer_get_time()/1000);
    control_t s = state;
    portEXIT_CRITICAL(&lock);
    if (valid) {
        ESP_LOGD("pad","LX=%u LY=%u RX=%u RY=%u hat=%u mask=%04x",
                 data[0],data[1],data[2],data[3],data[4],s.buttons);
    }
    if (valid && before != s.buttons) {
        ESP_LOGI("pad", "LX LY RX RY=%u %u %u %u buttons=%04x gear=%u diff=%d brake=%d servo=%u",
                 data[0],data[1],data[2],data[3],s.buttons,s.gear,s.differential,s.hold_brake,s.servo_deg);
        if (s.buttons & ~before & START_BTN) {
            log_wheels();
        }
    }
}

void car_ros(velocity_t v)
{
    portENTER_CRITICAL(&lock);
    control_ros(&state, v, esp_timer_get_time()/1000);
    portEXIT_CRITICAL(&lock);
}

void car_lost(source_t src)
{
    portENTER_CRITICAL(&lock);
    control_disconnect(&state, src);
    portEXIT_CRITICAL(&lock);
}

static void motor_task(void *arg)
{
    TickType_t wake=xTaskGetTickCount();
    for (;;) {
        portENTER_CRITICAL(&lock);
        control_tick(&state, esp_timer_get_time()/1000);
        control_t command=state;
        portEXIT_CRITICAL(&lock);
        drive_update(command);
        if (!xTaskDelayUntil(&wake,pdMS_TO_TICKS(CONTROL_MS))) wake=xTaskGetTickCount();
    }
}

void app_main(void)
{
    drive_init();
    servo_init(state.servo_deg);
    ESP_LOGI("drive","gear=1:%d counts/rev=%d rated=%d RPM limit=%.1f RPM (%.3f m/s)",
             CONFIG_CAR_GEAR_RATIO,COUNTS_PER_TURN,CONFIG_CAR_RATED_RPM,MAX_RPM,MAX_RPM*WHEEL_MPS_PER_RPM);
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(motor_task,"drive",4096,NULL,10,NULL,1)
                    ==pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    navigation_start();
    gamepad_start();
#if CONFIG_CAR_ROS_USB
    ros_start();
#else
    if (CONFIG_CAR_SSID[0]) ros_start();
#endif
    source_t last=STOP;
    for (;;) {
        portENTER_CRITICAL(&lock);
        source_t source=state.source;
        portEXIT_CRITICAL(&lock);
        if (last!=source) {
            ESP_LOGI("car","source=%s",source==ROS ? "ROS" : source==GAMEPAD ? "BLE" : "STOP");
            last=source;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
