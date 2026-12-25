#include "compass.h"

#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "sdkconfig.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "navigation.h"
#include "compass_math.h"
typedef struct {
    bool valid, calibrated, calibrating;
    int address; /* 0 when not detected. */
    const char *status, *cal_result;
    double heading, magnetic_heading, field[3], magnitude, declination, yaw, span[3];
    uint32_t samples;
    int64_t last_sample_us;
} compass_report_t;



static const char *TAG = "compass";
typedef enum { CAL_START, CAL_SAVE, CAL_CANCEL, CAL_RESET, SET_DECLINATION, SET_YAW, CAL_IMPORT } command_kind_t;
typedef struct { command_kind_t kind; double value; compass_export_t import_data; } compass_command_t;
typedef struct {
    uint32_t version;
    compass_calibration_t calibration;
    double declination, yaw;
} settings_t;

static QueueHandle_t commands;
static portMUX_TYPE settings_lock = portMUX_INITIALIZER_UNLOCKED;
/* Single worker owns settings, report, collector and I2C handles. */
static settings_t settings;
static compass_report_t report;
static compass_calibrator_t collector;
static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t sensor;
static uint8_t asa[3];
static double smoothed = NAN;
static int64_t sensor_started_us;
static int64_t last_bus_diagnostic_us = -30000000;

esp_err_t compass_command(const char *text)
{
    if (!commands) return ESP_ERR_INVALID_STATE;
    compass_command_t command = {0};
    if (!strcmp(text, "COMPASS:CAL:START")) command.kind = CAL_START;
    else if (!strcmp(text, "COMPASS:CAL:SAVE")) command.kind = CAL_SAVE;
    else if (!strcmp(text, "COMPASS:CAL:CANCEL")) command.kind = CAL_CANCEL;
    else if (!strcmp(text, "COMPASS:CAL:RESET")) command.kind = CAL_RESET;
    else {
        const char *value;
        if (!strncmp(text, "COMPASS:DECL:", 13)) { command.kind = SET_DECLINATION; value = text + 13; }
        else if (!strncmp(text, "COMPASS:YAW:", 12)) { command.kind = SET_YAW; value = text + 12; }
        else return ESP_ERR_INVALID_ARG;
        char *end;
        command.value = strtod(value, &end);
        if (end == value || *end || !isfinite(command.value) || fabs(command.value) > 180) return ESP_ERR_INVALID_ARG;
    }
    return xQueueSend(commands, &command, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

static bool save_settings(const settings_t *candidate)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("compass", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, "settings", candidate, sizeof(*candidate));
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    if (err != ESP_OK) { ESP_LOGW(TAG, "Settings not saved: %s", esp_err_to_name(err)); return false; }
    portENTER_CRITICAL(&settings_lock);
    settings = *candidate;
    portEXIT_CRITICAL(&settings_lock);
    smoothed = NAN;
    return true;
}

static void load_settings(void)
{
    settings_t initial;
    memset(&initial, 0, sizeof(initial));
    initial.version = 1;
    compass_calibration_default(&initial.calibration);
    nvs_handle_t handle;
    if (nvs_open("compass", NVS_READONLY, &handle) == ESP_OK) {
        settings_t stored;
        size_t length = sizeof(stored);
        esp_err_t err = nvs_get_blob(handle, "settings", &stored, &length);
        nvs_close(handle);
        if (err == ESP_OK && length == sizeof(stored) && stored.version == 1 &&
            compass_calibration_valid(&stored.calibration) && isfinite(stored.declination) &&
            fabs(stored.declination) <= 180 && isfinite(stored.yaw) && fabs(stored.yaw) <= 180) {
            initial = stored;
        }
    }
    portENTER_CRITICAL(&settings_lock);
    settings = initial;
    portEXIT_CRITICAL(&settings_lock);
}

void compass_get_settings(compass_export_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&settings_lock);
    settings_t s = settings;
    portEXIT_CRITICAL(&settings_lock);
    memcpy(out->bias, s.calibration.bias, sizeof(out->bias));
    memcpy(out->scale, s.calibration.scale, sizeof(out->scale));
    out->declination = s.declination;
    out->yaw = s.yaw;
    out->valid = s.calibration.valid;
}

esp_err_t compass_apply_settings(const compass_export_t *in)
{
    if (!commands) return ESP_ERR_INVALID_STATE;
    if (!in || !isfinite(in->declination) || fabs(in->declination) > 180 ||
        !isfinite(in->yaw) || fabs(in->yaw) > 180) return ESP_ERR_INVALID_ARG;
    compass_calibration_t cal;
    memcpy(cal.bias, in->bias, sizeof(cal.bias));
    memcpy(cal.scale, in->scale, sizeof(cal.scale));
    cal.valid = in->valid;
    if (!compass_calibration_valid(&cal)) return ESP_ERR_INVALID_ARG;
    compass_command_t command = {.kind = CAL_IMPORT, .import_data = *in};
    return xQueueSend(commands, &command, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

static esp_err_t read_registers(uint8_t reg, void *out, size_t count)
{
    return i2c_master_transmit_receive(sensor, &reg, 1, out, count, 30);
}

static esp_err_t write_register(uint8_t reg, uint8_t value)
{
    uint8_t bytes[] = {reg, value};
    return i2c_master_transmit(sensor, bytes, sizeof(bytes), 30);
}

static void forget_sensor(void)
{
    if (sensor) { i2c_master_bus_rm_device(sensor); sensor = NULL; }
    report.address = 0;
    report.valid = false;
    report.last_sample_us = -1;
    report.heading = report.magnetic_heading = report.magnitude = NAN;
    for (int i = 0; i < 3; ++i) report.field[i] = NAN;
    smoothed = NAN;
    if (report.calibrating) { report.calibrating = false; report.cal_result = "cancelled"; }
}

static void diagnose_bus(int64_t now)
{
    if (now - last_bus_diagnostic_us < 30000000) return;
    last_bus_diagnostic_us = now;
    int sda = gpio_get_level(CONFIG_COMPASS_SDA_GPIO);
    int scl = gpio_get_level(CONFIG_COMPASS_SCL_GPIO);
    ESP_LOGW(TAG, "No AK09911C yet; idle SDA=%d SCL=%d (both should be high); checking I2C addresses", sda, scl);
    if (!sda || !scl) {
        ESP_LOGW(TAG, "I2C line held low; check power, common ground, SDA/SCL wiring and pull-ups");
        return;
    }
    unsigned found = 0;
    for (int address = 0x08; address <= 0x77; ++address) {
        /* More than the controller's 20 ms hardware timeout, including RTOS scheduling. */
        esp_err_t err = i2c_master_probe(bus, address, 100);
        if (err == ESP_OK) {
            ++found;
            ESP_LOGW(TAG, "I2C address ACK: 0x%02x%s", address,
                     address == 0x0c || address == 0x0d ? " (AK09911C candidate)" : " (different device/address)");
        } else if (err == ESP_ERR_TIMEOUT) {
            ESP_LOGW(TAG, "I2C scan timed out at 0x%02x; stopping scan", address);
            return;
        }
    }
    ESP_LOGW(TAG, "I2C scan complete: %u responding address(es)", found);
}

static bool find_sensor(void)
{
    for (int address = 0x0c; address <= 0x0d; ++address) {
        esp_err_t probe_err = i2c_master_probe(bus, address, 100);
        if (probe_err != ESP_OK) {
            ESP_LOGW(TAG, "AK09911C address 0x%02x probe: %s", address, esp_err_to_name(probe_err));
            continue;
        }
        i2c_device_config_t config = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = address, .scl_speed_hz = 100000,
        };
        if (i2c_master_bus_add_device(bus, &config, &sensor) != ESP_OK) continue;
        uint8_t id[2] = {0};
        esp_err_t id_err = read_registers(0x00, id, sizeof(id));
        if (id_err != ESP_OK || id[0] != 0x48 || id[1] != 0x05) {
            ESP_LOGW(TAG, "Address 0x%02x: ID read=%s WIA1=%02x WIA2=%02x (expected 48,05)",
                     address, esp_err_to_name(id_err), id[0], id[1]);
            forget_sensor(); continue;
        }
        esp_err_t err = write_register(0x32, 0x01); /* Soft reset. */
        vTaskDelay(pdMS_TO_TICKS(10));
        if (err == ESP_OK) err = write_register(0x31, 0x00);
        vTaskDelay(pdMS_TO_TICKS(10));
        if (err == ESP_OK) err = write_register(0x31, 0x1f); /* Fuse ROM mode. */
        vTaskDelay(pdMS_TO_TICKS(10));
        if (err == ESP_OK) err = read_registers(0x60, asa, sizeof(asa));
        if (err == ESP_OK) err = write_register(0x31, 0x00);
        vTaskDelay(pdMS_TO_TICKS(10));
        if (err == ESP_OK) err = write_register(0x31, 0x04); /* 20 Hz continuous. */
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "AK09911C initialization failed at 0x%02x: %s", address, esp_err_to_name(err));
            forget_sensor(); continue;
        }
        report.address = address;
        sensor_started_us = esp_timer_get_time();
        report.status = "starting";
        ESP_LOGI(TAG, "AK09911C at 0x%02x; 20 Hz; ASA=%u,%u,%u; calibration=%s",
                 address, asa[0], asa[1], asa[2], settings.calibration.valid ? "saved" : "required");
        return true;
    }
    report.status = "missing";
    return false;
}

static void handle_command(const compass_command_t *command, int64_t now)
{
    settings_t candidate = settings;
    switch (command->kind) {
    case CAL_START:
        if (!sensor) { report.cal_result = "unavailable"; break; }
        compass_calibrator_start(&collector, now);
        report.calibrating = true; report.cal_result = "running";
        smoothed = NAN;
        break;
    case CAL_SAVE:
        if (!report.calibrating || !compass_calibrator_finish(&collector, now, &candidate.calibration)) {
            report.cal_result = "insufficient"; break;
        }
        if (!save_settings(&candidate)) { report.cal_result = "storage-error"; break; }
        report.calibrating = false; report.cal_result = "saved";
        ESP_LOGI(TAG, "Compass calibration saved (%" PRIu32 " samples)", collector.samples);
        break;
    case CAL_CANCEL:
        report.calibrating = false; report.cal_result = "cancelled"; smoothed = NAN;
        break;
    case CAL_RESET:
        compass_calibration_default(&candidate.calibration);
        if (save_settings(&candidate)) {
            report.calibrating = false; report.cal_result = "reset";
            memset(&collector, 0, sizeof(collector));
        } else report.cal_result = "storage-error";
        break;
    case SET_DECLINATION:
    case SET_YAW:
        if (command->kind == SET_DECLINATION) candidate.declination = command->value;
        else candidate.yaw = command->value;
        report.cal_result = save_settings(&candidate) ? "settings-saved" : "storage-error";
        break;
    case CAL_IMPORT:
        memcpy(candidate.calibration.bias, command->import_data.bias, sizeof(candidate.calibration.bias));
        memcpy(candidate.calibration.scale, command->import_data.scale, sizeof(candidate.calibration.scale));
        candidate.calibration.valid = command->import_data.valid;
        candidate.declination = command->import_data.declination;
        candidate.yaw = command->import_data.yaw;
        if (save_settings(&candidate)) {
            report.calibrating = false;
            report.cal_result = "imported";
            ESP_LOGI(TAG, "Compass calibration imported to NVS");
        } else {
            report.cal_result = "storage-error";
        }
        break;
    }
    /* Do not send an angle computed with the previous calibration/settings. */
    report.valid = false;
    report.heading = report.magnetic_heading = NAN;
    if (sensor) report.status = report.calibrating ? "calibrating" : "starting";
}

static void sample(int64_t now)
{
    uint8_t block[9]; /* Read ST1 through ST2; ST2 releases the data latch. */
    esp_err_t read_err = read_registers(0x10, block, sizeof(block));
    if (read_err != ESP_OK) {
        ESP_LOGW(TAG, "Magnetic sample read failed: %s", esp_err_to_name(read_err));
        forget_sensor(); report.status = "error"; return;
    }
    double field[3];
    compass_sample_result_t result = compass_decode(block, asa, field);
    if (result == COMPASS_SAMPLE_NOT_READY) return;
    report.valid = false;
    if (result == COMPASS_SAMPLE_OVERFLOW) {
        report.status = "overflow";
        report.heading = report.magnetic_heading = report.magnitude = NAN;
        for (int i = 0; i < 3; ++i) report.field[i] = NAN;
        smoothed = NAN;
        return;
    }
    report.last_sample_us = now;
    if (report.calibrating) compass_calibrator_add(&collector, field);
    compass_apply_calibration(field, &settings.calibration, report.field);
    report.magnitude = sqrt(report.field[0] * report.field[0] + report.field[1] * report.field[1] + report.field[2] * report.field[2]);
    double magnetic = compass_heading(report.field, CONFIG_COMPASS_FORWARD_AXIS, CONFIG_COMPASS_RIGHT_AXIS, settings.yaw);
    if (report.calibrating) report.status = "calibrating";
    else if (!isfinite(magnetic) || report.magnitude < 10 || report.magnitude > 100) report.status = "interference";
    else {
        smoothed = compass_smooth(smoothed, magnetic, 0.25);
        report.magnetic_heading = smoothed;
        report.heading = compass_normalize(smoothed + settings.declination);
        report.status = settings.calibration.valid ? "ok" : "uncalibrated";
        report.valid = true;
    }
    if (!report.valid) { report.heading = report.magnetic_heading = NAN; smoothed = NAN; }
}

static void compass_task(void *arg)
{
    (void)arg;
    load_settings();
    report.status = "starting"; report.cal_result = "idle";
    forget_sensor();
    int64_t next_probe = 0, last_publish = 0, last_sample_log = 0;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        int64_t now = esp_timer_get_time();
        compass_command_t command;
        if (xQueueReceive(commands, &command, 0) == pdTRUE) handle_command(&command, now);
        if (!sensor && now >= next_probe) {
            find_sensor(); next_probe = now + 3000000;
            if (!sensor) diagnose_bus(now);
        }
        if (sensor) sample(now);
        if (report.calibrating && now - collector.started_us > 120000000) {
            report.calibrating = false; report.cal_result = "timeout";
        }
        if (sensor && now - (report.last_sample_us >= 0 ? report.last_sample_us : sensor_started_us) > 500000) {
            ESP_LOGW(TAG, "AK09911C stopped producing valid magnetic samples; retrying detection");
            forget_sensor(); report.status = "stale";
        }
        report.calibrated = settings.calibration.valid;
        report.declination = settings.declination; report.yaw = settings.yaw;
        report.samples = collector.samples;
        compass_calibrator_span(&collector, report.span);
        if (sensor && now - last_sample_log >= 2000000) {
            ESP_LOGI(TAG, "status=%s valid=%d heading=%.1f magnetic=%.1f field=%.1f uT xyz=%.1f,%.1f,%.1f cal=%d",
                     report.status, report.valid, report.heading, report.magnetic_heading,
                     report.magnitude, report.field[0], report.field[1], report.field[2], report.calibrated);
            last_sample_log = now;
        }
        int64_t interval = sensor ? 200000 : 1000000;
        if (now - last_publish >= interval) {
            nav_heading(report.valid ? report.heading : NAN, report.last_sample_us, report.status);
            last_publish = now;
        }
        xTaskDelayUntil(&wake, pdMS_TO_TICKS(50));
    }
}

esp_err_t compass_start(void)
{
#if CONFIG_COMPASS_ENABLED
    if (commands) return ESP_ERR_INVALID_STATE;
    if (CONFIG_COMPASS_SDA_GPIO == CONFIG_COMPASS_SCL_GPIO ||
        CONFIG_COMPASS_SDA_GPIO == CONFIG_GNSS_UART_RX_GPIO || CONFIG_COMPASS_SDA_GPIO == CONFIG_GNSS_UART_TX_GPIO ||
        CONFIG_COMPASS_SCL_GPIO == CONFIG_GNSS_UART_RX_GPIO || CONFIG_COMPASS_SCL_GPIO == CONFIG_GNSS_UART_TX_GPIO ||
        !CONFIG_COMPASS_FORWARD_AXIS || !CONFIG_COMPASS_RIGHT_AXIS ||
        abs(CONFIG_COMPASS_FORWARD_AXIS) == abs(CONFIG_COMPASS_RIGHT_AXIS)) return ESP_ERR_INVALID_ARG;
    int reset_gpio = CONFIG_COMPASS_RST_GPIO;
    if (reset_gpio >= 0) {
        if (reset_gpio == CONFIG_COMPASS_SDA_GPIO || reset_gpio == CONFIG_COMPASS_SCL_GPIO ||
            reset_gpio == CONFIG_GNSS_UART_RX_GPIO || reset_gpio == CONFIG_GNSS_UART_TX_GPIO ||
            !GPIO_IS_VALID_OUTPUT_GPIO(reset_gpio)) return ESP_ERR_INVALID_ARG;
        gpio_config_t reset_config = {
            .pin_bit_mask = 1ULL << reset_gpio, .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE, .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t reset_err = gpio_set_level(reset_gpio, 0);
        if (reset_err == ESP_OK) reset_err = gpio_config(&reset_config);
        if (reset_err != ESP_OK) return reset_err;
        vTaskDelay(pdMS_TO_TICKS(10));
        reset_err = gpio_set_level(reset_gpio, 1);
        if (reset_err != ESP_OK) return reset_err;
        vTaskDelay(pdMS_TO_TICKS(10));
        ESP_LOGI(TAG, "AK09911C RSTN=GPIO%d released HIGH; module VCC remains external 3.3V", reset_gpio);
    }
    i2c_master_bus_config_t config = {
        .i2c_port = I2C_NUM_0, .sda_io_num = CONFIG_COMPASS_SDA_GPIO, .scl_io_num = CONFIG_COMPASS_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&config, &bus);
    if (err != ESP_OK) return err;
    commands = xQueueCreate(8, sizeof(compass_command_t));
    if (!commands || xTaskCreate(compass_task, "compass", 4096, NULL, 4, NULL) != pdPASS) {
        if (commands) vQueueDelete(commands);
        commands = NULL; i2c_del_master_bus(bus); bus = NULL;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "I2C SDA=GPIO%d SCL=GPIO%d at 100 kHz; checking 0x0c/0x0d", CONFIG_COMPASS_SDA_GPIO, CONFIG_COMPASS_SCL_GPIO);
    return ESP_OK;
#else
    /* Retain a reference so disabled builds still pass -Werror=unused-function. */
    (void)compass_task;
    return ESP_OK;
#endif
}
