#include "servo.h"
#include "driver/mcpwm_prelude.h"
#include "esp_err.h"
#include <stdbool.h>

// 板载 S0 信号线。
#define SERVO_GPIO 5

static mcpwm_cmpr_handle_t comparator;

void servo_write(uint8_t degrees)
{
    // 1 MHz 计数，0° / 90° / 180° 对应 500 / 1500 / 2500 微秒。
    if (degrees > 180) degrees = 180;
    unsigned pulse_us = 500 + (degrees * 2000u + 90) / 180;
    ESP_ERROR_CHECK(mcpwm_comparator_set_compare_value(comparator, pulse_us));
}

void servo_init(uint8_t degrees)
{
    // 车轮占用了全部 LEDC 通道，舵机独立使用 MCPWM，周期 20 ms。
    mcpwm_timer_handle_t timer;
    mcpwm_oper_handle_t oper;
    mcpwm_gen_handle_t gen;
    const mcpwm_timer_config_t timer_cfg = {
        .group_id = 0, .clk_src = MCPWM_TIMER_CLK_SRC_DEFAULT,
        .resolution_hz = 1000000, .period_ticks = 20000,
        .count_mode = MCPWM_TIMER_COUNT_MODE_UP,
    };
    const mcpwm_operator_config_t op_cfg = {.group_id = 0};
    const mcpwm_comparator_config_t cmp_cfg = {.flags.update_cmp_on_tez = true};
    const mcpwm_generator_config_t gen_cfg = {.gen_gpio_num = SERVO_GPIO};
    ESP_ERROR_CHECK(mcpwm_new_timer(&timer_cfg, &timer));
    ESP_ERROR_CHECK(mcpwm_new_operator(&op_cfg, &oper));
    ESP_ERROR_CHECK(mcpwm_operator_connect_timer(oper, timer));
    ESP_ERROR_CHECK(mcpwm_new_comparator(oper, &cmp_cfg, &comparator));
    ESP_ERROR_CHECK(mcpwm_new_generator(oper, &gen_cfg, &gen));
    servo_write(degrees);
    // 周期开始拉高，达到比较值拉低。新脉宽在下一个周期生效。
    ESP_ERROR_CHECK(mcpwm_generator_set_action_on_timer_event(gen,
        MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY, MCPWM_GEN_ACTION_HIGH)));
    ESP_ERROR_CHECK(mcpwm_generator_set_action_on_compare_event(gen,
        MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, comparator, MCPWM_GEN_ACTION_LOW)));
    ESP_ERROR_CHECK(mcpwm_timer_enable(timer));
    ESP_ERROR_CHECK(mcpwm_timer_start_stop(timer, MCPWM_TIMER_START_NO_STOP));
}
