#ifndef __util__recording_csv_h
#define __util__recording_csv_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdio.h>

/**
 * The row format of SD-card recordings (and of the classic serial stream), kept apart from
 * data_logger.c so that it has no device dependencies and is covered by the native tests
 * (test/test_native/test_recording_csv.c).
 */

// Markers for the `events` column, one bit each. A row writes the names of its set bits joined
// with "|", lowest bit first.
enum {
    REC_MARK_EDGE = 1 << 0,
    REC_MARK_ORGASM = 1 << 1,
    REC_MARK_DENIAL = 1 << 2,
    REC_MARK_PERMIT = 1 << 3,
    REC_MARK_MODE_MANUAL = 1 << 4,
    REC_MARK_MODE_AUTO = 1 << 5,
    REC_MARK_MODE_PLUGIN = 1 << 6,
    // Bits 7 to 15: user marks 1 to 9 ("mark1" to "mark9"), see recording_csv_user_mark().
};

#define REC_USER_MARK_MIN 1
#define REC_USER_MARK_MAX 9

// One control step. 32 bytes on the device, as before user marks were added.
typedef struct {
    unsigned long elapsed_ms;
    long baseline;
    long sustained_ms;
    int sensitivity_threshold;
    uint16_t pressure;
    uint16_t avg_pressure;
    uint16_t arousal;
    uint16_t last_interval_ms;
    uint16_t markers;
    uint8_t motor_speed;
    uint8_t detect_state;
    uint8_t peak_count;
    char detect_mode;
} recording_sample_t;

// First line of a recording, with its line terminator.
extern const char RECORDING_CSV_HEADER[];

/** Marker bit of user mark `id`, or 0 if id is not REC_USER_MARK_MIN..REC_USER_MARK_MAX. */
uint16_t recording_csv_user_mark(int id);

/**
 * The columns from avg_pressure to last_interval_ms: the classic serial protocol line. Writes no
 * line terminator. Returns a negative value on a write error.
 */
int recording_csv_write_readings(FILE* file, const recording_sample_t* sample);

/** A full recording row with its line terminator. Returns 0, or -1 on a write error. */
int recording_csv_write_row(FILE* file, const recording_sample_t* sample);

/**
 * The millis column of a row whose control step ran at tick_ms, in a recording that started at
 * *start_ms. A step can be older than the start: a recording started on request is opened at the
 * top of a step whose time was taken before. The start then moves back to that step, so the first
 * row reads 0 instead of wrapping below zero, and later rows count from it. Wrap-safe.
 */
unsigned long recording_csv_elapsed_ms(unsigned long* start_ms, unsigned long tick_ms);

#ifdef __cplusplus
}
#endif

#endif
