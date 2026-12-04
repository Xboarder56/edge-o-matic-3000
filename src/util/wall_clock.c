#include "util/wall_clock.h"
#include <errno.h>

#include <stdio.h>
#include <string.h>

static bool _digit(char c) {
    return c >= '0' && c <= '9';
}

static bool _alpha(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

// Up to `max_digits` digits making a number from min to max.
static bool _number(const char** p, unsigned max_digits, unsigned min, unsigned max) {
    unsigned value = 0, n = 0;
    while (_digit(**p) && n < max_digits) {
        value = value * 10 + (unsigned)(**p - '0');
        (*p)++;
        n++;
    }
    return n > 0 && !_digit(**p) && value >= min && value <= max;
}

// Exactly two digits, 0 to 59.
static bool _two_digits(const char** p) {
    if (!_digit((*p)[0]) || !_digit((*p)[1])) return false;
    unsigned value = (unsigned)((*p)[0] - '0') * 10 + (unsigned)((*p)[1] - '0');
    *p += 2;
    return value <= 59 && !_digit(**p);
}

// hh[:mm[:ss]]
static bool _time(const char** p, unsigned max_hours) {
    if (!_number(p, max_hours > 99 ? 3 : 2, 0, max_hours)) return false;
    for (int i = 0; i < 2 && **p == ':'; i++) {
        (*p)++;
        if (!_two_digits(p)) return false;
    }
    return true;
}

static bool _name(const char** p) {
    unsigned n = 0;
    if (**p == '<') {
        (*p)++;
        while (_alpha(**p) || _digit(**p) || **p == '+' || **p == '-') {
            (*p)++;
            n++;
        }
        if (**p != '>') return false;
        (*p)++;
    } else {
        while (_alpha(**p)) {
            (*p)++;
            n++;
        }
    }
    return n >= 3 && n <= 10;
}

static bool _offset(const char** p) {
    if (**p == '+' || **p == '-') (*p)++;
    return _time(p, 24);
}

static bool _rule(const char** p) {
    if (**p == 'M') {
        (*p)++;
        if (!_number(p, 2, 1, 12) || *(*p)++ != '.' || !_number(p, 1, 1, 5) || *(*p)++ != '.' ||
            !_number(p, 1, 0, 6)) {
            return false;
        }
    } else if (**p == 'J') {
        (*p)++;
        if (!_number(p, 3, 1, 365)) return false;
    } else if (!_number(p, 3, 0, 365)) {
        return false;
    }
    if (**p == '/') {
        (*p)++;
        return _time(p, 167);
    }
    return true;
}

bool wall_clock_tz_valid(const char* tz) {
    if (tz == NULL || strnlen(tz, WALL_CLOCK_TZ_MAX + 1) > WALL_CLOCK_TZ_MAX) return false;
    const char* p = tz;

    if (!_name(&p) || !_offset(&p)) return false;
    if (*p == '\0') return true;

    if (!_name(&p)) return false;
    if (*p != ',' && *p != '\0' && !_offset(&p)) return false;
    if (*p == '\0') return true;

    if (*p++ != ',' || !_rule(&p) || *p++ != ',' || !_rule(&p)) return false;
    return *p == '\0';
}

bool wall_clock_epoch_valid(int64_t epoch) {
    return epoch >= WALL_CLOCK_VALID_FROM && epoch <= WALL_CLOCK_VALID_UNTIL;
}

bool wall_clock_recording_name(
    char* out, size_t size, const struct tm* local, uint32_t boot, uint32_t uptime_s,
    unsigned attempt
) {
    char suffix[4] = "";
    int n;

    if (size > 0) out[0] = '\0';
    if (attempt > 9) return false;
    if (attempt > 0) snprintf(suffix, sizeof(suffix), "-%u", attempt);

    if (local != NULL) {
        n = snprintf(
            out,
            size,
            "log-%04d%02d%02d-%02d%02d%02d%s.csv",
            local->tm_year + 1900,
            local->tm_mon + 1,
            local->tm_mday,
            local->tm_hour,
            local->tm_min,
            local->tm_sec,
            suffix
        );
    } else {
        n = snprintf(
            out, size, "log-boot%lu-%06lu%s.csv", (unsigned long)boot, (unsigned long)uptime_s, suffix
        );
    }
    if (n < 0 || (size_t)n >= size) {
        if (size > 0) out[0] = '\0';
        return false;
    }
    return true;
}

// Days from 1970-01-01 to year-month-day of the proleptic Gregorian calendar (H. Hinnant's
// days_from_civil), so the offset needs neither timegm() nor the C library's time zone.
static int64_t _days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

bool wall_clock_iso_local(char* out, size_t size, int64_t epoch, const struct tm* local) {
    if (size > 0) out[0] = '\0';
    if (local == NULL || local->tm_mon < 0 || local->tm_mon > 11 || local->tm_mday < 1 ||
        local->tm_mday > 31) {
        return false;
    }

    int64_t local_s = _days_from_civil(
                          (int64_t)local->tm_year + 1900, (unsigned)local->tm_mon + 1,
                          (unsigned)local->tm_mday
                      ) * 86400 +
                      (int64_t)local->tm_hour * 3600 + local->tm_min * 60 + local->tm_sec;
    int64_t offset = local_s - epoch;
    if (offset < -25 * 3600 || offset > 25 * 3600 || offset % 60 != 0) return false;

    char sign = offset < 0 ? '-' : '+';
    if (offset < 0) offset = -offset;
    int n = snprintf(
        out,
        size,
        "%04d-%02d-%02dT%02d:%02d:%02d%c%02d:%02d",
        local->tm_year + 1900,
        local->tm_mon + 1,
        local->tm_mday,
        local->tm_hour,
        local->tm_min,
        local->tm_sec,
        sign,
        (int)(offset / 3600),
        (int)(offset / 60 % 60)
    );
    if (n < 0 || (size_t)n >= size) {
        if (size > 0) out[0] = '\0';
        return false;
    }
    return true;
}

wall_clock_name_state_t wall_clock_name_state(int stat_result, int stat_errno) {
    if (stat_result == 0) return WALL_CLOCK_NAME_TAKEN;
    return stat_errno == ENOENT ? WALL_CLOCK_NAME_FREE : WALL_CLOCK_NAME_ERROR;
}
