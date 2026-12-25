#pragma once
#include "nmea_parser.h"

// UART0 on ESP32-S3. Native USB is reserved for the selected transport.
#define CONFIG_GNSS_UART_PORT 0
#define CONFIG_GNSS_UART_RX_GPIO 44
#define CONFIG_GNSS_UART_TX_GPIO 43
#define CONFIG_GNSS_UART_BAUD 115200
#define CONFIG_GNSS_AUTO_BAUD 1
#define CONFIG_COMPASS_ENABLED 1
#define CONFIG_COMPASS_SDA_GPIO 8
#define CONFIG_COMPASS_SCL_GPIO 9
#define CONFIG_COMPASS_RST_GPIO (-1)
#define CONFIG_COMPASS_FORWARD_AXIS 1
#define CONFIG_COMPASS_RIGHT_AXIS (-2)

typedef struct {
    double lat, lon, altitude;
    float heading;
    int64_t fix_us, heading_us;
    const char *compass_status;
} nav_sample_t;
void navigation_start(void);
nav_sample_t navigation_read(void);
void nav_fix(const gnss_state_t *s, int64_t now);
void nav_heading(float degrees, int64_t sample_us, const char *status);
