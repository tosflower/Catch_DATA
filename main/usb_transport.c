#include "sdkconfig.h"

#if CONFIG_CAR_ROS_USB
#include "car.h"
#include "driver/usb_serial_jtag.h"
#include "rmw_microros/rmw_microros.h"
#include "uxr/client/config.h"

#ifndef UCLIENT_PROFILE_STREAM_FRAMING
#error "The micro-ROS library must support XRCE serial framing"
#endif
#if !CONFIG_ESP_CONSOLE_NONE || !CONFIG_ESP_CONSOLE_SECONDARY_NONE
#error "Reserve the native USB serial channel exclusively for micro-ROS"
#endif

bool usb_transport_connected(void)
{
    return usb_serial_jtag_is_connected();
}

// Agent probes and sessions share a single physical driver. Closing a
// temporary probe must not reset the FIFOs or uninstall the session's ISR.
static bool serial_open(struct uxrCustomTransport *t)
{
    return usb_transport_connected();
}

static bool serial_close(struct uxrCustomTransport *t)
{
    return true;
}

static size_t serial_write(struct uxrCustomTransport *t, const uint8_t *buf,
                           size_t len, uint8_t *err)
{
    int sent = usb_transport_connected()
        ? usb_serial_jtag_write_bytes(buf, len, pdMS_TO_TICKS(50)) : 0;
    *err = sent <= 0 || (size_t)sent != len;
    return sent > 0 ? (size_t)sent : 0;
}

static size_t serial_read(struct uxrCustomTransport *t, uint8_t *buf,
                          size_t len, int ms, uint8_t *err)
{
    if (!usb_transport_connected()) {
        *err = 1;
        return 0;
    }
    TickType_t wait = ms > 0 ? pdMS_TO_TICKS(ms) : 0;
    int received = usb_serial_jtag_read_bytes(buf, len, wait);
    *err = received < 0;
    return received > 0 ? (size_t)received : 0;
}

void usb_transport_setup(void)
{
    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = 4096, .rx_buffer_size = 4096,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    ESP_ERROR_CHECK(rmw_uros_set_custom_transport(true, NULL, serial_open,
                    serial_close, serial_write, serial_read) == RMW_RET_OK
                    ? ESP_OK : ESP_FAIL);
}
#endif
