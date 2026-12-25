#include "nmea_parser.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIELD_MAX 40
#ifdef ESP_PLATFORM
#define LOCK(p) xSemaphoreTake((p)->mutex, portMAX_DELAY)
#define UNLOCK(p) xSemaphoreGive((p)->mutex)
#else
#define LOCK(p) ((void)(p))
#define UNLOCK(p) ((void)(p))
#endif

const char *gnss_system_code(gnss_system_t system)
{
    static const char *const names[] = {"GP", "GL", "GA", "GB", "GQ", "GN"};
    return (unsigned)system < GNSS_SYSTEM_COUNT ? names[system] : "GN";
}

const char *gnss_antenna_name(gnss_antenna_t antenna)
{
    static const char *const names[] = {"UNKNOWN", "OPEN", "OK", "SHORT"};
    return (unsigned)antenna < 4 ? names[antenna] : "UNKNOWN";
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool gnss_nmea_checksum_valid(const char *line)
{
    if (!line || line[0] != '$') return false;
    size_t length = strlen(line);
    if (length < 7 || length >= GNSS_MAX_LINE) return false;
    const char *star = strchr(line, '*');
    if (!star || star + 2 >= line + length) return false;
    int hi = hex_digit(star[1]), lo = hex_digit(star[2]);
    if (hi < 0 || lo < 0) return false;
    for (const char *p = star + 3; *p; ++p) {
        if (*p != '\r' && *p != '\n') return false;
    }
    uint8_t sum = 0;
    for (const char *p = line + 1; p < star; ++p) sum ^= (uint8_t)*p;
    return sum == (uint8_t)((hi << 4) | lo);
}

size_t gnss_nmea_wrap(const char *body, char *out, size_t capacity)
{
    if (!body || !out) return 0;
    size_t length = strlen(body);
    if (!length || length + 7 > capacity || length + 7 > GNSS_MAX_LINE) return 0;
    uint8_t sum = 0;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)body[i];
        if (c < 0x20 || c > 0x7e || c == '$' || c == '*') return 0;
        sum ^= c;
    }
    int written = snprintf(out, capacity, "$%s*%02X\r\n", body, sum);
    return written > 0 && (size_t)written < capacity ? (size_t)written : 0;
}

void gnss_parser_init(gnss_parser_t *parser)
{
    memset(parser, 0, sizeof(*parser));
#ifdef ESP_PLATFORM
    parser->mutex = xSemaphoreCreateMutexStatic(&parser->mutex_storage);
    configASSERT(parser->mutex);
#endif
    gnss_state_t *s = &parser->state;
    s->latitude = s->longitude = s->altitude = s->geoid = NAN;
    s->speed_mps = s->course = s->hdop = s->pdop = s->vdop = NAN;
    s->quality = s->fix_type = s->satellites_used = -1;
    s->last_valid_us = -1;
    s->last_gga_us = -1;
    for (size_t i = 0; i < GNSS_SYSTEM_COUNT; ++i) {
        s->systems[i].visible = s->systems[i].used = -1;
        s->systems[i].fix_type = -1;
        s->systems[i].pdop = s->systems[i].hdop = s->systems[i].vdop = NAN;
        s->systems[i].gsv_us = s->systems[i].gsa_us = -1;
    }
}

/* Unlike strtok(), this splitter preserves both repeated and trailing commas. */
static size_t split(char *body, char **fields)
{
    size_t count = 1;
    fields[0] = body;
    for (char *p = body; *p && count < FIELD_MAX; ++p) {
        if (*p == ',') {
            *p = '\0';
            fields[count++] = p + 1;
        }
    }
    return count;
}

static const char *field(char **f, size_t n, size_t i) { return i < n ? f[i] : ""; }

static double number(const char *text)
{
    if (!text || !*text) return NAN;
    char *end;
    double value = strtod(text, &end);
    return *end == '\0' && isfinite(value) ? value : NAN;
}

static int integer(const char *text, int low, int high)
{
    double v = number(text);
    return isfinite(v) && v >= low && v <= high && floor(v) == v ? (int)v : -1;
}

static double bounded_number(const char *text, double low, double high)
{
    double value = number(text);
    return isfinite(value) && value >= low && value <= high ? value : NAN;
}

static double coordinate(const char *text, const char *hemisphere, bool latitude)
{
    double raw = number(text);
    double degrees = floor(raw / 100.0), minutes = raw - degrees * 100.0;
    if (!isfinite(raw) || raw < 0 || minutes >= 60 || !hemisphere[0] || hemisphere[1]) return NAN;
    if (latitude ? (hemisphere[0] != 'N' && hemisphere[0] != 'S')
                 : (hemisphere[0] != 'E' && hemisphere[0] != 'W')) return NAN;
    double result = degrees + minutes / 60.0;
    if (result > (latitude ? 90.0 : 180.0)) return NAN;
    return hemisphere[0] == 'S' || hemisphere[0] == 'W' ? -result : result;
}

static bool talker_system(const char *talker, gnss_system_t *out)
{
    static const char *const prefixes[] = {"GP", "GL", "GA", "GB", "GQ", "GN"};
    for (int i = 0; i < GNSS_SYSTEM_COUNT; ++i) {
        if (strncmp(talker, prefixes[i], 2) == 0) { *out = (gnss_system_t)i; return true; }
    }
    if (strncmp(talker, "BD", 2) == 0) { *out = GNSS_GB; return true; }
    if (strncmp(talker, "QZ", 2) == 0) { *out = GNSS_GQ; return true; }
    return false;
}

static gnss_system_t prn_system(gnss_system_t system, int prn)
{
    if (system != GNSS_GN) return system;
    if (prn >= 1 && prn <= 32) return GNSS_GP;
    if (prn >= 65 && prn <= 96) return GNSS_GL;
    if (prn >= 193 && prn <= 200) return GNSS_GQ;
    if (prn >= 201 && prn <= 263) return GNSS_GB;
    if (prn >= 301 && prn <= 336) return GNSS_GA;
    return GNSS_GN;
}

static int local_prn(gnss_system_t sys, int prn)
{
    if (sys == GNSS_GL && prn >= 65 && prn <= 96) return prn - 64;
    if (sys == GNSS_GA && prn >= 301 && prn <= 336) return prn - 300;
    if (sys == GNSS_GB && prn >= 201 && prn <= 263) return prn - 200;
    if (sys == GNSS_GQ && prn >= 193 && prn <= 200) return prn - 192;
    return prn;
}

static bool satellite_used(const gnss_state_t *s, gnss_system_t sys, int prn)
{
    const gnss_system_state_t *state = &s->systems[sys];
    for (size_t i = 0; i < state->used_count; ++i) {
        if (local_prn(sys, state->used_prns[i]) == local_prn(sys, prn)) return true;
    }
    return false;
}

static void update_used_flags(gnss_state_t *s)
{
    for (size_t i = 0; i < s->satellite_count; ++i) {
        s->satellites[i].used = satellite_used(s, s->satellites[i].system, s->satellites[i].prn);
    }
}

/* Reclaim expired slots in the persistent table, not only the snapshot.
   Otherwise a receiver that has seen 96 distinct SVs can never add another. */
static void prune_stale_satellites(gnss_state_t *s, int64_t now_us)
{
    size_t keep = 0;
    for (size_t i = 0; i < s->satellite_count; ++i) {
        if (now_us - s->satellites[i].updated_us <= GNSS_STALE_US)
            s->satellites[keep++] = s->satellites[i];
    }
    s->satellite_count = keep;
}

static void update_utc(gnss_state_t *s, const char *time)
{
    size_t len = strlen(time);
    if (len >= 6 && len < sizeof(s->utc_time)) {
        bool digits = true;
        for (size_t i = 0; i < len; ++i) if (!isdigit((unsigned char)time[i]) && !(i == 6 && time[i] == '.')) digits = false;
        int h = (time[0] - '0') * 10 + time[1] - '0';
        int m = (time[2] - '0') * 10 + time[3] - '0';
        int sec = (time[4] - '0') * 10 + time[5] - '0';
        if (digits && h < 24 && m < 60 && sec <= 60) snprintf(s->utc_time, sizeof(s->utc_time), "%s", time);
    }
    if (!s->utc_time[0]) return;
    if (s->date[0]) {
        snprintf(s->utc, sizeof(s->utc), "%.10sT%.2s:%.2s:%.9sZ", s->date, s->utc_time, s->utc_time + 2, s->utc_time + 4);
    } else {
        snprintf(s->utc, sizeof(s->utc), "%.2s:%.2s:%.9sZ", s->utc_time, s->utc_time + 2, s->utc_time + 4);
    }
}

static void update_date(gnss_state_t *s, int day, int month, int year)
{
    if (day >= 1 && day <= 31 && month >= 1 && month <= 12 && year >= 1980 && year <= 2199)
        snprintf(s->date, sizeof(s->date), "%04d-%02d-%02d", year, month, day);
}

static void update_position(gnss_state_t *s, bool valid, const char *lat, const char *ns,
                            const char *lon, const char *ew, int64_t now)
{
    double latitude = coordinate(lat, ns, true), longitude = coordinate(lon, ew, false);
    s->valid = valid && isfinite(latitude) && isfinite(longitude);
    if (s->valid) {
        s->latitude = latitude;
        s->longitude = longitude;
        s->last_valid_us = now;
    }
}

static bool parse_sentence(gnss_state_t *s, char **f, size_t n, int64_t now)
{
    if (strlen(f[0]) != 5) return false;
    gnss_system_t sys;
    if (!talker_system(f[0], &sys)) return false;
    const char *type = f[0] + 2;
#define F(i) field(f, n, (i))
    if (strcmp(type, "RMC") == 0 && n >= 10) {
        s->rmc_status = F(2)[0];
        s->mode = F(12)[0];
        s->nav_status = F(13)[0];
        if (strlen(F(9)) == 6) {
            char d[3] = {F(9)[0], F(9)[1], 0}, m[3] = {F(9)[2], F(9)[3], 0}, y[3] = {F(9)[4], F(9)[5], 0};
            int yy = integer(y, 0, 99);
            if (yy >= 0) update_date(s, integer(d, 1, 31), integer(m, 1, 12), yy < 80 ? 2000 + yy : 1900 + yy);
        }
        update_utc(s, F(1));
        update_position(s, s->rmc_status == 'A' && s->mode != 'N' && s->nav_status != 'V', F(3), F(4), F(5), F(6), now);
        s->speed_mps = bounded_number(F(7), 0, 10000) * 0.5144444444444444;
        s->course = bounded_number(F(8), 0, 360);
    } else if (strcmp(type, "GGA") == 0 && n >= 10) {
        update_utc(s, F(1));
        s->quality = integer(F(6), 0, 8);
        s->last_gga_us = now;
        s->satellites_used = integer(F(7), 0, 99);
        s->hdop = bounded_number(F(8), 0, 9999);
        s->altitude = number(F(9));
        s->geoid = number(F(11));
        update_position(s, s->quality > 0, F(2), F(3), F(4), F(5), now);
    } else if (strcmp(type, "GSA") == 0 && n >= 18) {
        int id = integer(F(18), 1, 5);
        if (id >= 1) sys = (gnss_system_t)(id - 1);
        gnss_system_state_t *system = &s->systems[sys];
        system->fix_type = integer(F(2), 1, 3);
        system->pdop = bounded_number(F(15), 0, 9999);
        system->hdop = bounded_number(F(16), 0, 9999);
        system->vdop = bounded_number(F(17), 0, 9999);
        system->used_count = 0;
        system->gsa_us = now;
        for (size_t i = 3; i <= 14; ++i) {
            int prn = integer(F(i), 1, 999);
            if (prn > 0) system->used_prns[system->used_count++] = prn;
        }
        system->used = (int)system->used_count;
        /* A no-fix GSA from an unused constellation does not invalidate the
           receiver's RMC/GGA/GLL fix. Dimension/DOP are aggregated in snapshot. */
        update_used_flags(s);
    } else if (strcmp(type, "GSV") == 0 && n >= 4) {
        int total = integer(F(1), 1, 32), part = integer(F(2), 1, 32), visible = integer(F(3), 0, 999);
        if (total < 1 || part < 1 || part > total || visible < 0) return false;
        size_t remaining = n - 4;
        bool has_signal_id = remaining % 4 == 1;
        if (remaining % 4 != 0 && !has_signal_id) return false;
        int signal = has_signal_id ? integer(F(n - 1), 0, 15) : -1;
        size_t blocks = remaining / 4;
        if (blocks > 4) return false;
        s->systems[sys].visible = visible;
        s->systems[sys].gsv_us = now;
        for (size_t b = 0; b < blocks; ++b) {
            size_t at = 4 + b * 4;
            int prn = integer(F(at), 1, 999);
            if (prn <= 0) continue;
            gnss_system_t sat_sys = prn_system(sys, prn);
            gnss_satellite_t *sat = NULL;
            for (size_t i = 0; i < s->satellite_count; ++i) {
                if (s->satellites[i].system == sat_sys && local_prn(sat_sys, s->satellites[i].prn) == local_prn(sat_sys, prn)) {
                    sat = &s->satellites[i]; break;
                }
            }
            if (!sat && s->satellite_count < GNSS_MAX_SATELLITES) {
                sat = &s->satellites[s->satellite_count++];
                *sat = (gnss_satellite_t){.system = sat_sys, .prn = prn, .snr = NAN, .elevation = NAN, .azimuth = NAN, .signal_id = -1, .signal_epoch_us = now};
            }
            if (!sat) continue;
            double snr = bounded_number(F(at + 3), 0, 99);
            /* Per-SV display uses strongest signal in this receiver epoch. */
            bool new_signal_epoch = now - sat->signal_epoch_us >= 500000;
            if (new_signal_epoch || !isfinite(sat->snr) || (isfinite(snr) && snr >= sat->snr)) {
                sat->snr = snr;
                sat->signal_id = signal;
                if (new_signal_epoch) sat->signal_epoch_us = now;
            }
            sat->elevation = bounded_number(F(at + 1), 0, 90);
            sat->azimuth = bounded_number(F(at + 2), 0, 359);
            sat->updated_us = now;
            sat->used = satellite_used(s, sat_sys, prn);
        }
    } else if (strcmp(type, "VTG") == 0 && n >= 9) {
        s->course = bounded_number(F(1), 0, 360);
        double kmh = bounded_number(F(7), 0, 20000);
        s->speed_mps = isfinite(kmh) ? kmh / 3.6 : bounded_number(F(5), 0, 10000) * 0.5144444444444444;
        s->mode = F(9)[0];
        if (s->mode == 'N') s->valid = false;
    } else if (strcmp(type, "GLL") == 0 && n >= 7) {
        update_utc(s, F(5));
        s->mode = F(7)[0];
        update_position(s, F(6)[0] == 'A' && s->mode != 'N', F(1), F(2), F(3), F(4), now);
    } else if (strcmp(type, "ZDA") == 0 && n >= 5) {
        update_date(s, integer(F(2), 1, 31), integer(F(3), 1, 12), integer(F(4), 1980, 2199));
        update_utc(s, F(1));
    } else if (strcmp(type, "TXT") == 0 && n >= 5) {
        for (size_t i = 4; i < n; ++i) {
            if (strstr(F(i), "ANTENNA OPEN")) s->antenna = GNSS_ANT_OPEN;
            else if (strstr(F(i), "ANTENNA SHORT")) s->antenna = GNSS_ANT_SHORT;
            else if (strstr(F(i), "ANTENNA OK")) s->antenna = GNSS_ANT_OK;
        }
    } else return false;
#undef F
    return true;
}

bool gnss_parser_feed(gnss_parser_t *parser, const char *line, int64_t now_us)
{
    if (!parser || !line) return false;
    LOCK(parser);
    if (!gnss_nmea_checksum_valid(line)) {
        ++parser->state.checksum_errors;
        UNLOCK(parser);
        return false;
    }
    char body[GNSS_MAX_LINE];
    size_t keep = 0;
    for (size_t i = 0; i < parser->state.satellite_count; ++i) {
        if (now_us - parser->state.satellites[i].updated_us <= GNSS_STALE_US)
            parser->state.satellites[keep++] = parser->state.satellites[i];
    }
    parser->state.satellite_count = keep;
    size_t length = (size_t)(strchr(line, '*') - (line + 1));
    memcpy(body, line + 1, length);
    body[length] = '\0';
    char *fields[FIELD_MAX];
    size_t count = split(body, fields);
    ++parser->state.valid_sentences;
    parser->state.last_sentence_us = now_us;
    prune_stale_satellites(&parser->state, now_us);
    if (!parse_sentence(&parser->state, fields, count, now_us)) ++parser->state.unsupported_sentences;
    UNLOCK(parser);
    /* A checksum-valid unknown sentence is sufficient for baud detection. */
    return true;
}

void gnss_parser_snapshot(gnss_parser_t *parser, gnss_state_t *out, int64_t now_us)
{
    LOCK(parser);
    *out = parser->state;
    UNLOCK(parser);
    if (out->last_valid_us < 0 || now_us - out->last_valid_us > GNSS_STALE_US) out->valid = false;
    prune_stale_satellites(out, now_us);
    int selected = -1;
    for (size_t i = 0; i < GNSS_SYSTEM_COUNT; ++i) {
        if (out->systems[i].gsv_us < 0 || now_us - out->systems[i].gsv_us > GNSS_STALE_US) out->systems[i].visible = -1;
        if (out->systems[i].gsa_us < 0 || now_us - out->systems[i].gsa_us > GNSS_STALE_US) {
            out->systems[i].used = -1;
            out->systems[i].used_count = 0;
            out->systems[i].fix_type = -1;
        } else if (selected < 0 || out->systems[i].fix_type > out->systems[selected].fix_type ||
                   (out->systems[i].fix_type == out->systems[selected].fix_type && isfinite(out->systems[i].pdop) &&
                    (!isfinite(out->systems[selected].pdop) || out->systems[i].pdop < out->systems[selected].pdop))) {
            selected = (int)i;
        }
    }
    out->fix_type = selected >= 0 ? out->systems[selected].fix_type : -1;
    out->pdop = selected >= 0 ? out->systems[selected].pdop : NAN;
    out->vdop = selected >= 0 ? out->systems[selected].vdop : NAN;
    if (out->last_gga_us < 0 || now_us - out->last_gga_us > GNSS_STALE_US || !isfinite(out->hdop))
        out->hdop = selected >= 0 ? out->systems[selected].hdop : NAN;
    update_used_flags(out);
}
