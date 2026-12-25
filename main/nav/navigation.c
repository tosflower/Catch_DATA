#include "navigation.h"
#include "gnss_uart.h"
#include "compass.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <math.h>

#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG && !CONFIG_ESP_CONSOLE_NONE
#error "UART0 is reserved for GNSS. Select None or USB Serial/JTAG console in menuconfig."
#endif

static gnss_parser_t parser;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static nav_sample_t sample = {.lat=NAN,.lon=NAN,.altitude=NAN,.heading=NAN};

void nav_fix(const gnss_state_t *s, int64_t now)
{
    // NavSatFix expects WGS84 ellipsoid altitude, GGA supplies MSL and geoid.
    double height = s->last_gga_us >= 0 && now-s->last_gga_us <= GNSS_STALE_US ?
                    s->altitude + s->geoid : NAN;
    portENTER_CRITICAL(&lock);
    sample.lat = s->valid ? s->latitude : NAN;
    sample.lon = s->valid ? s->longitude : NAN;
    sample.altitude = s->valid ? height : NAN;
    sample.fix_us = s->last_valid_us;
    portEXIT_CRITICAL(&lock);
}

void nav_heading(float degrees, int64_t sample_us, const char *status)
{
    portENTER_CRITICAL(&lock);
    sample.heading = degrees;
    sample.heading_us = sample_us;
    sample.compass_status = status; // static string literals from the sensor task
    portEXIT_CRITICAL(&lock);
}

nav_sample_t navigation_read(void)
{
    portENTER_CRITICAL(&lock);
    nav_sample_t s = sample;
    portEXIT_CRITICAL(&lock);
    int64_t now = esp_timer_get_time();
    if (now-s.fix_us > GNSS_STALE_US) s.lat=s.lon=s.altitude=NAN;
    if (now-s.heading_us > 500000) s.heading=NAN;
    return s;
}

void navigation_start(void)
{
    gnss_parser_init(&parser);
    ESP_ERROR_CHECK_WITHOUT_ABORT(gnss_uart_start(&parser));
    ESP_ERROR_CHECK_WITHOUT_ABORT(compass_start());
}
