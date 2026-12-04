#ifndef __util__reset_reason_h
#define __util__reset_reason_h

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The name getState gives the reason for the last reset: esp_reset_reason()'s value, by its
 * number in ESP-IDF 4.4's esp_reset_reason_t (src/system/diagnostics.c checks the numbers at
 * compile time). No device dependencies, for the native tests.
 *
 * 0 unknown, 1 poweron, 2 ext, 3 sw, 4 panic, 5 int_wdt, 6 task_wdt, 7 wdt, 8 deepsleep,
 * 9 brownout, 10 sdio; any other number "unknown".
 */
const char* reset_reason_name(int reason);

#ifdef __cplusplus
}
#endif

#endif
