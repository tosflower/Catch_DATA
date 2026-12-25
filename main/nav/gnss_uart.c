#include "gnss_uart.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sdkconfig.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "navigation.h"
#include "car.h"
#include "drive.h"


static const char *TAG = "gnss";
static gnss_parser_t *active_parser;
static QueueHandle_t command_queue;
static volatile int current_baud = CONFIG_GNSS_UART_BAUD;
/* Task-owned buffers avoid large automatic objects on the ESP32-C3 stack. */
static gnss_state_t snapshot;

typedef struct { char line[GNSS_MAX_LINE]; size_t length; } uart_command_t;

int gnss_uart_current_baud(void) { return current_baud; }
bool gnss_uart_is_simulation(void)
{
    return false;
}

esp_err_t gnss_uart_send_body(const char *body)
{
    if (!command_queue) return ESP_ERR_INVALID_STATE;
    if (gnss_uart_is_simulation()) return ESP_ERR_NOT_SUPPORTED;
    uart_command_t command;
    command.length = gnss_nmea_wrap(body, command.line, sizeof(command.line));
    if (!command.length) return ESP_ERR_INVALID_ARG;
    return xQueueSend(command_queue, &command, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

static bool consume_sentence(const char *line, int64_t now)
{
    return gnss_parser_feed(active_parser, line, now);
}

static void publish_snapshot(int64_t now)
{
    gnss_parser_snapshot(active_parser, &snapshot, now);
    nav_fix(&snapshot, now);
}

static void uart_task(void *arg)
{
    (void)arg;
    uint8_t input[256];
    char line[GNSS_MAX_LINE];
    size_t used = 0;
    bool collecting = false, pending_batch = false;
    int64_t last_publish = esp_timer_get_time(), last_log = last_publish;
    uint32_t logged_count = 0;
#if CONFIG_CAR_ENCODER_PRINT_MS > 0
    int64_t last_enc_print = last_publish;
    int64_t diag_mute_until = 0;
#endif
#if CONFIG_GNSS_AUTO_BAUD
#if !CONFIG_CAR_ENCODER_PRINT_MS
    static const int candidates[] = {9600, 38400, 57600, 115200};
    size_t candidate = 0;
    int64_t probe_started = last_publish;
#endif
    bool locked = false;
#endif
    ESP_LOGI(TAG, "UART%d RX=GPIO%d TX=GPIO%d baud=%d, idle-batch timeout=20 ms", CONFIG_GNSS_UART_PORT, CONFIG_GNSS_UART_RX_GPIO, CONFIG_GNSS_UART_TX_GPIO, current_baud);
    for (;;) {
        uart_command_t command;
        if (xQueueReceive(command_queue, &command, 0) == pdTRUE) {
            int sent = uart_write_bytes((uart_port_t)CONFIG_GNSS_UART_PORT, command.line, command.length);
            if (sent != (int)command.length) ESP_LOGW(TAG, "UART TX failed (%d/%u)", sent, (unsigned)command.length);
            else ESP_LOGI(TAG, "Sent checksummed GNSS command (%u bytes)", (unsigned)command.length);
        }
        int n = uart_read_bytes((uart_port_t)CONFIG_GNSS_UART_PORT, input, sizeof(input), pdMS_TO_TICKS(20));
        int64_t now = esp_timer_get_time();
        for (int i = 0; i < n; ++i) {
            unsigned char ch = input[i];
            if (ch == '$') { used = 0; collecting = true; }
            if (!collecting) continue;
            if (ch == '\n' || ch == '\r') {
                if (!used) continue;
                line[used] = '\0';
                // Only answer the wired diagnostic query before a GNSS fix stream.
                bool pad=!strcmp(line,"$CAR,PAD?");
                bool inhibit=!strcmp(line,"$CAR,LOCK");
                if ((pad || inhibit || !strcmp(line,"$CAR,ENC?")) && !locked && current_baud==115200) {
                    char reply[256];
                    int len=pad ? gamepad_status(reply,sizeof(reply)) :
                                  drive_status(reply,sizeof(reply),inhibit);
                    if (len>0 && len<sizeof(reply))
                        uart_write_bytes(CONFIG_GNSS_UART_PORT,reply,len);
#if CONFIG_GNSS_AUTO_BAUD && !CONFIG_CAR_ENCODER_PRINT_MS
                    probe_started=now;
#endif
#if CONFIG_CAR_ENCODER_PRINT_MS > 0
                    diag_mute_until=now+3000000;
#endif
                    collecting=false;
                    used=0;
                    continue;
                }
                bool accepted = consume_sentence(line, now);
                pending_batch |= accepted;
#if CONFIG_GNSS_AUTO_BAUD
                if (accepted && !locked) {
                    locked = true;
                    ESP_LOGI(TAG, "Checksum validated: baud locked at %d", current_baud);
                    
                }
#endif
                collecting = false; used = 0;
            } else if (ch >= 0x20 && ch <= 0x7e && used + 1 < sizeof(line)) line[used++] = (char)ch;
            else { collecting = false; used = 0; }
        }
        /* An idle read ends a receiver burst regardless of sentence order.
           A one-second heartbeat also reports increasing age after input loss. */
        if ((n <= 0 && pending_batch) || now - last_publish >= 1000000) {
            publish_snapshot(now);
            pending_batch = false;
            last_publish = now;
        }
        if (now - last_log >= 1000000) {
            gnss_parser_snapshot(active_parser, &snapshot, now);
            ESP_LOGI(TAG, "NMEA valid/s=%" PRIu32 " total=%" PRIu32 " bad-checksum=%" PRIu32 " sats=%u used=%d fix=%d ant=%s utc=%s", snapshot.valid_sentences - logged_count, snapshot.valid_sentences, snapshot.checksum_errors, (unsigned)snapshot.satellite_count, snapshot.satellites_used, snapshot.valid ? 1 : 0, gnss_antenna_name(snapshot.antenna), snapshot.utc[0] ? snapshot.utc : "-");
            logged_count = snapshot.valid_sentences;
            last_log = now;
        }
#if CONFIG_CAR_ENCODER_PRINT_MS > 0
        if (now - last_enc_print >= (int64_t)CONFIG_CAR_ENCODER_PRINT_MS * 1000) {
            last_enc_print = now;
            int32_t ticks[4];
            float target[4], rpm[4], pwm[4];
            drive_live(ticks, target, rpm, pwm);
            ESP_LOGI("enc", "M1..M4 target=%.1f,%.1f,%.1f,%.1f rpm=%.1f,%.1f,%.1f,%.1f ticks=%" PRId32 ",%" PRId32 ",%" PRId32 ",%" PRId32 " pwm=%.0f,%.0f,%.0f,%.0f",
                     target[0], target[1], target[2], target[3],
                     rpm[0], rpm[1], rpm[2], rpm[3],
                     ticks[0], ticks[1], ticks[2], ticks[3],
                     pwm[0], pwm[1], pwm[2], pwm[3]);
            if (!locked && current_baud == 115200 && now >= diag_mute_until) {
                char enc_line[192];
                int elen = snprintf(enc_line, sizeof(enc_line),
                                    "M1..M4 target=%.1f,%.1f,%.1f,%.1f rpm=%.1f,%.1f,%.1f,%.1f ticks=%" PRId32 ",%" PRId32 ",%" PRId32 ",%" PRId32 " pwm=%.0f,%.0f,%.0f,%.0f\r\n",
                                    target[0], target[1], target[2], target[3],
                                    rpm[0], rpm[1], rpm[2], rpm[3],
                                    ticks[0], ticks[1], ticks[2], ticks[3],
                                    pwm[0], pwm[1], pwm[2], pwm[3]);
                if (elen > 0 && elen < (int)sizeof(enc_line))
                    uart_write_bytes((uart_port_t)CONFIG_GNSS_UART_PORT, enc_line, elen);
            }
        }
#endif
#if CONFIG_GNSS_AUTO_BAUD && !CONFIG_CAR_ENCODER_PRINT_MS
        if (!locked && now - probe_started >= 3000000) {
            current_baud = candidates[candidate++ % (sizeof(candidates) / sizeof(candidates[0]))];
            ESP_ERROR_CHECK(uart_set_baudrate((uart_port_t)CONFIG_GNSS_UART_PORT, (uint32_t)current_baud));
            uart_flush_input((uart_port_t)CONFIG_GNSS_UART_PORT);
            collecting = false; used = 0;
            probe_started = now;
            ESP_LOGW(TAG, "No checksum-valid NMEA for 3 s; trying %d baud", current_baud);
            
        }
#endif
    }
}

esp_err_t gnss_uart_start(gnss_parser_t *parser)
{
    if (!parser || active_parser) return ESP_ERR_INVALID_STATE;
    command_queue = xQueueCreate(4, sizeof(uart_command_t));
    if (!command_queue) return ESP_ERR_NO_MEM;
    active_parser = parser;
    if (CONFIG_GNSS_UART_RX_GPIO == CONFIG_GNSS_UART_TX_GPIO) return ESP_ERR_INVALID_ARG;
    const uart_config_t config = {
        .baud_rate = CONFIG_GNSS_UART_BAUD, .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT
    };
    esp_err_t err = uart_param_config((uart_port_t)CONFIG_GNSS_UART_PORT, &config);
    if (err != ESP_OK) return err;
    err = uart_set_pin((uart_port_t)CONFIG_GNSS_UART_PORT, CONFIG_GNSS_UART_TX_GPIO, CONFIG_GNSS_UART_RX_GPIO, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) return err;
    err = uart_driver_install((uart_port_t)CONFIG_GNSS_UART_PORT, 8192, 1024, 0, NULL, 0);
    if (err != ESP_OK) return err;
    return xTaskCreate(uart_task, "gnss_uart", 4096, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;

}
