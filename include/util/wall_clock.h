#ifndef __util__wall_clock_h
#define __util__wall_clock_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/**
 * The wall clock: the time_zone setting and the names of recordings. No dependencies, so the
 * native tests build this file as it is.
 */

// Longest time_zone, terminator not included (config_t.time_zone holds one more).
#define WALL_CLOCK_TZ_MAX 63
#define WALL_CLOCK_TZ_DEFAULT "UTC0"

// The clock counts as set from 2025-01-01 00:00 UTC: before that it is the 1970 it starts at, or
// counting up from it. Up to 2038-01-19 03:14:07 UTC, the last second a 32-bit time_t holds (the
// device's time_t is 32 bits).
#define WALL_CLOCK_VALID_FROM 1735689600LL
#define WALL_CLOCK_VALID_UNTIL 2147483647LL

/**
 * Whether `tz` is a POSIX TZ string that the device's C library reads as written:
 *   std offset [dst [offset] [,rule,rule]]
 * std and dst are 3 to 10 letters, or 3 to 10 of letters, digits, '+' and '-' in <...>. An offset
 * is [+-]hh[:mm[:ss]] with hh up to 24. A rule is Mm.w.d (month 1-12, week 1-5, day 0-6), Jn
 * (1-365) or n (0-365), optionally /hh[:mm[:ss]] with hh up to 167 and no sign. At most
 * WALL_CLOCK_TZ_MAX characters. Examples: "UTC0", "PST8PDT,M3.2.0,M11.1.0",
 * "CET-1CEST,M3.5.0,M10.5.0/3", "<+0530>-5:30".
 */
bool wall_clock_tz_valid(const char* tz);

/** Whether `epoch` (seconds since 1970, UTC) is a time the clock may be set to or named by. */
bool wall_clock_epoch_valid(int64_t epoch);

/**
 * The file name of a recording, into `out` (`size` bytes):
 *   log-YYYYMMDD-HHMMSS.csv     from `local`, the local time it starts
 *   log-boot<N>-<SSSSSS>.csv    when `local` is NULL (the clock is not set): boot number `boot`,
 *                               `uptime_s` seconds after the start, at least 6 digits
 * `attempt` 1 to 9 adds "-<attempt>" before ".csv", for a name already on the card.
 * @return false if it does not fit or `attempt` is above 9; `out` is then empty.
 */
bool wall_clock_recording_name(
    char* out, size_t size, const struct tm* local, uint32_t boot, uint32_t uptime_s,
    unsigned attempt
);

/**
 * Whether a recording name is free on the card, from stat() on its path: `stat_result` its return
 * value, `stat_errno` errno right after it. Only "no such file" (ENOENT) is free; any other error
 * (a card error, a name the card refuses) is not known to be free, and "w+" on a file that is
 * there would empty it.
 */
typedef enum {
    WALL_CLOCK_NAME_FREE,
    WALL_CLOCK_NAME_TAKEN,
    WALL_CLOCK_NAME_ERROR,
} wall_clock_name_state_t;
wall_clock_name_state_t wall_clock_name_state(int stat_result, int stat_errno);

/**
 * `local`, the local time of `epoch` (seconds since 1970, UTC), as ISO 8601 with its offset from
 * UTC, into `out` (`size` bytes): "2026-12-04T10:15:00-08:00", "...Z" never (UTC is "+00:00").
 * The offset is worked out from the two times, so it needs no tm_gmtoff (newlib has none). An
 * offset beyond +-25 h, or not whole minutes, means `local` is not of `epoch`.
 * @return false if `local` is NULL, the offset is not one, or it does not fit; `out` is then empty.
 */
bool wall_clock_iso_local(char* out, size_t size, int64_t epoch, const struct tm* local);

#ifdef __cplusplus
}
#endif

#endif
