#pragma once
#include "esp_err.h"
#include "nmea_parser.h"

esp_err_t gnss_uart_start(gnss_parser_t *parser);
/* Queued for UART task; receives body only, with no '$', checksum or CRLF. */
esp_err_t gnss_uart_send_body(const char *body);
int gnss_uart_current_baud(void);
bool gnss_uart_is_simulation(void);
