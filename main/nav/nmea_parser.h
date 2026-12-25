#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#endif

#define GNSS_MAX_SATELLITES 96
#define GNSS_SYSTEM_COUNT 6
#define GNSS_MAX_USED_PER_SYSTEM 12
#define GNSS_MAX_LINE 256
#define GNSS_STALE_US INT64_C(5000000)

typedef enum {
    GNSS_GP, GNSS_GL, GNSS_GA, GNSS_GB, GNSS_GQ, GNSS_GN
} gnss_system_t;

typedef enum {
    GNSS_ANT_UNKNOWN, GNSS_ANT_OPEN, GNSS_ANT_OK, GNSS_ANT_SHORT
} gnss_antenna_t;

typedef struct {
    gnss_system_t system;
    int prn;
    double elevation, azimuth, snr;
    bool used;
    int signal_id; /* NMEA 4.1 signal ID, -1 when omitted; JSON deduplicates SVs. */
    int64_t updated_us;
    int64_t signal_epoch_us;
} gnss_satellite_t;

typedef struct {
    int visible, used;
    int fix_type;
    double pdop, hdop, vdop;
    int used_prns[GNSS_MAX_USED_PER_SYSTEM];
    size_t used_count;
    int64_t gsv_us, gsa_us;
} gnss_system_state_t;

typedef struct {
    bool valid;
    double latitude, longitude, altitude, geoid;
    double speed_mps, course, hdop, pdop, vdop;
    int quality, fix_type, satellites_used;
    char utc[32], utc_time[16], date[11];
    char rmc_status, mode, nav_status;
    gnss_antenna_t antenna;
    int64_t last_valid_us, last_sentence_us, last_gga_us;
    uint32_t valid_sentences, checksum_errors, unsupported_sentences;
    gnss_system_state_t systems[GNSS_SYSTEM_COUNT];
    gnss_satellite_t satellites[GNSS_MAX_SATELLITES];
    size_t satellite_count;
} gnss_state_t;

typedef struct {
    gnss_state_t state;
#ifdef ESP_PLATFORM
    StaticSemaphore_t mutex_storage;
    SemaphoreHandle_t mutex;
#endif
} gnss_parser_t;

void gnss_parser_init(gnss_parser_t *parser);
/* Thread safe on ESP-IDF. now_us is a monotonic timestamp, never wall-clock UTC. */
bool gnss_parser_feed(gnss_parser_t *parser, const char *line, int64_t now_us);
void gnss_parser_snapshot(gnss_parser_t *parser, gnss_state_t *out, int64_t now_us);
bool gnss_nmea_checksum_valid(const char *line);
/* Formats a body (no '$'/'*'/CRLF) as a complete NMEA line, returning byte count. */
size_t gnss_nmea_wrap(const char *body, char *out, size_t capacity);
const char *gnss_system_code(gnss_system_t system);
const char *gnss_antenna_name(gnss_antenna_t antenna);
bool gnss_parser_selftest(void);
