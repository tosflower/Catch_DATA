#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef struct {
    double bias[3], scale[3], declination, yaw;
    bool valid;
} compass_export_t;

/* An absent sensor is nonfatal; the task reports missing and retries 0x0C/0x0D. */
esp_err_t compass_start(void);
/* Copies a validated command into the worker queue. NVS/I2C never run in BLE callbacks. */
esp_err_t compass_command(const char *command);
void compass_get_settings(compass_export_t *out);
esp_err_t compass_apply_settings(const compass_export_t *in);
